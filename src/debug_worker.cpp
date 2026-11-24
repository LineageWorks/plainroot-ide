#include "debug_worker.hpp"

#include <cerrno>
#include <utility>

namespace plainroot::ide {
namespace {

using namespace std::chrono_literals;

DebugSnapshot terminal(DebugPhase phase, DebugIssue issue = DebugIssue::none) {
  DebugSnapshot result;
  result.phase = phase;
  result.issue = issue;
  return result;
}

}  // namespace

DebugWorker::DebugWorker(Publish publish)
    : publish_(std::move(publish)), worker_([this](std::stop_token stop) { run(stop); }) {}

DebugWorker::~DebugWorker() { stop(); }

bool DebugWorker::start(uint64_t generation, BuildProfile profile, DebugLocation breakpoint) {
  {
    std::lock_guard lock(mutex_);
    if (active_) return false;
    pending_ = Launch{generation, std::move(profile), std::move(breakpoint)};
    action_.reset();
    cancel_ = std::stop_source{};
    active_ = true;
  }
  wake_.notify_one();
  return true;
}

void DebugWorker::advance(DebugAction action) {
  {
    std::lock_guard lock(mutex_);
    if (active_ && !action_) action_ = action;
  }
  wake_.notify_one();
}

void DebugWorker::terminate() {
  std::lock_guard lock(mutex_);
  cancel_.request_stop();
}

void DebugWorker::stop() {
  worker_.request_stop();
  terminate();
  if (worker_.joinable()) worker_.join();
}

void DebugWorker::run(std::stop_token stop) {
  while (!stop.stop_requested()) {
    std::unique_lock lock(mutex_);
    if (!wake_.wait(lock, stop, [this] { return pending_.has_value(); })) return;
    auto launch = std::move(*pending_);
    pending_.reset();
    const auto operation = cancel_.get_token();
    lock.unlock();
    DebugSnapshot result;
    try { result = debug(launch, operation); }
    catch (...) { result = terminal(DebugPhase::failed, DebugIssue::protocol); }
    lock.lock();
    active_ = false;
    lock.unlock();
    if (!stop.stop_requested()) {
      try { publish_(launch.generation, std::move(result)); } catch (...) {}
    }
  }
}

DebugSnapshot DebugWorker::debug(const Launch& launch, std::stop_token stop) {
  if (stop.stop_requested()) return terminal(DebugPhase::terminated);
  if (launch.profile.build_type != "debug") return terminal(DebugPhase::failed, DebugIssue::missing_build);
  const auto target = resolve_runnable_target(launch.profile);
  if (target.error) return terminal(DebugPhase::failed, target.error == ENOTUNIQ
      ? DebugIssue::ambiguous_build : DebugIssue::missing_build);
  DebugSession session;
  auto state = session.start(launch.profile.root, target.executable, launch.breakpoint, stop);
  while (state.phase == DebugPhase::running || state.phase == DebugPhase::stopped) {
    publish_(launch.generation, state);
    const auto phase = state.phase;
    while (!stop.stop_requested()) {
      if (phase == DebugPhase::stopped) {
        std::optional<DebugAction> action;
        {
          std::unique_lock lock(mutex_);
          wake_.wait_for(lock, stop, 100ms, [this] { return action_.has_value(); });
          action = std::exchange(action_, {});
        }
        if (action && !stop.stop_requested()) {
          state = session.advance(*action, stop);
          break;
        }
      }
      if (auto event = session.poll(ChannelClock::now() + 100ms, stop)) {
        state = std::move(*event);
        break;
      }
    }
    if (stop.stop_requested()) return terminal(DebugPhase::terminated);
  }
  return state;
}

}  // namespace plainroot::ide
