#pragma once

#include <plainroot/source/source.h>
#include <plainroot/ui/widgets.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace plainroot::ide {

class SourceAnalysis {
 public:
  using Ranges = std::vector<plainroot_ui_text_color_range_v1>;
  using Publish = std::function<void(uint64_t, Ranges)>;
  struct Counts { uint64_t scans; uint64_t oversized; };

  explicit SourceAnalysis(Publish publish);
  plainroot_source_language_v1 submit(std::string_view path, std::string_view text,
                                     std::optional<plainroot_source_language_v1> mode = {});
  bool current(uint64_t revision) const noexcept;
  Counts counts() const noexcept { return {scans_.load(), oversized_.load()}; }
  void stop();

 private:
  struct Request {
    uint64_t revision;
    plainroot_source_language_v1 language;
    std::string text;
    std::chrono::steady_clock::time_point due;
  };

  void run(std::stop_token stop);
  Ranges analyze(const Request& request, std::stop_token stop);

  Publish publish_;
  std::atomic<uint64_t> revision_{0}, scans_{0}, oversized_{0};
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::optional<Request> pending_;
  std::jthread worker_;
};

}  // namespace plainroot::ide
