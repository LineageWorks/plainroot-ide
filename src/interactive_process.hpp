#pragma once

#include <chrono>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::ide {

enum class ChannelStatus {
  ok, unavailable, closed, protocol_error, timed_out, canceled, ineligible, rejected,
};

using ChannelClock = std::chrono::steady_clock;

class InteractiveProcess {
 public:
  InteractiveProcess() = default;
  ~InteractiveProcess();
  InteractiveProcess(const InteractiveProcess&) = delete;
  InteractiveProcess& operator=(const InteractiveProcess&) = delete;

  ChannelStatus start(const std::filesystem::path& directory, const std::vector<std::string>& arguments);
  ChannelStatus write(std::string_view bytes, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus read(std::span<char> buffer, size_t& count, ChannelClock::time_point deadline, std::stop_token stop);
  void close(std::chrono::milliseconds grace = {}) noexcept;
  int child_id() const noexcept { return child_; }
  bool running() const noexcept { return socket_ >= 0; }

 private:
  int socket_ = -1;
  int child_ = -1;
};

}  // namespace plainroot::ide
