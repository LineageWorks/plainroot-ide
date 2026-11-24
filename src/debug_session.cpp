#include "debug_session.hpp"

#include <array>
#include <charconv>
#include <cerrno>
#include <csignal>
#include <fstream>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
constexpr size_t line_limit = 256 * 1024;
constexpr size_t detail_limit = 1024;

template<class Integer>
bool read_number(std::string_view text, Integer& number) {
  if (text.empty()) return false;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

fs::path project_file(const fs::path& root, const fs::path& candidate) {
  std::error_code error;
  const auto path = fs::canonical(candidate, error);
  if (error || !fs::is_regular_file(path, error)) return {};
  const auto relative = path.lexically_relative(root);
  if (relative.empty() || *relative.begin() == "..") return {};
  return path;
}

bool is_child_of(int pid, int parent) {
  std::ifstream status("/proc/" + std::to_string(pid) + "/status");
  std::string line;
  while (std::getline(status, line)) {
    if (!line.starts_with("PPid:")) continue;
    const auto offset = line.find_first_not_of(" \t", 5);
    int actual = -1;
    return offset < line.size() && read_number(std::string_view(line).substr(offset), actual) && actual == parent;
  }
  return false;
}

DebugSnapshot snapshot(DebugPhase phase, DebugIssue issue = DebugIssue::none, std::string detail = {}) {
  DebugSnapshot result;
  result.phase = phase;
  result.issue = issue;
  result.detail = std::move(detail);
  return result;
}

}  // namespace

DebugSession::~DebugSession() { close(); }

DebugSnapshot DebugSession::start(const fs::path& root, const fs::path& executable,
                                  const DebugLocation& breakpoint, std::stop_token stop,
                                  const std::string& debugger) {
  close();
  if (stop.stop_requested()) return snapshot(DebugPhase::terminated);
  std::error_code error;
  root_ = fs::canonical(root, error);
  if (error) return snapshot(DebugPhase::failed, DebugIssue::invalid_selection);
  const auto target = project_file(root_, executable);
  const auto source = project_file(root_, breakpoint.file);
  if (target.empty() || source.empty() || !breakpoint.line || access(target.c_str(), X_OK) != 0)
    return snapshot(DebugPhase::failed, DebugIssue::invalid_selection);
  const auto started = process_.start(root_, {debugger, "--nx", "--quiet", "--interpreter=mi3",
      "-iex", "set auto-load off", "-iex", "set debuginfod enabled off"});
  if (started != ChannelStatus::ok) return snapshot(DebugPhase::failed, DebugIssue::unavailable);

  MiRecord response;
  for (const auto request : {"-gdb-set confirm off", "-gdb-set mi-async on", "-gdb-set startup-with-shell off",
                             "-gdb-set disable-randomization off", "-gdb-set print elements 32",
                             "-inferior-tty-set /dev/null"}) {
    const auto status = command(request, response, stop);
    if (status != ChannelStatus::ok) return failed(status, response);
  }
  auto status = command("-file-exec-and-symbols " + quote_mi(target.string()), response, stop);
  if (status != ChannelStatus::ok) return failed(status, response);
  status = command("-break-insert --source " + quote_mi(source.string()) + " --line " +
      std::to_string(breakpoint.line), response, stop);
  if (status != ChannelStatus::ok) return failed(status, response, DebugIssue::breakpoint_unavailable);
  status = command("-exec-run", response, stop);
  return status == ChannelStatus::ok ? snapshot(DebugPhase::running) : failed(status, response);
}

DebugSnapshot DebugSession::advance(DebugAction action, std::stop_token stop) {
  if (!stopped_) return snapshot(DebugPhase::failed, DebugIssue::invalid_selection);
  stopped_ = false;
  const auto request = action == DebugAction::next ? "-exec-next"
      : action == DebugAction::step ? "-exec-step" : "-exec-continue";
  MiRecord response;
  const auto status = command(request, response, stop);
  return status == ChannelStatus::ok ? snapshot(DebugPhase::running) : failed(status, response);
}

std::optional<DebugSnapshot> DebugSession::poll(ChannelClock::time_point deadline, std::stop_token stop) {
  while (!stop.stop_requested()) {
    if (auto event = std::exchange(pending_stop_, {}))
      return stopped(std::move(*event), stop);
    MiRecord record;
    const auto status = receive(record, deadline, stop);
    if (status == ChannelStatus::timed_out) return {};
    if (status != ChannelStatus::ok) return failed(status, record);
    queue_stop(std::move(record));
  }
  return failed(ChannelStatus::canceled, {});
}

void DebugSession::close() noexcept {
  if (process_.running()) {
    const auto deadline = ChannelClock::now() + 350ms;
    if (process_.write("-gdb-exit\n", deadline, {}) == ChannelStatus::ok) {
      std::array<char, 4096> drain;
      size_t count = 0;
      while (process_.read(drain, count, deadline, {}) == ChannelStatus::ok) {}
    }
    process_.close(100ms);
  }
  // A debugger that dies before handling -gdb-exit can leave the inferior
  // alive in a separate process group. The pidfd still identifies that child.
  if (inferior_ >= 0) {
    (void)syscall(SYS_pidfd_send_signal, inferior_, SIGKILL, nullptr, 0);
    ::close(inferior_);
    inferior_ = -1;
  }
  buffer_.clear();
  command_log_.clear();
  pending_stop_.reset();
  stopped_ = false;
  token_ = 0;
}

ChannelStatus DebugSession::receive(MiRecord& record, ChannelClock::time_point deadline, std::stop_token stop) {
  while (!stop.stop_requested() && ChannelClock::now() < deadline) {
    const auto end = buffer_.find('\n');
    if (end != buffer_.npos) {
      if (end > line_limit) return ChannelStatus::protocol_error;
      auto line = std::string_view(buffer_).substr(0, end);
      if (line.ends_with('\r')) line.remove_suffix(1);
      const auto head = line.find_first_not_of("0123456789");
      if (head < line.size() && (line[head] == '^' || line[head] == '*' || line[head] == '=' || line[head] == '&')) {
        auto parsed = parse_mi_record(line);
        if (!parsed) return ChannelStatus::protocol_error;
        record = std::move(*parsed);
        buffer_.erase(0, end + 1);
        return ChannelStatus::ok;
      }
      buffer_.erase(0, end + 1);
      continue;
    }
    if (buffer_.size() > line_limit) return ChannelStatus::protocol_error;
    std::array<char, 8192> chunk;
    size_t count = 0;
    const auto status = process_.read(chunk, count, deadline, stop);
    if (status != ChannelStatus::ok) return status;
    buffer_.append(chunk.data(), count);
  }
  return stop.stop_requested() ? ChannelStatus::canceled : ChannelStatus::timed_out;
}

ChannelStatus DebugSession::command(std::string_view request, MiRecord& response, std::stop_token stop) {
  response = {};
  command_log_.clear();
  const auto token = ++token_;
  const auto deadline = ChannelClock::now() + 4s;
  const auto sent = process_.write(std::to_string(token) + std::string(request) + "\n", deadline, stop);
  if (sent != ChannelStatus::ok) return sent;
  for (;;) {
    MiRecord record;
    const auto status = receive(record, deadline, stop);
    if (status != ChannelStatus::ok) return status;
    if (record.marker == '^' && record.token == token) {
      response = std::move(record);
      if (response.kind == "done" || response.kind == "running") return ChannelStatus::ok;
      return response.kind == "error" ? ChannelStatus::rejected : ChannelStatus::protocol_error;
    }
    if (record.marker == '&' && command_log_.size() < detail_limit)
      command_log_ += record.values.text.substr(0, detail_limit - command_log_.size());
    queue_stop(std::move(record));
  }
}

void DebugSession::queue_stop(MiRecord record) {
  if (record.marker == '*' && record.kind == "stopped") pending_stop_ = std::move(record);
  else if (record.marker == '=' && record.kind == "thread-group-started" && inferior_ < 0) {
    int pid = 0;
    if (read_number(record.values.field("pid"), pid) && pid > 1) {
      const int handle = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
      if (handle >= 0) {
        if (is_child_of(pid, process_.child_id())) inferior_ = handle;
        else ::close(handle);
      }
    }
  } else if (record.marker == '=' && record.kind == "thread-group-exited" && inferior_ >= 0) {
    ::close(inferior_);
    inferior_ = -1;
  }
}

DebugSnapshot DebugSession::failed(ChannelStatus status, const MiRecord& result, DebugIssue rejected) {
  auto detail = std::string(result.values.field("msg").substr(0, detail_limit));
  if (!command_log_.empty()) {
    if (!detail.empty()) detail.push_back('\n');
    detail += command_log_;
  }
  close();
  if (status == ChannelStatus::canceled) return snapshot(DebugPhase::terminated);
  return snapshot(DebugPhase::failed, status == ChannelStatus::rejected ? rejected : DebugIssue::protocol,
                  std::move(detail));
}

DebugSnapshot DebugSession::stopped(MiRecord record, std::stop_token stop) {
  const auto reason = record.values.field("reason");
  if (reason.starts_with("exited")) {
    auto result = snapshot(DebugPhase::exited, DebugIssue::none,
                           std::string(record.values.field("exit-code").substr(0, detail_limit)));
    close();
    return result;
  }
  stopped_ = true;
  auto result = snapshot(DebugPhase::stopped);
  if (const auto* frame = record.values.find("frame")) {
    const auto fullname = frame->field("fullname");
    if (!fullname.empty() && !fullname.contains('\0'))
      result.location.file = project_file(root_, fs::path(fullname));
    if (!result.location.file.empty())
      (void)read_number(frame->field("line"), result.location.line);
  }
  const auto signal = record.values.field("signal-name");
  if (!signal.empty()) result.detail = signal.substr(0, detail_limit);

  MiRecord response;
  const auto status = command("-stack-list-variables --simple-values", response, stop);
  if (status != ChannelStatus::ok && status != ChannelStatus::rejected) return failed(status, response);
  if (const auto* variables = response.values.find("variables"))
    for (const auto& variable : variables->children) {
      if (result.locals.size() == 64) break;
      result.locals.push_back({std::string(variable.field("name").substr(0, 128)),
          std::string(variable.field("type").substr(0, 128)),
          std::string(variable.field("value").substr(0, detail_limit))});
    }
  return result;
}

}  // namespace plainroot::ide
