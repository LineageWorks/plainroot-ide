#pragma once

#include "interactive_process.hpp"

#include <jansson.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace plainroot::ide {

using LspStatus = ChannelStatus;
using LspJson = std::unique_ptr<json_t, decltype(&json_decref)>;
using LspClock = ChannelClock;

class LspTransport {
 public:
  LspTransport() = default;
  LspTransport(const LspTransport&) = delete;
  LspTransport& operator=(const LspTransport&) = delete;

  LspStatus start(const std::filesystem::path& directory,
                  const std::vector<std::string>& arguments);
  LspStatus send(const json_t* message, LspClock::time_point deadline, std::stop_token stop);
  LspStatus receive(LspJson& message, LspClock::time_point deadline, std::stop_token stop);
  void close() noexcept;
  bool running() const noexcept { return process_.running(); }

 private:
  InteractiveProcess process_;
  std::string input_;
};

}  // namespace plainroot::ide
