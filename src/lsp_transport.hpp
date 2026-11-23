#pragma once

#include <jansson.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace plainroot::ide {

enum class LspStatus {
  ok, unavailable, closed, protocol_error, timed_out, canceled,
  ineligible, rejected,
};

using LspJson = std::unique_ptr<json_t, decltype(&json_decref)>;
using LspClock = std::chrono::steady_clock;

class LspTransport {
 public:
  LspTransport() = default;
  ~LspTransport();
  LspTransport(const LspTransport&) = delete;
  LspTransport& operator=(const LspTransport&) = delete;

  LspStatus start(const std::filesystem::path& directory,
                  const std::vector<std::string>& arguments);
  LspStatus send(const json_t* message, LspClock::time_point deadline, std::stop_token stop);
  LspStatus receive(LspJson& message, LspClock::time_point deadline, std::stop_token stop);
  void close() noexcept;
  bool running() const noexcept { return socket_ >= 0; }

 private:
  int socket_ = -1;
  int child_ = -1;
  std::string input_;
};

}  // namespace plainroot::ide
