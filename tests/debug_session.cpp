#include "debug_session.hpp"
#include "project.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace plainroot::ide;
using namespace std::chrono_literals;

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Fixture {
  Fixture() {
    char name[] = "/tmp/plainroot-debug.XXXXXX";
    const char* created = mkdtemp(name);
    if (!created) throw std::runtime_error("create debugger fixture directory");
    path = created;
  }
  ~Fixture() {
    std::error_code error;
    fs::remove_all(path, error);
  }
  fs::path path;
};

void write(const fs::path& path, std::string_view content) {
  std::ofstream file(path);
  file << content;
  file.close();
  check(static_cast<bool>(file), "write debugger fixture");
}

DebugSnapshot wait_for_stop(DebugSession& session) {
  const auto result = session.poll(ChannelClock::now() + 10s);
  check(result.has_value(), "receive a debugger stop or exit");
  if (result->phase == DebugPhase::failed) std::cerr << result->detail << '\n';
  return *result;
}

bool has_local(const DebugSnapshot& stop, std::string_view value) {
  return std::ranges::any_of(stop.locals, [value](const auto& local) {
    return local.name == "value" && local.value == value && local.type == "int";
  });
}

int ptrace_preflight() {
  const auto child = fork();
  check(child >= 0, "start ptrace preflight child");
  if (child == 0) {
    if (ptrace(PTRACE_TRACEME, 0, nullptr, nullptr) == 0) _exit(0);
    _exit(errno == EPERM || errno == EACCES ? 77 : 1);
  }
  int status = 0;
  pid_t waited;
  do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
  check(waited == child && WIFEXITED(status), "reap ptrace preflight child");
  return WEXITSTATUS(status);
}

void test_mi() {
  const auto parsed = parse_mi_record(R"(42^done,variables=[{name="value",value="caf\303\251"},item={children=["", ""]}])");
  check(!parsed, "reject unexpected wire whitespace");
  const auto reply = parse_mi_record(R"(42^done,variables=[{name="value",value="caf\303\251"},item={children=["",""]}])");
  check(reply && reply->token == 42 && reply->kind == "done", "parse token and result");
  const auto* variables = reply->values.find("variables");
  check(variables && variables->children.size() == 2 && variables->children[0].field("value") == "café",
        "decode GDB escapes and nested lists");
  check(quote_mi("quoted \"path\"\nback\\slash") == R"("quoted \"path\"\012back\\slash")",
        "encode controls and quoted path components");
  check(!parse_mi_record("1^done,bad={") && !parse_mi_record("1^done,bad=[a,]"),
        "reject malformed MI results");
  std::string too_deep = "1^done,value=" + std::string(32, '[') + "\"\"" + std::string(32, ']');
  check(!parse_mi_record(too_deep), "reject deeply nested MI results");
}

int test_gdb(const char* debugger, const char* strip) {
  Fixture fixture;
  const auto root = fixture.path / "project with spaces";
  fs::create_directory(root);
  const auto source = root / "main.c";
  write(root / "meson.build",
        "project('debug-fixture', 'c')\nexecutable('debug-fixture', 'main.c', install: true)\n");
  write(source, "#include <stdio.h>\n"
                "#include <unistd.h>\n"
                "int main(void) {\n"
                "    int value = 41;\n"
                "    FILE *id = fopen(\"inferior.pid\", \"w\");\n"
                "    if (!id) return 2;\n"
                "    fprintf(id, \"%ld\\n\", (long)getpid());\n"
                "    fclose(id);\n"
                "    puts(\"97^done,invalid-inferior-output\");\n"
                "    value += 1;\n"
                "    if (access(\"hold\", F_OK) == 0) for (;;) pause();\n"
                "    return value == 42 ? 0 : 1;\n"
                "}\n");
  const BuildProfile profile{root};
  check(resolve_runnable_target(profile).error == ENOENT, "report a missing build");
  const auto configured = build_project(profile, BuildAction::configure);
  if (!configured.ok()) std::cerr << configured.output << '\n';
  check(configured.ok(), "configure the debug fixture");
  check(build_project(profile, BuildAction::build).ok(), "compile the debug fixture");
  const auto target = resolve_runnable_target(profile);
  check(!target.error && target.executable == root / "build/debug-fixture", "select the built executable");

  DebugSession session;
  const DebugLocation breakpoint{source, 10};
  const auto absent = session.start(root, target.executable, breakpoint, {}, "/no-such-plainroot-gdb");
  check(absent.issue == DebugIssue::unavailable, "report the missing debugger");
  const auto outside = fixture.path / "outside.c";
  write(outside, "int outside;\n");
  check(session.start(root, target.executable, {outside, 1}, {}, debugger).issue == DebugIssue::invalid_selection,
        "reject a breakpoint outside the selected workspace");

  const auto stripped = root / "stripped";
  check(run_process(root, {strip, "--strip-all", "-o", stripped.string(), target.executable.string()}).ok(),
        "strip the second fixture");
  const auto symbols = session.start(root, stripped, breakpoint, {}, debugger);
  if (symbols.issue != DebugIssue::breakpoint_unavailable) std::cerr << static_cast<int>(symbols.issue) << " " << symbols.detail << '\n';
  check(symbols.issue == DebugIssue::breakpoint_unavailable, "report an unresolved source breakpoint on a stripped binary");

  const auto ptrace_status = ptrace_preflight();
  if (ptrace_status == 77) {
    std::cout << "This environment blocks debugger ptrace.\n";
    return 77;
  }
  check(ptrace_status == 0, "qualify ptrace preflight");
  const auto started = session.start(root, target.executable, breakpoint, {}, debugger);
  if (started.phase != DebugPhase::running) std::cerr << started.detail << '\n';
  check(started.phase == DebugPhase::running, "launch the selected debug build");
  const auto first = wait_for_stop(session);
  check(first.phase == DebugPhase::stopped && first.location.file == source && first.location.line == 10 &&
        has_local(first, "41"), "present the source frame and local variable after hitting the breakpoint");
  check(session.advance(DebugAction::next).phase == DebugPhase::running, "single-step over the assignment");
  const auto next = wait_for_stop(session);
  check(next.phase == DebugPhase::stopped && next.location.line == 11 && has_local(next, "42"),
        "update the source line and local state after stepping");
  check(session.advance(DebugAction::resume).phase == DebugPhase::running, "continue the inferior");
  check(wait_for_stop(session).phase == DebugPhase::exited, "observe normal inferior exit");

  check(session.start(root, target.executable, breakpoint, {}, debugger).phase == DebugPhase::running,
        "start a second session");
  check(wait_for_stop(session).phase == DebugPhase::stopped, "stop the second session on the breakpoint");
  write(root / "hold", "wait for termination");
  check(session.advance(DebugAction::resume).phase == DebugPhase::running &&
        !session.poll(ChannelClock::now() + 150ms), "leave the second inferior running");
  int pid = 0;
  std::ifstream(root / "inferior.pid") >> pid;
  check(pid > 1 && kill(pid, 0) == 0, "identify the running fixture before termination");
  session.close();
  check(kill(pid, 0) < 0 && errno == ESRCH, "terminate and reap the second inferior");
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    test_mi();
    if (argc == 3) return test_gdb(argv[1], argv[2]);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
