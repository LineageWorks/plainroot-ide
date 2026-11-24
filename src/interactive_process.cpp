#include "interactive_process.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace plainroot::ide {
namespace {

using namespace std::chrono_literals;

ChannelStatus wait_for(int fd, short events, ChannelClock::time_point deadline, std::stop_token stop) {
  while (!stop.stop_requested()) {
    const auto remaining = deadline - ChannelClock::now();
    if (remaining <= 0ms) return ChannelStatus::timed_out;
    const auto timeout = std::min(25ms, std::chrono::ceil<std::chrono::milliseconds>(remaining));
    pollfd descriptor{fd, events, 0};
    const auto result = poll(&descriptor, 1, static_cast<int>(timeout.count()));
    if (result > 0) {
      if (descriptor.revents & events) return ChannelStatus::ok;
      return ChannelStatus::closed;
    }
    if (result < 0 && errno != EINTR) return ChannelStatus::closed;
  }
  return ChannelStatus::canceled;
}

ssize_t write_message(int fd, std::string_view bytes) {
  // A broken connection must only fail this write, even if other threads
  // use the default SIGPIPE disposition.
  sigset_t broken_pipe, original, pending;
  sigemptyset(&broken_pipe);
  sigaddset(&broken_pipe, SIGPIPE);
  const int mask_error = pthread_sigmask(SIG_BLOCK, &broken_pipe, &original);
  if (mask_error) {
    errno = mask_error;
    return -1;
  }
  const bool already_pending = sigpending(&pending) != 0 || sigismember(&pending, SIGPIPE);
  const auto written = write(fd, bytes.data(), bytes.size());
  const int error = errno;
  if (written < 0 && error == EPIPE && !already_pending) {
    const timespec immediate{};
    while (sigtimedwait(&broken_pipe, nullptr, &immediate) < 0 && errno == EINTR) {}
  }
  pthread_sigmask(SIG_SETMASK, &original, nullptr);
  errno = error;
  return written;
}

bool reap(int child, std::chrono::milliseconds grace) {
  const auto deadline = ChannelClock::now() + grace;
  do {
    const auto waited = waitpid(child, nullptr, WNOHANG);
    if (waited == child || (waited < 0 && errno != EINTR)) return true;
    if (ChannelClock::now() >= deadline) break;
    std::this_thread::sleep_for(5ms);
  } while (true);
  return false;
}

}  // namespace

InteractiveProcess::~InteractiveProcess() { close(); }

ChannelStatus InteractiveProcess::start(const std::filesystem::path& directory,
                              const std::vector<std::string>& arguments) {
  close();
  if (arguments.empty()) return ChannelStatus::unavailable;
  std::vector<char*> argv;
  for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
  argv.push_back(nullptr);
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0)
    return ChannelStatus::unavailable;
  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attributes;
  const int actions_status = posix_spawn_file_actions_init(&actions);
  const int attributes_status = posix_spawnattr_init(&attributes);
  pid_t process = -1;
  const bool started = !actions_status && !attributes_status &&
      fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0 &&
      !posix_spawn_file_actions_addchdir_np(&actions, directory.c_str()) &&
      !posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO) &&
      !posix_spawn_file_actions_adddup2(&actions, pair[1], STDOUT_FILENO) &&
      !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) &&
      !posix_spawnattr_setpgroup(&attributes, 0) &&
      !posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) &&
      !posix_spawnp(&process, argv.front(), &actions, &attributes, argv.data(), environ);
  if (!actions_status) posix_spawn_file_actions_destroy(&actions);
  if (!attributes_status) posix_spawnattr_destroy(&attributes);
  ::close(pair[1]);
  if (!started) {
    ::close(pair[0]);
    return ChannelStatus::unavailable;
  }
  socket_ = pair[0];
  child_ = process;
  return ChannelStatus::ok;
}

ChannelStatus InteractiveProcess::write(std::string_view bytes, ChannelClock::time_point deadline,
                                        std::stop_token stop) {
  if (!running()) return ChannelStatus::closed;
  while (!bytes.empty()) {
    const auto ready = wait_for(socket_, POLLOUT, deadline, stop);
    if (ready != ChannelStatus::ok) return ready;
    const auto count = write_message(socket_, bytes);
    if (count > 0) bytes.remove_prefix(static_cast<size_t>(count));
    else if (!count || (errno != EAGAIN && errno != EINTR)) return ChannelStatus::closed;
  }
  return ChannelStatus::ok;
}

ChannelStatus InteractiveProcess::read(std::span<char> buffer, size_t& count, ChannelClock::time_point deadline,
                                       std::stop_token stop) {
  count = 0;
  if (!running()) return ChannelStatus::closed;
  while (true) {
    const auto ready = wait_for(socket_, POLLIN, deadline, stop);
    if (ready != ChannelStatus::ok) return ready;
    const auto received = ::read(socket_, buffer.data(), buffer.size());
    if (received > 0) {
      count = static_cast<size_t>(received);
      return ChannelStatus::ok;
    }
    if (!received || (errno != EAGAIN && errno != EINTR)) return ChannelStatus::closed;
  }
}

void InteractiveProcess::close(std::chrono::milliseconds grace) noexcept {
  if (socket_ >= 0) ::close(socket_);
  socket_ = -1;
  if (child_ < 0) return;
  if (grace > 0ms && reap(child_, grace)) {
    child_ = -1;
    return;
  }
  kill(-child_, SIGTERM);
  if (!reap(child_, 120ms)) {
    kill(-child_, SIGKILL);
    while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {}
  }
  child_ = -1;
}

}  // namespace plainroot::ide
