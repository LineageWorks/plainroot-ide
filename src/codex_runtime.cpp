#include "codex_runtime.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;
constexpr auto sandbox_program = "/usr/bin/bwrap";
constexpr auto sandbox_home = "/profile";
constexpr auto sandbox_work = "/empty";

bool executable_file(const fs::path& path) {
  struct stat info{};
  return path.is_absolute() && stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
      access(path.c_str(), X_OK) == 0 && !(info.st_mode & (S_ISUID | S_ISGID));
}

int profile_directory(const fs::path& state_root) {
  std::error_code error;
  fs::create_directories(state_root, error);
  if (error) return -1;
  int fd = open(state_root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  struct stat info{};
  for (const auto* component : {"plainroot", "ide", "codex"}) {
    if (fd < 0) return -1;
    int child = -1;
    if (fstat(fd, &info) == 0 && info.st_uid == geteuid() && !(info.st_mode & 0022) &&
        (mkdirat(fd, component, 0700) == 0 || errno == EEXIST))
      child = openat(fd, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(fd);
    fd = child;
  }
  if (fd < 0) return -1;
  if (fstat(fd, &info) == 0 && info.st_uid == geteuid() && (info.st_mode & 0777) == 0700 &&
      flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
  close(fd);
  return -1;
}

std::vector<std::string> command(const fs::path& executable, const fs::path& profile, CodexNetwork network) {
  std::vector<std::string> arguments{sandbox_program, "--unshare-all", "--die-with-parent",
      "--new-session", "--clearenv", "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp",
      "--dir", sandbox_work, "--bind", profile, sandbox_home, "--ro-bind", executable, "/bin/codex",
      "--ro-bind-try", "/etc/codex", "/etc/codex",
      "--setenv", "HOME", sandbox_work, "--setenv", "CODEX_HOME", sandbox_home,
      "--setenv", "PATH", "/bin", "--chdir", sandbox_work};
  if (network == CodexNetwork::provider) {
    arguments.push_back("--share-net");
    for (const auto* path : {"/etc/resolv.conf", "/etc/hosts", "/etc/ssl/certs/ca-certificates.crt",
                            "/etc/pki/tls/certs/ca-bundle.crt"}) {
      arguments.insert(arguments.end(), {"--ro-bind-try", path, path});
    }
  }
  arguments.insert(arguments.end(), {"--", "/bin/codex", "app-server", "--listen", "stdio://",
      "--strict-config", "-c", "model_provider=\"openai\"", "-c", "approval_policy=\"never\"",
      "-c", "sandbox_mode=\"read-only\"", "-c", "cli_auth_credentials_store=\"file\"",
      "-c", "history.persistence=\"none\"", "-c", "log_dir=\"/tmp/codex-logs\"",
      "-c", "sqlite_home=\"/tmp/codex-sqlite\"", "-c", "analytics.enabled=false",
      "-c", "feedback.enabled=false", "-c", "check_for_update_on_startup=false",
      "-c", "web_search=\"disabled\"", "-c", "features.apps=false", "-c", "features.plugins=false",
      "-c", "features.remote_plugin=false",
      "-c", "features.hooks=false", "-c", "features.shell_tool=false", "-c", "features.shell_snapshot=false",
      "-c", "features.view_image=false", "-c", "features.multi_agent=false", "-c", "features.goals=false",
      "-c", "features.memories=false", "-c", "mcp_servers={}"});
  return arguments;
}

}  // namespace

CodexRuntime::~CodexRuntime() { release(); }

void CodexRuntime::release() {
  session_.reset();
  if (profile_ >= 0) close(profile_);
  profile_ = -1;
}

ChannelStatus CodexRuntime::start(const fs::path& executable, const fs::path& state_root,
                                   CodexNetwork network, std::stop_token stop) {
  release();
  if (stop.stop_requested()) return ChannelStatus::canceled;
  if (!state_root.is_absolute() || !executable_file(executable) || !executable_file(sandbox_program))
    return ChannelStatus::unavailable;
  const auto profile = state_root / "plainroot/ide/codex";
  profile_ = profile_directory(state_root);
  if (profile_ < 0) return ChannelStatus::unavailable;
  session_ = std::make_unique<CodexSession>();
  auto status = session_->connect(profile, command(executable, profile, network), sandbox_work,
                                  sandbox_home, stop);
  if (status == ChannelStatus::ok) status = session_->verify_tool_policy(stop);
  if (status != ChannelStatus::ok) release();
  return status;
}

}  // namespace plainroot::ide
