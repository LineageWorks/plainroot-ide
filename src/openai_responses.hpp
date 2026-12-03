#pragma once

#include "credentials.hpp"

#include <functional>
#include <string>

namespace plainroot::ide {

inline constexpr size_t openai_prompt_limit = 16 * 1024;
inline constexpr size_t openai_model_limit = 128;
inline constexpr std::string_view openai_responses_url = "https://api.openai.com/v1/responses";

struct OpenAIRequest {
  std::string profile, model, prompt;
  bool operator==(const OpenAIRequest&) const = default;
};

enum class OpenAIStatus {
  ok, invalid, key_missing, store_unavailable, credential_rejected, canceled,
  network_error, provider_error, invalid_stream, output_limit
};

bool valid_openai_request(const OpenAIRequest& request);

using OpenAIUpdate = std::function<void(std::string_view)>;

// The caller supplies the exact request approved by the user.
OpenAIStatus request_openai(const OpenAIRequest& request, const OpenAIUpdate& update,
                            std::stop_token stop);

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
using OpenAILookup = std::function<Credential(std::string_view, std::stop_token)>;
OpenAIStatus request_openai(const OpenAIRequest& request, const OpenAILookup& lookup,
                            const OpenAIUpdate& update, std::stop_token stop,
                            std::string_view endpoint = openai_responses_url);
#endif

}  // namespace plainroot::ide
