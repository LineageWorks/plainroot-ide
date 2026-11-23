#include "lsp_transport.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <string_view>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace plainroot::ide {
namespace {

using namespace std::chrono_literals;
constexpr size_t max_header = 8192;
constexpr size_t max_body = 2 * 1024 * 1024;

bool parse_length(std::string_view headers, size_t& size) {
  bool found = false;
  while (!headers.empty()) {
    const auto delimiter = headers.find("\r\n");
    const auto row = headers.substr(0, delimiter);
    const auto colon = row.find(':');
    if (colon == row.npos || colon == 0) return false;
    constexpr std::string_view length_name = "Content-Length";
    if (colon == length_name.size() &&
        strncasecmp(row.data(), length_name.data(), length_name.size()) == 0) {
      auto digits = row.substr(colon + 1);
      const auto first = digits.find_first_not_of(" \t");
      if (found || first == digits.npos) return false;
      digits.remove_prefix(first);
      digits = digits.substr(0, digits.find_last_not_of(" \t") + 1);
      const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), size);
      if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() ||
          !size || size > max_body)
        return false;
      found = true;
    }
    if (delimiter == headers.npos) break;
    headers.remove_prefix(delimiter + 2);
  }
  return found;
}

LspStatus wait_for(int fd, short events, LspClock::time_point deadline, std::stop_token stop) {
  while (!stop.stop_requested()) {
    const auto remaining = deadline - LspClock::now();
    if (remaining <= 0ms) return LspStatus::timed_out;
    const auto timeout = std::min(25ms, std::chrono::ceil<std::chrono::milliseconds>(remaining));
    pollfd descriptor{fd, events, 0};
    const auto result = poll(&descriptor, 1, static_cast<int>(timeout.count()));
    if (result > 0) {
      if (descriptor.revents & events) return LspStatus::ok;
      return LspStatus::closed;
    }
    if (result < 0 && errno != EINTR) return LspStatus::closed;
  }
  return LspStatus::canceled;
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

}  // namespace

LspTransport::~LspTransport() { close(); }

LspStatus LspTransport::start(const std::filesystem::path& directory,
                              const std::vector<std::string>& arguments) {
  close();
  if (arguments.empty()) return LspStatus::unavailable;
  std::vector<char*> argv;
  for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
  argv.push_back(nullptr);
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0)
    return LspStatus::unavailable;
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
    return LspStatus::unavailable;
  }
  socket_ = pair[0];
  child_ = process;
  return LspStatus::ok;
}

LspStatus LspTransport::send(const json_t* message, LspClock::time_point deadline,
                              std::stop_token stop) {
  if (!running()) return LspStatus::closed;
  if (!message) return LspStatus::rejected;
  std::unique_ptr<char, decltype(&std::free)> payload(json_dumps(message, JSON_COMPACT), std::free);
  if (!payload) return LspStatus::rejected;
  const std::string_view body(payload.get());
  if (body.size() > max_body) return LspStatus::rejected;
  const auto headers = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  for (auto part : {std::string_view(headers), body}) {
    while (!part.empty()) {
      const auto ready = wait_for(socket_, POLLOUT, deadline, stop);
      if (ready != LspStatus::ok) return ready;
      const auto sent = write_message(socket_, part);
      if (sent > 0) part.remove_prefix(static_cast<size_t>(sent));
      else if (!sent || (errno != EAGAIN && errno != EINTR)) return LspStatus::closed;
    }
  }
  return LspStatus::ok;
}

LspStatus LspTransport::receive(LspJson& message, LspClock::time_point deadline,
                                 std::stop_token stop) {
  if (!running()) return LspStatus::closed;
  while (!stop.stop_requested()) {
    const auto delimiter = input_.find("\r\n\r\n");
    if (delimiter == input_.npos) {
      if (input_.size() > max_header) return LspStatus::protocol_error;
    } else {
      size_t size = 0;
      if (delimiter > max_header || !parse_length(std::string_view(input_).substr(0, delimiter), size))
        return LspStatus::protocol_error;
      const auto start = delimiter + 4;
      if (input_.size() - start >= size) {
        message.reset(json_loadb(input_.data() + start, size, JSON_REJECT_DUPLICATES, nullptr));
        input_.erase(0, start + size);
        return json_is_object(message.get()) ? LspStatus::ok : LspStatus::protocol_error;
      }
    }
    const auto ready = wait_for(socket_, POLLIN, deadline, stop);
    if (ready != LspStatus::ok) return ready;
    std::array<char, 8192> chunk;
    const auto count = read(socket_, chunk.data(), chunk.size());
    if (count > 0) input_.append(chunk.data(), static_cast<size_t>(count));
    else if (!count || (errno != EAGAIN && errno != EINTR)) return LspStatus::closed;
  }
  return LspStatus::canceled;
}

void LspTransport::close() noexcept {
  if (socket_ >= 0) ::close(socket_);
  socket_ = -1;
  input_.clear();
  if (child_ < 0) return;
  kill(-child_, SIGTERM);
  const auto deadline = LspClock::now() + 120ms;
  while (LspClock::now() < deadline) {
    const auto waited = waitpid(child_, nullptr, WNOHANG);
    if (waited == child_ || (waited < 0 && errno != EINTR)) {
      child_ = -1;
      return;
    }
    std::this_thread::sleep_for(5ms);
  }
  kill(-child_, SIGKILL);
  while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {}
  child_ = -1;
}

}  // namespace plainroot::ide
