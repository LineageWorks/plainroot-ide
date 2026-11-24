#pragma once

#include "gdb_mi.hpp"
#include "interactive_process.hpp"

namespace plainroot::ide {

enum class DebugPhase { starting, running, stopped, exited, terminated, failed };
enum class DebugIssue {
  none, unavailable, invalid_selection, breakpoint_unavailable, protocol, rejected,
  missing_build, ambiguous_build,
};
enum class DebugAction { next, step, resume };

struct DebugLocation {
  std::filesystem::path file;
  size_t line = 0;
};

struct DebugLocal {
  std::string name;
  std::string type;
  std::string value;
};

struct DebugSnapshot {
  DebugPhase phase = DebugPhase::failed;
  DebugIssue issue = DebugIssue::none;
  DebugLocation location;
  std::string detail;
  std::vector<DebugLocal> locals;
};

class DebugSession {
 public:
  ~DebugSession();
  DebugSnapshot start(const std::filesystem::path& root, const std::filesystem::path& executable,
                      const DebugLocation& breakpoint, std::stop_token stop = {},
                      const std::string& debugger = "gdb");
  DebugSnapshot advance(DebugAction action, std::stop_token stop = {});
  std::optional<DebugSnapshot> poll(ChannelClock::time_point deadline, std::stop_token stop = {});
  void close() noexcept;

 private:
  ChannelStatus receive(MiRecord& record, ChannelClock::time_point deadline, std::stop_token stop);
  ChannelStatus command(std::string_view request, MiRecord& result, std::stop_token stop);
  DebugSnapshot failed(ChannelStatus status, const MiRecord& result,
                       DebugIssue rejected = DebugIssue::rejected);
  DebugSnapshot stopped(MiRecord record, std::stop_token stop);
  void queue_stop(MiRecord record);

  InteractiveProcess process_;
  std::filesystem::path root_;
  std::string buffer_, command_log_;
  std::optional<MiRecord> pending_stop_;
  unsigned token_ = 0;
  bool stopped_ = false;
  int inferior_ = -1;
};

}  // namespace plainroot::ide
