#include "language_worker.hpp"

#include <utility>

namespace plainroot::ide {
namespace {

LanguageResult perform(ClangdClient& client, const LanguageRequest& request,
                        const std::filesystem::path& build, std::stop_token stop) {
  LanguageResult result{};
  result.action = request.action;
  result.offset = request.offset;
  if (request.action == LanguageAction::clear) {
    result.status = client.clear_document(stop);
    return result;
  }
  if (!client.running()) result.status = client.start(request.profile.root, build, stop);
  if (result.status == LspStatus::ok) result.status = client.set_document(request.file, request.text, stop, request.mode);
  if (result.status != LspStatus::ok) return result;
  switch (request.action) {
    case LanguageAction::clear: break;
    case LanguageAction::diagnostics: result.status = client.diagnostics(result.diagnostics, stop); break;
    case LanguageAction::completion: result.status = client.complete(request.offset, result.completions, stop); break;
    case LanguageAction::definition: result.status = client.definition(request.offset, result.definition, stop); break;
  }
  return result;
}

}  // namespace

LanguageWorker::LanguageWorker(std::function<void(uint64_t, LanguageResult)> deliver)
    : deliver_(std::move(deliver)), worker_([this](std::stop_token stop) { run(stop); }) {}

LanguageWorker::~LanguageWorker() { stop(); }

void LanguageWorker::submit(LanguageRequest request) {
  {
    std::lock_guard lock(mutex_);
    ++revision_;
    pending_ = std::move(request);
  }
  wake_.notify_one();
}

void LanguageWorker::reset() {
  {
    std::lock_guard lock(mutex_);
    ++revision_;
    pending_.reset();
    operation_.request_stop();
    reset_ = true;
  }
  wake_.notify_one();
}

void LanguageWorker::stop() {
  worker_.request_stop();
  reset();
  if (worker_.joinable()) worker_.join();
}

bool LanguageWorker::current(uint64_t revision) const noexcept {
  return revision == revision_.load();
}

void LanguageWorker::run(std::stop_token stop) {
  std::unique_ptr<ClangdClient> client;
  std::filesystem::path active_root, active_build;
  std::unique_lock lock(mutex_);
  while (wake_.wait(lock, stop, [this] { return reset_ || pending_.has_value(); }) && !stop.stop_requested()) {
    if (std::exchange(reset_, false)) {
      lock.unlock();
      client.reset();
      lock.lock();
      if (stop.stop_requested()) break;
    }
    if (!pending_) continue;
    const auto revision = revision_.load();
    if (pending_->action == LanguageAction::diagnostics &&
        wake_.wait_for(lock, stop, std::chrono::milliseconds(60),
            [this, revision] { return !current(revision); }))
      continue;
    if (stop.stop_requested()) break;
    auto request = std::move(*pending_);
    pending_.reset();
    operation_ = std::stop_source{};
    const auto operation = operation_.get_token();
    lock.unlock();
    try {
      const auto build = request.action == LanguageAction::clear ? std::filesystem::path{}
          : compile_commands_directory(request.profile);
      if (request.action != LanguageAction::clear &&
          (request.profile.root != active_root || build != active_build)) {
        client.reset();
        active_root = request.profile.root;
        active_build = build;
      }
      if (!client && request.action != LanguageAction::clear) client = std::make_unique<ClangdClient>();
      if (client) {
        auto result = perform(*client, request, build, operation);
        if (request.action != LanguageAction::clear && current(revision) && !operation.stop_requested())
          deliver_(revision, std::move(result));
      }
    } catch (...) {
      client.reset();
      if (current(revision) && !operation.stop_requested()) {
        LanguageResult failure{};
        failure.action = request.action;
        failure.offset = request.offset;
        failure.status = LspStatus::rejected;
        try { deliver_(revision, std::move(failure)); } catch (...) {}
      }
    }
    lock.lock();
  }
  lock.unlock();
}

}  // namespace plainroot::ide
