#include "openai_responses.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace plainroot::ide;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void streaming(std::string_view base) {
  const OpenAIRequest request{"fixture", "test-model", "Synthetic prompt ∆"};
  const OpenAILookup present = [](std::string_view profile, std::stop_token) -> Credential {
    if (profile != "fixture") return {CredentialStatus::missing, {}};
    return {CredentialStatus::ok, Secret(secret_value_new("fixture-only-token", -1, "text/plain"))};
  };
  std::string output;
  const auto append = [&](std::string_view delta) { output += delta; };
  const auto run = [&](std::string_view path, const OpenAILookup& lookup, const OpenAIUpdate& update,
                       std::stop_token stop = {}) {
    return request_openai(request, lookup, update, stop, std::string(base) + std::string(path));
  };
  const auto streamed = run("/stream", present, append);
  if (streamed != OpenAIStatus::ok)
    std::cerr << "Stream status " << static_cast<int>(streamed) << '\n';
  check(streamed == OpenAIStatus::ok && output == "draft ∆",
        "decode fragmented text and final Responses event");
  output.clear();
  std::stop_source cancel;
  check(run("/cancel", present, [&](std::string_view delta) {
    append(delta);
    cancel.request_stop();
  }, cancel.get_token()) == OpenAIStatus::canceled && output == "first",
        "cancel an active request after its first visible update");
  output.clear();
  check(run("/denied", present, append) == OpenAIStatus::credential_rejected && output.empty(),
        "classify rejected credentials and discard the raw remote error");
  check(run("/redirect", present, append) == OpenAIStatus::provider_error && output.empty(),
        "reject redirects carrying account authorization");
  check(run("/incomplete", present, append) == OpenAIStatus::invalid_stream,
        "require a semantic completion event");
  output.clear();
  check(run("/incorrect-media", present, append) == OpenAIStatus::invalid_stream && output.empty(),
        "require the response stream content type");
  check(run("/never", [](std::string_view, std::stop_token) {
    return Credential{CredentialStatus::missing, {}};
  }, append) == OpenAIStatus::key_missing && output.empty(), "no request after key removal");
  check(run("/never", [](std::string_view, std::stop_token) {
    return Credential{CredentialStatus::unavailable, {}};
  }, append) == OpenAIStatus::store_unavailable && output.empty(), "no request without a secret store");
  check(run("/never", present, append, cancel.get_token()) == OpenAIStatus::canceled && output.empty(),
        "cancel before credential lookup");
  check(!valid_openai_request(OpenAIRequest{"default", "test model", "prompt"}) &&
        !valid_api_key("token\r\nauth"), "reject invalid model and header injection");
}

void auth_migration(std::string_view mode) {
  constexpr auto profile = "migration";
  const OpenAIRequest request{profile, "fixture-model", "fixture"};
  std::string output;
  const auto append = [&](std::string_view delta) { output += delta; };
  if (mode == "--auth-remove") {
    check(remove_credential(CredentialProvider::openai, profile, {}) == CredentialStatus::ok,
          "remove the migrated OpenAI key through Auth");
    check(request_openai(request, append, {}) == OpenAIStatus::key_missing && output.empty(),
          "a removed credential cannot start an OpenAI request");
  } else {
    check(request_openai(request, append, {}) == OpenAIStatus::ok && output == "fixture output",
          "the production IDE OpenAI path streams using the adopted key");
    if (mode == "--auth-replace") {
      const Secret replacement(secret_value_new("replacement", -1, "text/plain"));
      check(save_credential(CredentialProvider::openai, profile, replacement, {}) == CredentialStatus::ok,
            "replace the adopted key without creating an extra item");
      const auto legacy = read_credential(CredentialProvider::openai, profile, {});
      check(legacy.status == CredentialStatus::ok && secret_bytes(legacy.value) == "replacement",
            "a legacy lookup reads the replacement key");
    }
  }
}

void absent() {
  const auto key = Secret(secret_value_new("fixture-only-token", -1, "text/plain"));
  check(read_credential(CredentialProvider::openai, "fixture", {}).status == CredentialStatus::unavailable,
        "lookup reports an absent Secret Service");
  check(save_credential(CredentialProvider::openai, "fixture", key, {}) == CredentialStatus::unavailable,
        "credential save requires an operating-system store");
  check(remove_credential(CredentialProvider::openai, "fixture", {}) == CredentialStatus::unavailable,
        "credential removal reports an absent store");
}

void credential_roundtrip() {
  constexpr auto profile = "synthetic-profile";
  const Secret first(secret_value_new("fake-openai-value", -1, "text/plain"));
  const Secret other(secret_value_new("fake-github-value", -1, "text/plain"));
  check(save_credential(CredentialProvider::openai, profile, first, {}) == CredentialStatus::ok,
        "store the first provider credential");
  check(save_credential(CredentialProvider::github, profile, other, {}) == CredentialStatus::ok,
        "store a second provider under the same profile name");
  const auto looked_up = read_credential(CredentialProvider::openai, profile, {});
  check(looked_up.status == CredentialStatus::ok && secret_bytes(looked_up.value) == "fake-openai-value",
        "load only the selected provider credential");
  const Secret replacement(secret_value_new("fake-openai-replacement", -1, "text/plain"));
  check(save_credential(CredentialProvider::openai, profile, replacement, {}) == CredentialStatus::ok,
        "replace the selected provider credential");
  const auto rotated = read_credential(CredentialProvider::openai, profile, {});
  check(rotated.status == CredentialStatus::ok && secret_bytes(rotated.value) == "fake-openai-replacement",
        "the replacement is used for subsequent requests");
  check(remove_credential(CredentialProvider::openai, profile, {}) == CredentialStatus::ok,
        "clear the selected provider credential");
  check(read_credential(CredentialProvider::openai, profile, {}).status == CredentialStatus::missing,
        "the removed credential cannot be reloaded");
  const auto github = read_credential(CredentialProvider::github, profile, {});
  check(github.status == CredentialStatus::ok && secret_bytes(github.value) == "fake-github-value",
        "other provider credentials are unaffected by removal");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2) return 1;
    if (std::string_view(argv[1]) == "--absent") absent();
    else if (std::string_view(argv[1]) == "--credential-roundtrip") credential_roundtrip();
    else if (std::string_view(argv[1]).starts_with("--auth-")) auth_migration(argv[1]);
    else streaming(argv[1]);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
