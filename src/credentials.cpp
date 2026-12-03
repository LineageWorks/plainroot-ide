#include "credentials.hpp"

#include <algorithm>
#include <string>

namespace plainroot::ide {
namespace {

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
constexpr auto* schema_name = "org.plainroot.IDE.Credential";
const SecretSchema schema = [] {
  SecretSchema value{};
  value.name = schema_name;
  value.attributes[0] = {"provider", SECRET_SCHEMA_ATTRIBUTE_STRING};
  value.attributes[1] = {"profile", SECRET_SCHEMA_ATTRIBUTE_STRING};
  return value;
}();

const char* provider_attribute(CredentialProvider provider) {
  return provider == CredentialProvider::openai ? "openai-api-key" : "github-personal-access-token";
}

struct ServiceRequest {
  struct Cancel {
    GCancellable* handle;
    void operator()() const { g_cancellable_cancel(handle); }
  };
  std::unique_ptr<GCancellable, decltype(&g_object_unref)>
      cancel{g_cancellable_new(), g_object_unref};
  std::stop_callback<Cancel> on_stop;
  std::unique_ptr<SecretService, decltype(&g_object_unref)> service{nullptr, g_object_unref};
  std::unique_ptr<GHashTable, decltype(&g_hash_table_unref)> attributes{nullptr, g_hash_table_unref};
  GError* error = nullptr;

  ServiceRequest(CredentialProvider provider, std::string_view profile, std::stop_token stop)
      : on_stop(stop, Cancel{cancel.get()}) {
    attributes.reset(secret_attributes_build(&schema, "provider", provider_attribute(provider),
                                              "profile", std::string(profile).c_str(), nullptr));
    service.reset(secret_service_get_sync(SECRET_SERVICE_OPEN_SESSION, cancel.get(), &error));
  }
  ~ServiceRequest() { g_clear_error(&error); }

  CredentialStatus failure() const {
    return g_cancellable_is_cancelled(cancel.get()) ? CredentialStatus::canceled
                                                     : CredentialStatus::unavailable;
  }
};

#endif

template <typename Mutation>
CredentialStatus mutate_credential(CredentialProvider provider, std::string_view name,
                                   std::stop_token stop, Mutation mutation) {
  const ProfileOperation request(provider, name, stop, true);
  if (request.status() != PLAINROOT_AUTH_OK) return credential_status_from_auth(request.status());
  auto result = mutation(request.profile(), request.operation());
  if (result == PLAINROOT_AUTH_LOCKED) {
    result = plainroot_auth_profile_unlock_v1(request.profile(), request.operation());
    if (result == PLAINROOT_AUTH_OK)
      result = mutation(request.profile(), request.operation());
  }
  return credential_status_from_auth(result);
}

}  // namespace

ProfileOperation::ProfileOperation(CredentialProvider provider, std::string_view name,
                                   std::stop_token stop, bool allow_keyring_prompts)
    : operation_(allow_keyring_prompts ? plainroot_auth_operation_create_interactive_v1()
                                       : plainroot_auth_operation_create_v1(),
                 plainroot_auth_operation_destroy_v1),
      canceled_(stop, Cancel{operation_.get()}) {
  if (!operation_) {
    status_ = PLAINROOT_AUTH_OUT_OF_MEMORY;
    return;
  }
  const auto type = provider == CredentialProvider::openai
      ? PLAINROOT_AUTH_OPENAI_API_KEY : PLAINROOT_AUTH_GITHUB_PAT;
  plainroot_auth_profile* profile = nullptr;
  status_ = plainroot_auth_profile_open_v1(type, name.data(), name.size(), &profile);
  profile_.reset(profile);
}

CredentialStatus credential_status_from_auth(plainroot_auth_result_v1 status) {
  switch (status) {
    case PLAINROOT_AUTH_OK: return CredentialStatus::ok;
    case PLAINROOT_AUTH_MISSING: return CredentialStatus::missing;
    case PLAINROOT_AUTH_CANCELLED: return CredentialStatus::canceled;
    case PLAINROOT_AUTH_INVALID_ARGUMENT: return CredentialStatus::invalid;
    default: return CredentialStatus::unavailable;
  }
}

bool valid_credential_profile(std::string_view profile) {
  return !profile.empty() && profile.size() <= 64 && std::ranges::all_of(profile, [](char c) {
    return g_ascii_isalnum(c) || c == '.' || c == '_' || c == '-';
  });
}

bool valid_api_key(std::string_view value) {
  // Provider keys are bearer tokens. Permit printable ASCII without spaces
  // and reject anything that could change the structure of an HTTP header.
  return !value.empty() && value.size() <= 1024 &&
      std::ranges::all_of(value, [](unsigned char c) { return c >= 0x21 && c <= 0x7e; });
}

std::string_view secret_bytes(const Secret& value) {
  if (!value) return {};
  gsize size = 0;
  const auto* bytes = secret_value_get(value.get(), &size);
  return {bytes, size};
}

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
Credential read_credential(CredentialProvider provider, std::string_view profile,
                           std::stop_token stop) {
  if (!valid_credential_profile(profile)) return {CredentialStatus::invalid, {}};
  if (stop.stop_requested()) return {CredentialStatus::canceled, {}};
  ServiceRequest request(provider, profile, stop);
  if (!request.service) return {request.failure(), {}};
  Secret value(secret_service_lookup_sync(request.service.get(), &schema, request.attributes.get(),
                                          request.cancel.get(), &request.error));
  if (request.error) return {request.failure(), {}};
  if (!value) return {CredentialStatus::missing, {}};
  if (!valid_api_key(secret_bytes(value))) return {CredentialStatus::invalid, {}};
  return {CredentialStatus::ok, std::move(value)};
}

#endif

CredentialStatus save_credential(CredentialProvider provider, std::string_view profile,
                                 const Secret& value, std::stop_token stop) {
  const auto bytes = secret_bytes(value);
  if (!valid_api_key(bytes)) return CredentialStatus::invalid;
  return mutate_credential(provider, profile, stop, [&](auto* selected, auto* operation) {
    return plainroot_auth_profile_set_credential_v1(
        selected, bytes.data(), bytes.size(), operation);
  });
}

CredentialStatus remove_credential(CredentialProvider provider, std::string_view profile,
                                   std::stop_token stop) {
  return mutate_credential(provider, profile, stop, plainroot_auth_profile_remove_credential_v1);
}

}  // namespace plainroot::ide
