#pragma once

#include "codex_session.hpp"

namespace plainroot::ide {

enum class CodexNetwork { isolated, provider };

// Each operation owns a child and an exclusive lease on the IDE's Codex
// profile for the lifetime of that child.
class CodexRuntime {
 public:
  CodexRuntime() = default;
  ~CodexRuntime();
  CodexRuntime(const CodexRuntime&) = delete;
  CodexRuntime& operator=(const CodexRuntime&) = delete;

  ChannelStatus start(const std::filesystem::path& executable, const std::filesystem::path& state_root,
                      CodexNetwork network, std::stop_token stop = {});
  CodexSession& session() { return *session_; }

 private:
  void release();

  std::unique_ptr<CodexSession> session_;
  int profile_ = -1;
};

}  // namespace plainroot::ide
