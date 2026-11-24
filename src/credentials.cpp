#include "credentials.hpp"

#include <algorithm>
#include <string>

namespace plainroot::ide {
namespace {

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

}  // namespace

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

CredentialStatus save_credential(CredentialProvider provider, std::string_view profile,
                                 const Secret& value, std::stop_token stop) {
  if (!valid_credential_profile(profile) || !valid_api_key(secret_bytes(value)))
    return CredentialStatus::invalid;
  if (stop.stop_requested()) return CredentialStatus::canceled;
  ServiceRequest request(provider, profile, stop);
  if (!request.service) return request.failure();
  const bool saved = secret_service_store_sync(request.service.get(), &schema, request.attributes.get(),
      SECRET_COLLECTION_DEFAULT, "Plainroot IDE provider credential", value.get(),
      request.cancel.get(), &request.error);
  return saved ? CredentialStatus::ok : request.failure();
}

CredentialStatus remove_credential(CredentialProvider provider, std::string_view profile,
                                   std::stop_token stop) {
  if (!valid_credential_profile(profile)) return CredentialStatus::invalid;
  if (stop.stop_requested()) return CredentialStatus::canceled;
  ServiceRequest request(provider, profile, stop);
  if (!request.service) return request.failure();
  auto* results = secret_service_search_sync(request.service.get(), &schema, request.attributes.get(),
      static_cast<SecretSearchFlags>(SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK),
      request.cancel.get(), &request.error);
  if (request.error) return request.failure();
  const std::unique_ptr<GList, void (*)(GList*)> items(results, [](GList* list) {
    g_list_free_full(list, g_object_unref);
  });
  for (auto* entry = items.get(); entry; entry = entry->next) {
    auto* item = SECRET_ITEM(entry->data);
    if (secret_item_get_locked(item) ||
        !secret_item_delete_sync(item, request.cancel.get(), &request.error))
      return request.failure();
  }
  return items ? CredentialStatus::ok : CredentialStatus::missing;
}

}  // namespace plainroot::ide
