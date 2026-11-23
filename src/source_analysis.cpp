#include "source_analysis.hpp"

#include <new>
#include <utility>

namespace plainroot::ide {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto edit_delay = std::chrono::milliseconds(40);
constexpr size_t max_color_ranges = 65536;

uint32_t color_for(uint32_t role) {
  switch (role) {
    case PLAINROOT_SOURCE_COMMENT: return PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3;
    case PLAINROOT_SOURCE_KEYWORD:
    case PLAINROOT_SOURCE_DIRECTIVE: return PLAINROOT_UI_COLOR_PRIMARY_V3;
    case PLAINROOT_SOURCE_TYPE:
    case PLAINROOT_SOURCE_PROPERTY: return PLAINROOT_UI_COLOR_TERTIARY_V3;
    case PLAINROOT_SOURCE_STRING:
    case PLAINROOT_SOURCE_LITERAL: return PLAINROOT_UI_COLOR_SECONDARY_V3;
    default: return PLAINROOT_UI_COLOR_ON_SURFACE_V3;
  }
}

}  // namespace

SourceAnalysis::SourceAnalysis(Publish publish)
    : publish_(std::move(publish)), worker_([this](std::stop_token stop) { run(stop); }) {}

plainroot_source_language_v1 SourceAnalysis::submit(
    std::string_view path, std::string_view text, std::optional<plainroot_source_language_v1> mode) {
  const auto prefix = text.substr(0, 256);
  const auto language = mode ? *mode : plainroot_source_detect_language_v1(
      path.data(), path.size(), prefix.data(), prefix.size());
  {
    std::lock_guard lock(mutex_);
    const uint64_t revision = ++revision_;
    pending_.reset();
    if (text.size() > PLAINROOT_SOURCE_MAX_HIGHLIGHT_BYTES) {
      ++oversized_;
    } else if (!text.empty() && plainroot_source_supports_highlighting_v1(language)) {
      try {
        pending_.emplace(Request{revision, language, std::string(text), Clock::now() + edit_delay});
      } catch (const std::bad_alloc&) {
        // The editor already cleared its obsolete colors.
      }
    }
  }
  wake_.notify_one();
  return language;
}

bool SourceAnalysis::current(uint64_t revision) const noexcept {
  return revision == revision_.load();
}

void SourceAnalysis::stop() {
  if (!worker_.joinable()) return;
  worker_.request_stop();
  worker_.join();
}

void SourceAnalysis::run(std::stop_token stop) {
  std::unique_lock lock(mutex_);
  while (!stop.stop_requested()) {
    if (!wake_.wait(lock, stop, [this] { return pending_.has_value(); })) break;
    const uint64_t revision = pending_->revision;
    const auto due = pending_->due;
    if (wake_.wait_until(lock, stop, due, [this, revision] { return !current(revision); })) continue;
    if (stop.stop_requested()) break;
    auto request = std::move(*pending_);
    pending_.reset();
    lock.unlock();
    ++scans_;
    auto ranges = analyze(request, stop);
    if (!stop.stop_requested() && current(request.revision) && !ranges.empty()) {
      try {
        publish_(request.revision, std::move(ranges));
      } catch (const std::bad_alloc&) {
        // The editor remains usable in the default text color.
      }
    }
    lock.lock();
  }
}

SourceAnalysis::Ranges SourceAnalysis::analyze(const Request& request, std::stop_token stop) {
  struct Capture {
    Ranges ranges;
    SourceAnalysis& owner;
    uint64_t revision;
    std::stop_token stop;
  } capture{{}, *this, request.revision, stop};
  const auto result = plainroot_source_highlight_v1(
      request.language, request.text.data(), request.text.size(),
      [](const plainroot_source_token_v1* token, void* data) -> int {
        auto& out = *static_cast<Capture*>(data);
        if (out.stop.stop_requested() || !out.owner.current(out.revision)) return 0;
        const auto color = color_for(token->role);
        const auto end = token->offset + token->length;
        if (!out.ranges.empty() && out.ranges.back().color_role == color &&
            out.ranges.back().end_utf8_byte == token->offset) {
          out.ranges.back().end_utf8_byte = end;
          return 1;
        }
        if (out.ranges.size() >= max_color_ranges) return 0;
        try {
          out.ranges.push_back({sizeof(plainroot_ui_text_color_range_v1), color, token->offset, end});
          return 1;
        } catch (const std::bad_alloc&) {
          return 0;
        }
      }, &capture);
  return result == PLAINROOT_SOURCE_OK ? std::move(capture.ranges) : Ranges{};
}

}  // namespace plainroot::ide
