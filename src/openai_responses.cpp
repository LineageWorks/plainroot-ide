#include "openai_responses.hpp"

#include <plainroot/auth/provider.h>
#include <plainroot/net/net.h>

#include <jansson.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <optional>
#include <poll.h>
#include <utility>

namespace plainroot::ide {
namespace {

constexpr size_t output_limit = 64 * 1024;
constexpr size_t event_limit = 128 * 1024;
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
using namespace std::chrono_literals;

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
constexpr size_t transport_limit = 512 * 1024;
struct Authorization {
  std::array<char, 1032> buffer{};
  explicit Authorization(std::string_view key) {
    constexpr std::string_view prefix = "Bearer ";
    std::ranges::copy(prefix, buffer.begin());
    std::ranges::copy(key, buffer.begin() + prefix.size());
  }
  ~Authorization() { explicit_bzero(buffer.data(), buffer.size()); }
};
#endif

std::unique_ptr<char, decltype(&free)> serialize_request(const OpenAIRequest& request) {
  const Json body(json_pack("{s:s,s:s,s:b,s:b,s:i}", "model", request.model.c_str(),
      "input", request.prompt.c_str(), "stream", 1, "store", 0, "max_output_tokens", 2048), json_decref);
  return {body ? json_dumps(body.get(), JSON_COMPACT) : nullptr, free};
}

std::string_view json_text(const json_t* document, const char* key) {
  const auto* value = json_object_get(document, key);
  const auto* content = json_string_value(value);
  return content ? std::string_view(content, json_string_length(value)) : std::string_view{};
}

OpenAIStatus from_credential(CredentialStatus status) {
  switch (status) {
    case CredentialStatus::missing: return OpenAIStatus::key_missing;
    case CredentialStatus::unavailable: return OpenAIStatus::store_unavailable;
    case CredentialStatus::canceled: return OpenAIStatus::canceled;
    default: return OpenAIStatus::invalid;
  }
}

bool event_stream_content_type(const plainroot_net_event_v1& event) {
  for (size_t i = 0; i < event.header_count; ++i) {
    const auto& header = event.headers[i];
    if (g_ascii_strcasecmp(header.name, "Content-Type") != 0) continue;
    std::string_view value(header.value);
    value = value.substr(0, value.find(';'));
    while (value.starts_with(' ') || value.starts_with('\t')) value.remove_prefix(1);
    while (value.ends_with(' ') || value.ends_with('\t')) value.remove_suffix(1);
    constexpr std::string_view expected = "text/event-stream";
    return value.size() == expected.size() &&
        g_ascii_strncasecmp(value.data(), expected.data(), expected.size()) == 0;
  }
  return false;
}

class ResponseStream {
 public:
  ResponseStream(const OpenAIUpdate& update, std::stop_token stop)
      : update_(update), stop_(stop) {}

  bool done = false;
  OpenAIStatus status = OpenAIStatus::invalid_stream;

  plainroot_net_stream_action_v1 dispatch(const plainroot_net_event_v1& event) {
    switch (event.kind) {
      case PLAINROOT_NET_EVENT_HEADERS:
        event_stream_ = event.http_status == 200 && event_stream_content_type(event);
        break;
      case PLAINROOT_NET_EVENT_DATA:
        if (event_stream_ && !terminal_ && !failure_ &&
            !feed({reinterpret_cast<const char*>(event.data), event.data_size}))
          return PLAINROOT_NET_STREAM_CANCEL;
        publish(false);
        break;
      case PLAINROOT_NET_EVENT_COMPLETE:
        done = true;
        status = completed(event);
        if (status != OpenAIStatus::canceled) publish(true);
        break;
      default: break;
    }
    return PLAINROOT_NET_STREAM_CONTINUE;
  }

 private:
  bool fail(OpenAIStatus status) {
    failure_ = status;
    return false;
  }

  bool parse_event() {
    if (data_.empty()) return true;
    data_.pop_back();
    Json json(json_loadb(data_.data(), data_.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    data_.clear();
    const auto type = json_text(json.get(), "type");
    if (type.empty()) return fail(OpenAIStatus::invalid_stream);
    if (type == "response.completed") {
      const auto* response = json_object_get(json.get(), "response");
      if (json_text(response, "status") != "completed") return fail(OpenAIStatus::invalid_stream);
      terminal_ = true;
    } else if (type == "response.output_text.delta" || type == "response.refusal.delta") {
      const auto* value = json_object_get(json.get(), "delta");
      if (!json_is_string(value)) return fail(OpenAIStatus::invalid_stream);
      const auto delta = json_text(json.get(), "delta");
      if (delta.size() > output_limit - output_.size()) return fail(OpenAIStatus::output_limit);
      output_ += delta;
    } else if (type == "response.incomplete" || type == "response.failed" || type == "error") {
      return fail(OpenAIStatus::provider_error);
    }
    return true;
  }

  bool feed(std::string_view chunk) {
    // CR, LF and CRLF are accepted even when the transport splits a line.
    for (const char byte : chunk) {
      if (stop_.stop_requested()) return false;
      if (std::exchange(last_cr_, byte == '\r') && byte == '\n') continue;
      if (byte != '\r' && byte != '\n') {
        if (line_.size() >= event_limit) return fail(OpenAIStatus::output_limit);
        line_ += byte;
        continue;
      }
      if (line_.empty()) {
        if (!parse_event()) return false;
        if (terminal_) return true;
      } else if (line_.starts_with("data:")) {
        std::string_view payload(line_);
        payload.remove_prefix(5);
        if (payload.starts_with(' ')) payload.remove_prefix(1);
        if (payload.size() >= event_limit - data_.size()) return fail(OpenAIStatus::output_limit);
        data_ += payload;
        data_ += '\n';
      }
      line_.clear();
    }
    return true;
  }

  void publish(bool force) {
    if (stop_.stop_requested() || sent_ == output_.size()) return;
    const auto now = std::chrono::steady_clock::now();
    if (force || now >= next_update_) {
      update_(std::string_view(output_).substr(sent_));
      sent_ = output_.size();
      next_update_ = now + 65ms;
    }
  }

  OpenAIStatus completed(const plainroot_net_event_v1& event) const {
    if (stop_.stop_requested()) return OpenAIStatus::canceled;
    if (failure_) return *failure_;
    if (event.outcome == PLAINROOT_NET_OUTCOME_RESPONSE_TOO_LARGE) return OpenAIStatus::output_limit;
    if (event.outcome != PLAINROOT_NET_OUTCOME_OK) return OpenAIStatus::network_error;
    if (event.http_status == 401) return OpenAIStatus::credential_rejected;
    if (event.http_status != 200) return OpenAIStatus::provider_error;
    return terminal_ ? OpenAIStatus::ok : OpenAIStatus::invalid_stream;
  }

  const OpenAIUpdate& update_;
  std::stop_token stop_;
  std::string line_, data_, output_;
  std::optional<OpenAIStatus> failure_;
  std::chrono::steady_clock::time_point next_update_{};
  size_t sent_ = 0;
  bool last_cr_ = false, terminal_ = false, event_stream_ = false;
};

plainroot_net_stream_action_v1 response_event(const plainroot_net_event_v1* event, void* data) {
  auto& stream = *static_cast<ResponseStream*>(data);
  try {
    return stream.dispatch(*event);
  } catch (...) {
    stream.status = OpenAIStatus::network_error;
    stream.done = true;
    return PLAINROOT_NET_STREAM_CANCEL;
  }
}

int authorized_event(const plainroot_auth_provider_event_v1* event, void* data) {
  plainroot_net_event_v1 native{};
  native.http_status = event->http_status;
  native.data = static_cast<const uint8_t*>(event->data);
  native.data_size = event->data_size;
  switch (event->kind) {
    case PLAINROOT_AUTH_PROVIDER_HEADERS: {
      native.kind = PLAINROOT_NET_EVENT_HEADERS;
      static const plainroot_net_header_v1 stream_content{
          sizeof(stream_content), "Content-Type", "text/event-stream"};
      if (event->event_stream) {
        native.headers = &stream_content;
        native.header_count = 1;
      }
      break;
    }
    case PLAINROOT_AUTH_PROVIDER_DATA: native.kind = PLAINROOT_NET_EVENT_DATA; break;
    case PLAINROOT_AUTH_PROVIDER_COMPLETE: native.kind = PLAINROOT_NET_EVENT_COMPLETE; break;
    default: return 1;
  }
  return response_event(&native, data) == PLAINROOT_NET_STREAM_CONTINUE;
}

}  // namespace

bool valid_openai_request(const OpenAIRequest& request) {
  return valid_credential_profile(request.profile) && !request.model.empty() &&
      request.model.size() <= openai_model_limit &&
      std::ranges::all_of(request.model, [](char c) {
        return g_ascii_isalnum(c) || c == '-' || c == '.' || c == ':' || c == '_';
      }) && !request.prompt.empty() && request.prompt.size() <= openai_prompt_limit &&
      request.prompt.find('\0') == request.prompt.npos &&
      g_utf8_validate(request.prompt.data(), request.prompt.size(), nullptr);
}

OpenAIStatus request_openai(const OpenAIRequest& request, const OpenAIUpdate& update,
                            std::stop_token stop) {
  if (!valid_openai_request(request)) return OpenAIStatus::invalid;
  if (stop.stop_requested()) return OpenAIStatus::canceled;
  const auto serialized = serialize_request(request);
  if (!serialized) return OpenAIStatus::invalid;
  const ProfileOperation auth(CredentialProvider::openai, request.profile, stop);
  if (auth.status() != PLAINROOT_AUTH_OK)
    return from_credential(credential_status_from_auth(auth.status()));
  const plainroot_auth_provider_request_options_v1 options{
      sizeof(options), PLAINROOT_AUTH_OPENAI_RESPONSES, serialized.get(), std::strlen(serialized.get())};
  ResponseStream stream(update, stop);
  const auto result = plainroot_auth_provider_request_v1(
      auth.profile(), &options, authorized_event, &stream, auth.operation());
  if (stream.done) return stream.status;
  if (result == PLAINROOT_AUTH_CANCELLED || result == PLAINROOT_AUTH_NETWORK_ERROR ||
      result == PLAINROOT_AUTH_RESPONSE_TOO_LARGE || result == PLAINROOT_AUTH_SYSTEM_ERROR) {
    plainroot_net_event_v1 failure{};
    failure.kind = PLAINROOT_NET_EVENT_COMPLETE;
    failure.outcome = result == PLAINROOT_AUTH_RESPONSE_TOO_LARGE
        ? PLAINROOT_NET_OUTCOME_RESPONSE_TOO_LARGE : PLAINROOT_NET_OUTCOME_INTERNAL_ERROR;
    (void)response_event(&failure, &stream);
    return stream.status;
  }
  return from_credential(credential_status_from_auth(result));
}

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
OpenAIStatus request_openai(const OpenAIRequest& request, const OpenAILookup& lookup,
                            const OpenAIUpdate& update, std::stop_token stop,
                            std::string_view endpoint) {
  if (!valid_openai_request(request)) return OpenAIStatus::invalid;
  if (stop.stop_requested()) return OpenAIStatus::canceled;
  auto credential = lookup(request.profile, stop);
  if (credential.status != CredentialStatus::ok) return from_credential(credential.status);
  if (!valid_api_key(secret_bytes(credential.value))) return OpenAIStatus::invalid;
  if (stop.stop_requested()) return OpenAIStatus::canceled;

  const auto serialized = serialize_request(request);
  if (!serialized) return OpenAIStatus::invalid;
  const bool production = endpoint == openai_responses_url;
  if (!production && !endpoint.starts_with("http://127.0.0.1:")) return OpenAIStatus::invalid;
  const std::string url(endpoint);
  plainroot_net_client* raw = nullptr;
  if (plainroot_net_client_create_v1(nullptr, &raw) != PLAINROOT_NET_OK)
    return OpenAIStatus::network_error;
  const std::unique_ptr<plainroot_net_client, decltype(&plainroot_net_client_release_v1)>
      client(raw, plainroot_net_client_release_v1);
  uint64_t id = 0;
  {
    const Authorization bearer(secret_bytes(credential.value));
    credential.value.reset();
    const plainroot_net_header_v1 headers[] = {
      {sizeof(plainroot_net_header_v1), "Authorization", bearer.buffer.data()},
      {sizeof(plainroot_net_header_v1), "Content-Type", "application/json"},
      {sizeof(plainroot_net_header_v1), "Accept", "text/event-stream"},
    };
    plainroot_net_request_options_v1 options{};
    options.struct_size = sizeof(options);
    options.method = "POST";
    options.url = url.c_str();
    options.headers = headers;
    options.header_count = std::size(headers);
    options.body = serialized.get();
    options.body_size = std::strlen(serialized.get());
    options.response_mode = PLAINROOT_NET_RESPONSE_STREAMED;
    options.redirect_policy = PLAINROOT_NET_REDIRECT_NONE;
    options.proxy_policy = production ? PLAINROOT_NET_PROXY_SYSTEM : PLAINROOT_NET_PROXY_DISABLED;
    options.maximum_response_bytes = transport_limit;
    options.total_timeout_ms = 120000;
    if (plainroot_net_client_submit_v1(client.get(), &options, &id) != PLAINROOT_NET_OK)
      return OpenAIStatus::network_error;
  }

  ResponseStream stream(update, stop);
  pollfd readiness{plainroot_net_client_notification_fd_v1(client.get()), POLLIN, 0};
  while (!stream.done) {
    if (stop.stop_requested()) {
      (void)plainroot_net_client_cancel_v1(client.get(), id);
      return OpenAIStatus::canceled;
    }
    const auto ready = poll(&readiness, 1, 35);
    if (ready < 0 && errno != EINTR) return OpenAIStatus::network_error;
    if (ready > 0) {
      if (readiness.revents & (POLLERR | POLLHUP | POLLNVAL)) return OpenAIStatus::network_error;
      size_t dispatched = 0;
      if (plainroot_net_client_dispatch_v1(client.get(), 24, response_event, &stream,
                                            &dispatched) != PLAINROOT_NET_OK)
        return OpenAIStatus::network_error;
    }
  }
  return stream.status;
}

#endif

}  // namespace plainroot::ide
