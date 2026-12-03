#pragma once

#include <plainroot/auth/auth.h>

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

class ProfileOperation {
 public:
  ProfileOperation(CredentialProvider provider, std::string_view name, std::stop_token stop);
  plainroot_auth_result_v1 status() const { return status_; }
  plainroot_auth_profile* profile() const { return profile_.get(); }
  plainroot_auth_operation* operation() const { return operation_.get(); }

 private:
  struct Cancel {
    plainroot_auth_operation* operation;
    void operator()() const { plainroot_auth_operation_cancel_v1(operation); }
  };
  std::unique_ptr<plainroot_auth_profile, decltype(&plainroot_auth_profile_destroy_v1)>
      profile_{nullptr, plainroot_auth_profile_destroy_v1};
  std::unique_ptr<plainroot_auth_operation, decltype(&plainroot_auth_operation_destroy_v1)>
      operation_{plainroot_auth_operation_create_v1(), plainroot_auth_operation_destroy_v1};
  std::stop_callback<Cancel> canceled_;
  plainroot_auth_result_v1 status_ = PLAINROOT_AUTH_OK;
};

CredentialStatus credential_status_from_auth(plainroot_auth_result_v1 status);

struct Credential {
  CredentialStatus status;
  Secret value;
};

bool valid_credential_profile(std::string_view profile);
bool valid_api_key(std::string_view value);
std::string_view secret_bytes(const Secret& value);
#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
Credential read_credential(CredentialProvider provider, std::string_view profile,
                           std::stop_token stop);
#endif
CredentialStatus save_credential(CredentialProvider provider, std::string_view profile,
                                 const Secret& value, std::stop_token stop);
CredentialStatus remove_credential(CredentialProvider provider, std::string_view profile,
                                   std::stop_token stop);

}  // namespace plainroot::ide
