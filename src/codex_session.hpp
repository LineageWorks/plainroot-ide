#pragma once

#include "interactive_process.hpp"

#include <jansson.h>

#include <deque>
#include <functional>
#include <memory>

namespace plainroot::ide {

enum class CodexAccount { signed_out, chatgpt, unsupported };

struct CodexDeviceLogin {
  std::string user_code;
  static constexpr std::string_view verification_url = "https://auth.openai.com/codex/device";
};

// A synchronous protocol client for a worker thread. The caller owns the
// supervised launcher and must provide an isolated app-server profile and cwd.
class CodexSession {
 public:
  using Delta = std::function<void(std::string_view)>;

  ChannelStatus connect(const std::filesystem::path& directory, const std::vector<std::string>& launcher,
                        std::filesystem::path server_cwd, const std::filesystem::path& profile,
                        std::stop_token stop = {});
  ChannelStatus verify_tool_policy(std::stop_token stop = {});
  ChannelStatus account(CodexAccount& state, std::stop_token stop = {});
  ChannelStatus start_login(CodexDeviceLogin& login, std::stop_token stop = {});
  ChannelStatus wait_for_login(std::stop_token stop);
  ChannelStatus cancel_login();
  ChannelStatus logout(std::stop_token stop = {});

  // The caller supplies the exact text approved for disclosure by the user.
  ChannelStatus run(std::string_view reviewed_prompt, const Delta& on_delta, std::stop_token stop);
  static constexpr size_t prompt_limit = 32 * 1024;
  static bool valid_prompt(std::string_view prompt);

 private:
  using Json = std::unique_ptr<json_t, decltype(&json_decref)>;

  ChannelStatus send(const json_t* message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus receive(Json& message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus next(Json& message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus request(const char* method, Json params, Json& result, ChannelClock::time_point deadline,
                        std::stop_token stop, bool capture_events = false);
  ChannelStatus refuse(const json_t* message, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus open_thread(std::string& thread_id, std::stop_token stop);
  ChannelStatus interrupt(const std::string& thread_id, const std::string& turn_id);
  ChannelStatus disconnect(ChannelStatus status);

  InteractiveProcess process_;
  std::filesystem::path server_cwd_;
  std::string input_;
  std::string login_id_;
  std::deque<Json> early_events_;
  json_int_t request_id_ = 0;
};

}  // namespace plainroot::ide
