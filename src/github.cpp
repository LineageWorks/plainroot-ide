#include "github.hpp"

#include <plainroot/auth/provider.h>
#include <plainroot/net/net.h>

#include <jansson.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;

GitResult credential_status(CredentialStatus status) {
  switch (status) {
    case CredentialStatus::ok: return GitResult::ok;
    case CredentialStatus::missing: return GitResult::no_key;
    case CredentialStatus::unavailable: return GitResult::store_unavailable;
    case CredentialStatus::canceled: return GitResult::canceled;
    case CredentialStatus::invalid: return GitResult::invalid;
  }
  return GitResult::failed;
}

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
struct SecureString {
  std::string value;
  ~SecureString() { if (!value.empty()) explicit_bzero(value.data(), value.size()); }
};
#endif

struct AccountResponse {
  GitHubAccount account{GitResult::failed, {}};
  bool finished = false;
};

plainroot_net_stream_action_v1 read_account(const plainroot_net_event_v1* event, void* data) {
  if (event->kind != PLAINROOT_NET_EVENT_COMPLETE) return PLAINROOT_NET_STREAM_CONTINUE;
  auto& response = *static_cast<AccountResponse*>(data);
  response.finished = true;
  if (event->outcome != PLAINROOT_NET_OUTCOME_OK) return PLAINROOT_NET_STREAM_CONTINUE;
  if (event->http_status == 401 || event->http_status == 403) {
    response.account.status = GitResult::remote_rejected;
    return PLAINROOT_NET_STREAM_CONTINUE;
  }
  if (event->http_status != 200 || !event->data) return PLAINROOT_NET_STREAM_CONTINUE;
  using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
  Json account(json_loadb(reinterpret_cast<const char*>(event->data), event->data_size,
                          JSON_REJECT_DUPLICATES, nullptr), json_decref);
  const auto* login = json_object_get(account.get(), "login");
  if (json_is_string(login) && json_string_length(login) <= 80 && json_string_length(login) > 0) {
    try {
      response.account.login.assign(json_string_value(login), json_string_length(login));
      response.account.status = GitResult::ok;
    } catch (...) {}
  }
  return PLAINROOT_NET_STREAM_CONTINUE;
}

struct ScratchRepository {
  fs::path directory;
  ScratchRepository() {
    auto pattern = (fs::temp_directory_path() / "plainroot-ide-push.XXXXXX").string();
    if (mkdtemp(pattern.data())) directory = std::move(pattern);
  }
  ~ScratchRepository() {
    if (directory.empty()) return;
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
};

struct CredentialConfig {
  int fd = -1;
  ~CredentialConfig() { if (fd >= 0) close(fd); }

  fs::path path() const {
    return fs::path("/proc") / std::to_string(getpid()) / "fd" / std::to_string(fd);
  }
};

ProcessResult isolated_git(const fs::path& path, std::initializer_list<std::string> command,
                           std::stop_token stop) {
  const std::unique_ptr<char, decltype(&g_free)> git(g_find_program_in_path("git"), g_free);
  if (!git) {
    ProcessResult result;
    result.spawn_error = ENOENT;
    return result;
  }
  std::vector<std::string> args{"env", "-i", "PATH=/usr/bin:/bin", "LC_ALL=C",
      "GIT_CONFIG_NOSYSTEM=1", "GIT_CONFIG_GLOBAL=/dev/null", "GIT_TERMINAL_PROMPT=0",
      "GIT_NO_REPLACE_OBJECTS=1", "GIT_NO_LAZY_FETCH=1", git.get()};
  args.insert(args.end(), command.begin(), command.end());
  return run_process(path, args, stop);
}

}  // namespace

GitHubAccount inspect_github_account(std::string_view profile, std::stop_token stop) {
  const ProfileOperation auth(CredentialProvider::github, profile, stop);
  if (auth.status() != PLAINROOT_AUTH_OK)
    return {credential_status(credential_status_from_auth(auth.status())), {}};
  const plainroot_auth_provider_request_options_v1 options{
      sizeof(options), PLAINROOT_AUTH_GITHUB_ACCOUNT, nullptr, 0};
  AccountResponse response;
  const auto receive = [](const plainroot_auth_provider_event_v1* event, void* data) -> int {
    if (event->kind != PLAINROOT_AUTH_PROVIDER_COMPLETE) return 1;
    plainroot_net_event_v1 native{};
    native.kind = PLAINROOT_NET_EVENT_COMPLETE;
    native.http_status = event->http_status;
    native.data = static_cast<const uint8_t*>(event->data);
    native.data_size = event->data_size;
    return read_account(&native, data) == PLAINROOT_NET_STREAM_CONTINUE;
  };
  const auto result = plainroot_auth_provider_request_v1(
      auth.profile(), &options, receive, &response, auth.operation());
  if (result == PLAINROOT_AUTH_NETWORK_ERROR || result == PLAINROOT_AUTH_RESPONSE_TOO_LARGE)
    return {GitResult::failed, {}};
  if (result != PLAINROOT_AUTH_OK) return {credential_status(credential_status_from_auth(result)), {}};
  return std::move(response.account);
}

#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
GitHubAccount inspect_github_account(std::string_view profile, std::stop_token stop,
    const std::function<Credential(std::string_view, std::stop_token)>& lookup,
    std::string_view endpoint) {
  const bool production = endpoint == github_account_url;
  if (!valid_credential_profile(profile) || (!production && !endpoint.starts_with("http://127.0.0.1:")))
    return {GitResult::invalid, {}};
  if (stop.stop_requested()) return {GitResult::canceled, {}};
  auto credential = lookup(profile, stop);
  if (credential.status != CredentialStatus::ok) return {credential_status(credential.status), {}};
  if (!valid_api_key(secret_bytes(credential.value))) return {GitResult::invalid, {}};
  if (stop.stop_requested()) return {GitResult::canceled, {}};
  plainroot_net_client* raw = nullptr;
  if (plainroot_net_client_create_v1(nullptr, &raw) != PLAINROOT_NET_OK) return {GitResult::failed, {}};
  const std::unique_ptr<plainroot_net_client, decltype(&plainroot_net_client_release_v1)>
      client(raw, plainroot_net_client_release_v1);
  uint64_t request = 0;
  {
    const auto token = secret_bytes(credential.value);
    SecureString header{"Bearer "};
    header.value.reserve(header.value.size() + token.size());
    header.value += token;
    credential.value.reset();
    const plainroot_net_header_v1 headers[] = {
      {sizeof(plainroot_net_header_v1), "Authorization", header.value.c_str()},
      {sizeof(plainroot_net_header_v1), "User-Agent", "Plainroot-IDE"},
      {sizeof(plainroot_net_header_v1), "Accept", "application/vnd.github+json"},
      {sizeof(plainroot_net_header_v1), "X-GitHub-Api-Version", "2026-03-10"},
    };
    const std::string url(endpoint);
    plainroot_net_request_options_v1 options{};
    options.struct_size = sizeof(options);
    options.method = "GET";
    options.url = url.c_str();
    options.headers = headers;
    options.header_count = std::size(headers);
    options.redirect_policy = PLAINROOT_NET_REDIRECT_NONE;
    options.proxy_policy = production ? PLAINROOT_NET_PROXY_SYSTEM : PLAINROOT_NET_PROXY_DISABLED;
    options.maximum_response_bytes = 64 * 1024;
    options.total_timeout_ms = 15000;
    if (plainroot_net_client_submit_v1(client.get(), &options, &request) != PLAINROOT_NET_OK)
      return {GitResult::failed, {}};
  }
  AccountResponse response;
  pollfd readiness{plainroot_net_client_notification_fd_v1(client.get()), POLLIN, 0};
  while (!response.finished) {
    if (stop.stop_requested()) {
      (void)plainroot_net_client_cancel_v1(client.get(), request);
      return {GitResult::canceled, {}};
    }
    const auto ready = poll(&readiness, 1, 50);
    if (ready < 0 && errno != EINTR) return {GitResult::failed, {}};
    if (ready > 0) {
      if (readiness.revents & (POLLERR | POLLHUP | POLLNVAL)) return {GitResult::failed, {}};
      size_t dispatched = 0;
      if (plainroot_net_client_dispatch_v1(client.get(), 8, read_account, &response, &dispatched) !=
          PLAINROOT_NET_OK) return {GitResult::failed, {}};
    }
  }
  return std::move(response.account);
}

#endif

GitResult publish_github(const GitReview& review, std::stop_token stop) {
  const auto& request = review.request;
  if (request.operation != GitOperation::push || !valid_github_repository(request.repository) ||
      !valid_credential_profile(request.profile)) return GitResult::invalid;
  const ProfileOperation auth(CredentialProvider::github, request.profile, stop);
  if (auth.status() != PLAINROOT_AUTH_OK)
    return credential_status(credential_status_from_auth(auth.status()));
  CredentialConfig config;
  const auto access = plainroot_auth_github_git_config_v1(auth.profile(), auth.operation(), &config.fd);
  if (access == PLAINROOT_AUTH_SYSTEM_ERROR) return GitResult::failed;
  if (access != PLAINROOT_AUTH_OK) return credential_status(credential_status_from_auth(access));
  ScratchRepository scratch;
  if (scratch.directory.empty()) return GitResult::failed;
  const auto initialized = isolated_git(scratch.directory, {"init", "--quiet", "--bare", "--template=",
      review.sha256 ? "--object-format=sha256" : "--object-format=sha1"}, stop);
  if (initialized.canceled) return GitResult::canceled;
  if (!initialized.ok()) return GitResult::failed;
  std::error_code error;
  const auto objects = fs::canonical(review.objects, error);
  if (error || objects.native().find_first_of("\r\n") != std::string::npos ||
      !fs::is_directory(objects, error)) return GitResult::failed;
  {
    std::ofstream alternates(scratch.directory / "objects/info/alternates");
    alternates << objects.string() << '\n';
    alternates.close();
    if (!alternates.good()) return GitResult::failed;
  }
  const auto secret_config = config.path();
  const auto checked = isolated_git(scratch.directory, {"-c", "include.path=" + secret_config.string(),
      "config", "--name-only", "--get-regexp", "^http\\.https://github\\.com/\\.extraheader$"}, stop);
  if (checked.canceled) return GitResult::canceled;
  if (!checked.ok()) return GitResult::failed;
  const auto result = isolated_git(scratch.directory, {"-c", "include.path=" + secret_config.string(),
      "-c", "protocol.allow=never", "-c", "protocol.https.allow=always",
      "-c", "http.followRedirects=false", "-c", "http.sslVerify=true",
      "-c", "credential.helper=", "push", "--porcelain", "--recurse-submodules=no", "--",
      "https://github.com/" + request.repository + ".git", review.head + ":" + review.branch}, stop);
  if (result.canceled) return GitResult::canceled;
  return result.ok() ? GitResult::ok : GitResult::remote_rejected;
}

}  // namespace plainroot::ide
