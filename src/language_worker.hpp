#pragma once

#include "clangd_client.hpp"
#include "project.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace plainroot::ide {

enum class LanguageAction { clear, diagnostics, completion, definition };

struct LanguageRequest {
  BuildProfile profile;
  std::filesystem::path file;
  std::string text;
  LanguageAction action = LanguageAction::clear;
  size_t offset = 0;
  plainroot_source_language_v1 mode = PLAINROOT_SOURCE_TEXT;
};

struct LanguageResult {
  LanguageAction action;
  size_t offset;
  LspStatus status = LspStatus::ok;
  std::vector<ClangdDiagnostic> diagnostics;
  std::vector<ClangdCompletion> completions;
  std::optional<ClangdDefinition> definition;
};

class LanguageWorker {
 public:
  explicit LanguageWorker(std::function<void(uint64_t, LanguageResult)> deliver);
  ~LanguageWorker();
  void submit(LanguageRequest request);
  void reset();
  void stop();
  bool current(uint64_t revision) const noexcept;

 private:
  void run(std::stop_token stop);
  std::function<void(uint64_t, LanguageResult)> deliver_;
  std::atomic<uint64_t> revision_ = 0;
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::optional<LanguageRequest> pending_;
  std::stop_source operation_;
  bool reset_ = false;
  std::jthread worker_;
};

}  // namespace plainroot::ide
