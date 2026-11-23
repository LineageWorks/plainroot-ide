#include "source_analysis.hpp"

#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace std::chrono_literals;
using plainroot::ide::SourceAnalysis;

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Result {
  std::mutex mutex;
  std::condition_variable ready;
  SourceAnalysis::Ranges ranges;
  uint64_t revision = 0;
  size_t deliveries = 0;
};

}  // namespace

int main() {
  try {
    Result result;
    SourceAnalysis analyzer([&](uint64_t revision, SourceAnalysis::Ranges ranges) {
      std::lock_guard lock(result.mutex);
      ++result.deliveries;
      result.revision = revision;
      result.ranges = std::move(ranges);
      result.ready.notify_one();
    });
    using Clock = std::chrono::steady_clock;
    constexpr std::string_view sample = "café();\n/* café */\nconstexpr int width = 42;\n";
    std::string edited = "/*" + std::string(250 * 1024, 'x') + "*/\nint item = 0;\n";
    auto started = Clock::now();
    constexpr size_t edits = 256;
    for (size_t edit = 0; edit < edits; ++edit) {
      edited[edited.size() - 3] = static_cast<char>('0' + edit % 10);
      analyzer.submit("sizes.cpp", edited);
    }
    const auto submitted = Clock::now();
    analyzer.submit("width.cpp", sample);
    constexpr uint64_t last = edits + 1;
    std::unique_lock lock(result.mutex);
    check(result.ready.wait_for(lock, 2s, [&] { return result.revision == last; }),
          "receive the latest eligible edit");
    const auto finished = Clock::now();
    constexpr std::array<std::pair<std::string_view, uint32_t>, 4> expected{{
        {"/* café */", PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3},
        {"constexpr", PLAINROOT_UI_COLOR_PRIMARY_V3},
        {"int", PLAINROOT_UI_COLOR_TERTIARY_V3},
        {"42", PLAINROOT_UI_COLOR_SECONDARY_V3},
    }};
    check(result.ranges.size() == expected.size(), "publish the C++ fixture ranges");
    for (size_t i = 0; i < expected.size(); ++i) {
      const auto& range = result.ranges[i];
      check(sample.substr(range.begin_utf8_byte, range.end_utf8_byte - range.begin_utf8_byte) ==
              expected[i].first && range.color_role == expected[i].second,
            "match the shared UTF-8 token and semantic color");
    }
    const auto burst_deliveries = result.deliveries;
    lock.unlock();

    constexpr std::string_view shell = "# café\ncd \"${PWD}\"\n";
    constexpr uint64_t shell_revision = last + 1;
    check(analyzer.submit("prepare.sh", shell) == PLAINROOT_SOURCE_BASH,
          "select the Bash mode from the source filename");
    lock.lock();
    check(result.ready.wait_for(lock, 2s, [&] { return result.revision == shell_revision; }),
          "publish Bash ranges from the installed source analyzer");
    bool found_expansion = false;
    for (const auto& range : result.ranges) {
      if (shell.substr(range.begin_utf8_byte, range.end_utf8_byte - range.begin_utf8_byte) == "${PWD}")
        found_expansion = range.color_role == PLAINROOT_UI_COLOR_TERTIARY_V3;
    }
    check(found_expansion, "map a shell expansion after multibyte text to the property color");
    lock.unlock();

    const auto before_large = analyzer.counts();
    const std::string oversized(PLAINROOT_SOURCE_MAX_HIGHLIGHT_BYTES + 1, 'x');
    analyzer.submit("large.cpp", oversized);
    check(!analyzer.current(shell_revision), "invalidate a queued result following a file change");
    lock.lock();
    check(!result.ready.wait_for(lock, 120ms, [&] { return result.revision != shell_revision; }),
          "oversized sources do not publish syntax ranges");
    const auto after_large = analyzer.counts();
    check(after_large.scans == before_large.scans && after_large.oversized == before_large.oversized + 1,
          "oversized input bypasses the parser");
    lock.unlock();
    analyzer.submit("notes.txt", sample);
    lock.lock();
    check(!result.ready.wait_for(lock, 120ms, [&] { return result.revision != shell_revision; }),
          "unknown languages do not publish syntax ranges");
    lock.unlock();
    constexpr uint64_t override_revision = shell_revision + 3;
    check(analyzer.submit("notes.txt", shell, PLAINROOT_SOURCE_BASH) == PLAINROOT_SOURCE_BASH,
          "the explicit mode overrides filename detection");
    lock.lock();
    check(result.ready.wait_for(lock, 2s, [&] { return result.revision == override_revision; }),
          "the explicit mode publishes shell colors");
    lock.unlock();
    check(analyzer.submit("known.sh", shell, PLAINROOT_SOURCE_TEXT) == PLAINROOT_SOURCE_TEXT,
          "plain-text override suppresses filename highlighting");
    lock.lock();
    check(!result.ready.wait_for(lock, 120ms, [&] { return result.revision != override_revision; }),
          "plain-text override never publishes color ranges");
    lock.unlock();
    analyzer.stop();
    std::cout << "256 source snapshots of " << edited.size() << " bytes, "
              << std::chrono::duration<double, std::milli>(submitted - started).count()
              << " ms total submission time, "
              << std::chrono::duration<double, std::milli>(finished - submitted).count()
              << " ms to the final result, " << burst_deliveries << " result(s) published\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
