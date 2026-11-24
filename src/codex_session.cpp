#include "codex_session.hpp"

#include <array>
#include <cstdlib>
#include <unordered_map>

namespace plainroot::ide {
namespace {

using namespace std::chrono_literals;
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
constexpr size_t frame_limit = 256 * 1024;
constexpr size_t output_limit = 128 * 1024;
constexpr size_t event_limit = 8;

Json own(json_t* value) { return Json(value, json_decref); }
Json retain(json_t* value) { return own(json_incref(value)); }

std::string_view string_field(const json_t* object, const char* field) {
  const auto* value = json_object_get(object, field);
  const char* string = json_string_value(value);
  return string ? std::string_view(string, json_string_length(value)) : std::string_view{};
}

bool valid_id(std::string_view value) { return !value.empty() && value.size() <= 128; }

bool is_turn_event(std::string_view name) {
  return name == "item/agentMessage/delta" || name == "item/started" ||
      name == "item/completed" || name == "turn/completed";
}

}  // namespace

ChannelStatus CodexSession::disconnect(ChannelStatus status) {
  process_.close(80ms);
  input_.clear();
  early_events_.clear();
  login_id_.clear();
  return status;
}

ChannelStatus CodexSession::connect(const std::filesystem::path& directory,
                                    const std::vector<std::string>& launcher,
                                    std::filesystem::path server_cwd, const std::filesystem::path& profile,
                                    std::stop_token stop) {
  disconnect(ChannelStatus::closed);
  if (stop.stop_requested()) return ChannelStatus::canceled;
  if (!directory.is_absolute() || !server_cwd.is_absolute() || !profile.is_absolute())
    return ChannelStatus::ineligible;
  auto status = process_.start(directory, launcher);
  if (status != ChannelStatus::ok) return status;
  server_cwd_ = std::move(server_cwd);
  request_id_ = 0;
  const auto deadline = ChannelClock::now() + 10s;
  auto result = own(nullptr);
  status = request("initialize", own(json_pack("{s:{s:s,s:s,s:s}}",
      "clientInfo", "name", "plainroot_ide", "title", "Plainroot IDE", "version", "0.1.0")),
      result, deadline, stop);
  if (status != ChannelStatus::ok) return disconnect(status);
  if (string_field(result.get(), "userAgent").empty()) return disconnect(ChannelStatus::protocol_error);
  if (string_field(result.get(), "codexHome") != profile.native()) return disconnect(ChannelStatus::rejected);
  const auto notification = own(json_pack("{s:s}", "method", "initialized"));
  status = send(notification.get(), deadline, stop);
  return status == ChannelStatus::ok ? status : disconnect(status);
}

ChannelStatus CodexSession::send(const json_t* message, ChannelClock::time_point deadline,
                                 std::stop_token stop) {
  const std::unique_ptr<char, decltype(&std::free)> bytes(
      message ? json_dumps(message, JSON_COMPACT) : nullptr, std::free);
  if (!bytes) return ChannelStatus::protocol_error;
  std::string wire(bytes.get());
  if (wire.size() > frame_limit) return ChannelStatus::protocol_error;
  wire += '\n';
  return process_.write(wire, deadline, stop);
}

ChannelStatus CodexSession::receive(Json& message, ChannelClock::time_point deadline,
                                    std::stop_token stop) {
  std::array<char, 8192> bytes{};
  while (!stop.stop_requested()) {
    if (ChannelClock::now() >= deadline) return ChannelStatus::timed_out;
    const auto end = input_.find('\n');
    if (end != std::string::npos) {
      if (end > frame_limit) return ChannelStatus::protocol_error;
      message.reset(json_loadb(input_.data(), end, JSON_REJECT_DUPLICATES, nullptr));
      input_.erase(0, end + 1);
      return json_is_object(message.get()) ? ChannelStatus::ok : ChannelStatus::protocol_error;
    }
    if (input_.size() > frame_limit) return ChannelStatus::protocol_error;
    size_t count = 0;
    const auto status = process_.read(bytes, count, deadline, stop);
    if (status != ChannelStatus::ok) return status;
    input_.append(bytes.data(), count);
  }
  return ChannelStatus::canceled;
}

ChannelStatus CodexSession::refuse(const json_t* message, ChannelClock::time_point deadline,
                                   std::stop_token stop) {
  auto* id = json_object_get(message, "id");
  if (!json_is_string(id) && !json_is_integer(id)) return ChannelStatus::protocol_error;
  const auto method = string_field(message, "method");
  const bool approval = method == "item/commandExecution/requestApproval" ||
      method == "item/fileChange/requestApproval";
  const auto reply = approval
      ? own(json_pack("{s:O,s:{s:s}}", "id", id, "result", "decision", "decline"))
      : own(json_pack("{s:O,s:{s:i,s:s}}", "id", id, "error", "code", -32601,
                      "message", "Client operation unavailable"));
  const auto status = send(reply.get(), deadline, stop);
  return status == ChannelStatus::ok ? ChannelStatus::rejected : status;
}

ChannelStatus CodexSession::next(Json& message, ChannelClock::time_point deadline, std::stop_token stop) {
  if (stop.stop_requested()) return ChannelStatus::canceled;
  if (!early_events_.empty()) {
    message = std::move(early_events_.front());
    early_events_.pop_front();
    return ChannelStatus::ok;
  }
  const auto status = receive(message, deadline, stop);
  if (status != ChannelStatus::ok) return status;
  const auto method = string_field(message.get(), "method");
  if (method.empty()) return ChannelStatus::protocol_error;
  if (json_object_get(message.get(), "id")) return refuse(message.get(), deadline, stop);
  return ChannelStatus::ok;
}

ChannelStatus CodexSession::request(const char* method, Json params, Json& result,
                                    ChannelClock::time_point deadline, std::stop_token stop,
                                    bool capture_events) {
  if (!params) return ChannelStatus::protocol_error;
  const auto id = ++request_id_;
  const auto message = own(json_pack("{s:s,s:I,s:O}", "method", method, "id", id, "params", params.get()));
  auto status = send(message.get(), deadline, stop);
  if (status != ChannelStatus::ok) return status;
  auto reply = own(nullptr);
  while ((status = receive(reply, deadline, stop)) == ChannelStatus::ok) {
    auto* reply_id = json_object_get(reply.get(), "id");
    const auto notification = string_field(reply.get(), "method");
    if (!notification.empty()) {
      if (reply_id) return refuse(reply.get(), deadline, stop);
      if (capture_events &&
          (is_turn_event(notification) || notification == "account/login/completed")) {
        if (early_events_.size() == event_limit) return ChannelStatus::protocol_error;
        early_events_.push_back(std::move(reply));
      }
      continue;
    }
    if (!json_is_integer(reply_id) || json_integer_value(reply_id) != id)
      return ChannelStatus::protocol_error;
    result = retain(json_object_get(reply.get(), "result"));
    const auto* error = json_object_get(reply.get(), "error");
    if (json_is_object(error) && !result) return ChannelStatus::rejected;
    return json_is_object(result.get()) && !error ? ChannelStatus::ok : ChannelStatus::protocol_error;
  }
  return status;
}

ChannelStatus CodexSession::account(CodexAccount& state, std::stop_token stop) {
  state = CodexAccount::signed_out;
  auto result = own(nullptr);
  const auto status = request("account/read", own(json_pack("{s:b}", "refreshToken", 0)),
                              result, ChannelClock::now() + 10s, stop);
  if (status != ChannelStatus::ok) return disconnect(status);
  const auto* account = json_object_get(result.get(), "account");
  const auto* requires_auth = json_object_get(result.get(), "requiresOpenaiAuth");
  if (!json_is_boolean(requires_auth)) return disconnect(ChannelStatus::protocol_error);
  if (!json_is_true(requires_auth)) state = CodexAccount::unsupported;
  else if (!account || json_is_null(account)) state = CodexAccount::signed_out;
  else if (string_field(account, "type") == "chatgpt") state = CodexAccount::chatgpt;
  else state = CodexAccount::unsupported;
  return ChannelStatus::ok;
}

ChannelStatus CodexSession::verify_tool_policy(std::stop_token stop) {
  auto result = own(nullptr);
  const auto status = request("config/read", own(json_pack("{s:s,s:b}",
      "cwd", server_cwd_.c_str(), "includeLayers", 0)), result, ChannelClock::now() + 10s, stop);
  if (status != ChannelStatus::ok) return disconnect(status);
  const auto* config = json_object_get(result.get(), "config");
  const auto* features = json_object_get(config, "features");
  const auto* servers = json_object_get(config, "mcp_servers");
  if (string_field(config, "web_search") != "disabled" || !json_is_object(servers) ||
      json_object_size(servers) != 0) return disconnect(ChannelStatus::rejected);
  for (const auto* disabled : {"apps", "plugins", "remote_plugin", "hooks", "shell_tool",
                               "view_image", "multi_agent", "goals", "memories"}) {
    if (!json_is_false(json_object_get(features, disabled))) return disconnect(ChannelStatus::rejected);
  }
  return ChannelStatus::ok;
}

ChannelStatus CodexSession::start_login(CodexDeviceLogin& login, std::stop_token stop) {
  login.user_code.clear();
  if (!login_id_.empty()) return ChannelStatus::ineligible;
  auto result = own(nullptr);
  const auto status = request("account/login/start", own(json_pack("{s:s}", "type", "chatgptDeviceCode")),
                              result, ChannelClock::now() + 25s, stop, true);
  if (status != ChannelStatus::ok) return disconnect(status);
  const auto id = string_field(result.get(), "loginId");
  const auto code = string_field(result.get(), "userCode");
  if (string_field(result.get(), "type") != "chatgptDeviceCode" ||
      string_field(result.get(), "verificationUrl") != CodexDeviceLogin::verification_url ||
      !valid_id(id) || code.empty() || code.size() > 32 ||
      code.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-") != std::string_view::npos)
    return disconnect(ChannelStatus::protocol_error);
  login_id_ = id;
  login.user_code = code;
  return ChannelStatus::ok;
}

ChannelStatus CodexSession::wait_for_login(std::stop_token stop) {
  if (login_id_.empty()) return ChannelStatus::ineligible;
  const auto deadline = ChannelClock::now() + 15min;
  auto event = own(nullptr);
  ChannelStatus status;
  while ((status = next(event, deadline, stop)) == ChannelStatus::ok) {
    if (string_field(event.get(), "method") != "account/login/completed") continue;
    const auto* params = json_object_get(event.get(), "params");
    if (string_field(params, "loginId") != login_id_) continue;
    login_id_.clear();
    const auto* success = json_object_get(params, "success");
    if (!json_is_boolean(success)) return disconnect(ChannelStatus::protocol_error);
    return json_is_true(success) ? ChannelStatus::ok : ChannelStatus::rejected;
  }
  if (status == ChannelStatus::canceled || status == ChannelStatus::timed_out) {
    if (cancel_login() != ChannelStatus::ok) return disconnect(status);
    return status;
  }
  return disconnect(status);
}

ChannelStatus CodexSession::cancel_login() {
  if (login_id_.empty()) return ChannelStatus::ineligible;
  auto result = own(nullptr);
  const auto status = request("account/login/cancel",
      own(json_pack("{s:s}", "loginId", login_id_.c_str())), result, ChannelClock::now() + 2s, {});
  login_id_.clear();
  early_events_.clear();
  if (status != ChannelStatus::ok) return disconnect(status);
  const auto outcome = string_field(result.get(), "status");
  return outcome == "canceled" || outcome == "notFound" ? ChannelStatus::ok
                                                       : disconnect(ChannelStatus::protocol_error);
}

ChannelStatus CodexSession::logout(std::stop_token stop) {
  if (!login_id_.empty()) return ChannelStatus::ineligible;
  auto result = own(nullptr);
  const auto status = request("account/logout", own(json_object()), result, ChannelClock::now() + 10s, stop);
  return disconnect(status);
}

ChannelStatus CodexSession::open_thread(std::string& thread_id, std::stop_token stop) {
  auto result = own(nullptr);
  const auto status = request("thread/start", own(json_pack("{s:s,s:b,s:s,s:s,s:s}",
      "cwd", server_cwd_.c_str(), "ephemeral", 1, "approvalPolicy", "never",
      "sandbox", "read-only", "modelProvider", "openai")),
      result, ChannelClock::now() + 15s, stop);
  if (status != ChannelStatus::ok) return status;
  const auto* thread = json_object_get(result.get(), "thread");
  const auto* sandbox = json_object_get(result.get(), "sandbox");
  const auto* network = json_object_get(sandbox, "networkAccess");
  const auto* instructions = json_object_get(result.get(), "instructionSources");
  const auto id = string_field(thread, "id");
  if (!valid_id(id) || !json_is_true(json_object_get(thread, "ephemeral")) ||
      string_field(result.get(), "modelProvider") != "openai" ||
      string_field(result.get(), "cwd") != server_cwd_.native() ||
      string_field(result.get(), "approvalPolicy") != "never" ||
      string_field(sandbox, "type") != "readOnly" || (network && !json_is_false(network)) ||
      (instructions && (!json_is_array(instructions) || json_array_size(instructions))))
    return ChannelStatus::rejected;
  thread_id = id;
  return ChannelStatus::ok;
}

ChannelStatus CodexSession::interrupt(const std::string& thread_id, const std::string& turn_id) {
  auto result = own(nullptr);
  const auto deadline = ChannelClock::now() + 2s;
  const auto status = request("turn/interrupt",
      own(json_pack("{s:s,s:s}", "threadId", thread_id.c_str(), "turnId", turn_id.c_str())),
      result, deadline, {}, true);
  if (status == ChannelStatus::ok) {
    auto event = own(nullptr);
    while (next(event, deadline, {}) == ChannelStatus::ok) {
      if (string_field(event.get(), "method") != "turn/completed") continue;
      const auto* params = json_object_get(event.get(), "params");
      if (string_field(params, "threadId") == thread_id &&
          string_field(json_object_get(params, "turn"), "id") == turn_id) break;
    }
  }
  return disconnect(ChannelStatus::canceled);
}

bool CodexSession::valid_prompt(std::string_view prompt) {
  return !prompt.empty() && prompt.size() <= prompt_limit && !prompt.contains('\0') &&
      prompt.find_first_not_of(" \t\r\n") != std::string_view::npos &&
      own(json_stringn(prompt.data(), prompt.size())) != nullptr;
}

ChannelStatus CodexSession::run(std::string_view prompt, const Delta& on_delta, std::stop_token stop) {
  if (stop.stop_requested()) return ChannelStatus::canceled;
  if (!login_id_.empty() || !valid_prompt(prompt))
    return ChannelStatus::ineligible;
  const auto value = own(json_stringn(prompt.data(), prompt.size()));
  if (!value) return ChannelStatus::ineligible;
  CodexAccount state;
  auto status = account(state, stop);
  if (status != ChannelStatus::ok) return status;
  if (state != CodexAccount::chatgpt) return ChannelStatus::ineligible;
  std::string thread_id;
  status = open_thread(thread_id, stop);
  if (status != ChannelStatus::ok) return disconnect(status);
  auto result = own(nullptr);
  status = request("turn/start", own(json_pack("{s:s,s:[{s:s,s:O,s:[]}]}",
      "threadId", thread_id.c_str(), "input", "type", "text", "text", value.get(), "text_elements")),
      result, ChannelClock::now() + 15s, stop, true);
  if (status != ChannelStatus::ok) return disconnect(status);
  const std::string turn_id(string_field(json_object_get(result.get(), "turn"), "id"));
  if (!valid_id(turn_id)) return disconnect(ChannelStatus::protocol_error);
  auto event = own(nullptr);
  std::unordered_map<std::string, std::string> streamed;
  size_t total = 0;
  const auto deadline = ChannelClock::now() + 3min;
  while ((status = next(event, deadline, stop)) == ChannelStatus::ok) {
    const auto method = string_field(event.get(), "method");
    if (!is_turn_event(method)) continue;
    const auto* params = json_object_get(event.get(), "params");
    if (string_field(params, "threadId") != thread_id) continue;
    if (method == "turn/completed") {
      const auto* turn = json_object_get(params, "turn");
      if (string_field(turn, "id") != turn_id) continue;
      const auto outcome = string_field(turn, "status");
      if (outcome == "completed" && total != 0) return disconnect(ChannelStatus::ok);
      if (outcome == "interrupted") return disconnect(ChannelStatus::canceled);
      return disconnect(outcome == "failed" ? ChannelStatus::rejected : ChannelStatus::protocol_error);
    }
    if (string_field(params, "turnId") != turn_id) continue;
    std::string_view id, delta;
    if (method == "item/agentMessage/delta") {
      id = string_field(params, "itemId");
      delta = string_field(params, "delta");
    } else {
      const auto* item = json_object_get(params, "item");
      const auto type = string_field(item, "type");
      if (type != "agentMessage" && type != "userMessage" && type != "reasoning" &&
          type != "plan" && type != "contextCompaction")
        return disconnect(ChannelStatus::rejected);
      if (method != "item/completed" || type != "agentMessage") continue;
      id = string_field(item, "id");
      if (!valid_id(id)) return disconnect(ChannelStatus::protocol_error);
      const auto final = string_field(item, "text");
      const auto existing = streamed.find(std::string(id));
      if (existing == streamed.end()) delta = final;
      else {
        if (!final.starts_with(existing->second)) return disconnect(ChannelStatus::protocol_error);
        delta = final.substr(existing->second.size());
      }
    }
    if (!valid_id(id) || delta.size() > output_limit - total)
      return disconnect(ChannelStatus::protocol_error);
    if (delta.empty()) continue;
    total += delta.size();
    streamed[std::string(id)].append(delta);
    if (streamed.size() > 32) return disconnect(ChannelStatus::protocol_error);
    if (on_delta) on_delta(delta);
  }
  if (status == ChannelStatus::canceled) return interrupt(thread_id, turn_id);
  if (status == ChannelStatus::timed_out) {
    interrupt(thread_id, turn_id);
    return status;
  }
  return disconnect(status);
}

}  // namespace plainroot::ide
