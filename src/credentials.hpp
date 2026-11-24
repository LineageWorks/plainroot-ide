#pragma once

#include <libsecret/secret.h>

#include <memory>
#include <stop_token>
#include <string_view>

namespace plainroot::ide {

enum class CredentialProvider { openai, github };
enum class CredentialStatus { ok, missing, unavailable, invalid, canceled };
struct SecretDeleter {
  void operator()(SecretValue* value) const noexcept { secret_value_unref(value); }
};
using Secret = std::unique_ptr<SecretValue, SecretDeleter>;

struct Credential {
  CredentialStatus status;
  Secret value;
};

bool valid_credential_profile(std::string_view profile);
bool valid_api_key(std::string_view value);
std::string_view secret_bytes(const Secret& value);
Credential read_credential(CredentialProvider provider, std::string_view profile,
                           std::stop_token stop);
CredentialStatus save_credential(CredentialProvider provider, std::string_view profile,
                                 const Secret& value, std::stop_token stop);
CredentialStatus remove_credential(CredentialProvider provider, std::string_view profile,
                                   std::stop_token stop);

}  // namespace plainroot::ide
