#include "process.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace plainroot::ide {
namespace {

constexpr std::size_t output_limit = 256 * 1024;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Pipe {
  int fd[2]{-1, -1};
  ~Pipe() {
    for (int descriptor : fd) if (descriptor >= 0) (void)close(descriptor);
  }
};

struct InputFile {
  int fd = -1;
  ~InputFile() { if (fd >= 0) close(fd); }

  int fill(std::string_view input) {
    fd = memfd_create("plainroot-ide-task-input", MFD_CLOEXEC);
    if (fd < 0) return errno;
    while (!input.empty()) {
      const auto written = write(fd, input.data(), input.size());
      if (written < 0 && errno == EINTR) continue;
      if (written <= 0) return written < 0 ? errno : EIO;
      input.remove_prefix(static_cast<size_t>(written));
    }
    return lseek(fd, 0, SEEK_SET) < 0 ? errno : 0;
  }
};

}  // namespace

ProcessResult run_process(const std::filesystem::path& directory,
                          const std::vector<std::string>& arguments,
                          std::stop_token stop, std::optional<std::string_view> input) {
  ProcessResult result;
  if (stop.stop_requested()) {
    result.canceled = true;
    return result;
  }
  if (arguments.empty()) {
    result.spawn_error = EINVAL;
    return result;
  }

  std::vector<char*> argv;
  for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
  argv.push_back(nullptr);

  InputFile stdin_file;
  if (input && (result.spawn_error = stdin_file.fill(*input))) return result;

  Pipe pipe;
  if (pipe2(pipe.fd, O_CLOEXEC) < 0 ||
      fcntl(pipe.fd[0], F_SETFL, O_NONBLOCK) < 0) {
    result.spawn_error = errno;
    return result;
  }

  posix_spawn_file_actions_t actions;
  result.spawn_error = posix_spawn_file_actions_init(&actions);
  if (result.spawn_error) return result;
  posix_spawnattr_t attributes;
  result.spawn_error = posix_spawnattr_init(&attributes);
  if (result.spawn_error) {
    posix_spawn_file_actions_destroy(&actions);
    return result;
  }
  pid_t child = -1;
  if (!(result.spawn_error = posix_spawn_file_actions_addchdir_np(&actions, directory.c_str())) &&
      !(result.spawn_error = input
          ? posix_spawn_file_actions_adddup2(&actions, stdin_file.fd, STDIN_FILENO)
          : posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0)) &&
      !(result.spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe.fd[1], STDOUT_FILENO)) &&
      !(result.spawn_error = posix_spawn_file_actions_adddup2(&actions, pipe.fd[1], STDERR_FILENO)) &&
      !(result.spawn_error = posix_spawnattr_setpgroup(&attributes, 0)) &&
      !(result.spawn_error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP))) {
    result.spawn_error = posix_spawnp(&child, argv[0], &actions, &attributes, argv.data(), environ);
  }
  posix_spawnattr_destroy(&attributes);
  posix_spawn_file_actions_destroy(&actions);
  if (result.spawn_error) return result;
  close(pipe.fd[1]);
  pipe.fd[1] = -1;

  std::array<char, 8192> buffer{};
  Clock::time_point cancel_deadline{}, drain_deadline{};
  bool exited = false;
  bool eof = false;
  int status = 0;
  while (!exited || !eof || (result.canceled && cancel_deadline != Clock::time_point{})) {
    const auto now = Clock::now();
    if (stop.stop_requested() && !result.canceled) {
      result.canceled = true;
      (void)kill(-child, SIGTERM);
      cancel_deadline = now + 350ms;
    }
    if (result.canceled && cancel_deadline != Clock::time_point{} && now >= cancel_deadline) {
      (void)kill(-child, SIGKILL);
      cancel_deadline = {};
    }
    if (!exited) {
      const auto waited = waitpid(child, &status, WNOHANG);
      if (waited == child || (waited < 0 && errno != EINTR)) {
        exited = true;
        drain_deadline = now + 200ms;
        if (waited < 0) result.spawn_error = errno;
      }
    }
    if (!eof) {
      for (int i = 0; i < 8; ++i) {
        const auto count = read(pipe.fd[0], buffer.data(), buffer.size());
        if (count <= 0) {
          if (count == 0 || (errno != EAGAIN && errno != EINTR)) eof = true;
          break;
        }
        const auto take = std::min(static_cast<std::size_t>(count), output_limit - result.output.size());
        result.output.append(buffer.data(), take);
        if (take < static_cast<std::size_t>(count)) result.truncated = true;
      }
      if (exited && now >= drain_deadline && !eof) {
        result.truncated = true;
        eof = true;
      }
    }
    if (!exited || !eof || (result.canceled && cancel_deadline != Clock::time_point{})) {
      pollfd descriptor{pipe.fd[0], POLLIN, 0};
      (void)poll(eof ? nullptr : &descriptor, eof ? 0U : 1U, 25);
    }
  }
  if (!result.spawn_error) {
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
  }
  return result;
}

}  // namespace plainroot::ide
