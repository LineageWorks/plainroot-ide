#include "codex_session.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace plainroot::ide;

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Scratch {
  Scratch() {
    char pattern[] = "/tmp/plainroot-ide-codex.XXXXXX";
    const auto* path = mkdtemp(pattern);
    check(path != nullptr, "create private Codex test directory");
    directory = path;
  }
  ~Scratch() {
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
  fs::path directory;
};

void fixture_tests(const fs::path& root, const char* python, const char* fixture) {
  constexpr std::string_view prompt = "Answer café\nwith detail.";
  CodexSession client;
  auto start = [&](const char* scenario) {
    return client.connect(root, {python, fixture, scenario}, "/empty", "/profile");
  };

  check(start("bad-profile") == ChannelStatus::rejected, "require expected isolated app-server profile");
  CodexAccount state{};
  check(start("wrong-id") == ChannelStatus::ok && client.account(state) == ChannelStatus::protocol_error,
        "reject unexpected JSON-RPC response identity");
  check(start("unsigned") == ChannelStatus::ok && client.account(state) == ChannelStatus::ok &&
        state == CodexAccount::signed_out && client.run(prompt, {}, {}) == ChannelStatus::ineligible &&
        !fs::exists(root / "opened-unsigned"), "require managed ChatGPT sign-in before creating a thread");

  CodexDeviceLogin sign_in;
  check(start("login-url") == ChannelStatus::ok &&
        client.start_login(sign_in) == ChannelStatus::protocol_error && sign_in.user_code.empty(),
        "reject a device-verification URL outside the provider");
  check(start("login") == ChannelStatus::ok && client.start_login(sign_in) == ChannelStatus::ok &&
        sign_in.user_code == "MOCK-1234" && client.wait_for_login({}) == ChannelStatus::ok &&
        client.account(state) == ChannelStatus::ok && state == CodexAccount::chatgpt &&
        client.logout() == ChannelStatus::ok && fs::exists(root / "logged-out"),
        "handle early completion for the matching device login and sign out");

  std::stop_source cancel_login;
  check(start("cancel-login") == ChannelStatus::ok && client.start_login(sign_in) == ChannelStatus::ok,
        "start device login for cancellation");
  cancel_login.request_stop();
  check(client.wait_for_login(cancel_login.get_token()) == ChannelStatus::canceled &&
        fs::exists(root / "canceled-login"), "send the matching login cancellation");

  check(start("policy") == ChannelStatus::ok && client.run(prompt, {}, {}) == ChannelStatus::rejected &&
        fs::exists(root / "opened-policy") && !fs::exists(root / "submitted-policy"),
        "validate effective thread policy before transmitting any prompt");
  check(start("stream") == ChannelStatus::ok, "initialize streaming fixture");
  const std::string oversized(CodexSession::prompt_limit + 1, 'x');
  check(client.run(oversized, {}, {}) == ChannelStatus::ineligible &&
        client.run("\xff", {}, {}) == ChannelStatus::ineligible && !fs::exists(root / "opened-stream"),
        "reject oversized or invalid UTF-8 before starting a thread");
  std::string answer;
  check(client.run(prompt, [&](auto text) { answer += text; }, {}) == ChannelStatus::ok &&
        answer == "Café detail!", "stream matching text once and ignore events from stale threads and turns");
  for (const auto* mode : {"denied-command", "denied-tool"}) {
    check(start(mode) == ChannelStatus::ok && client.run(prompt, {}, {}) == ChannelStatus::rejected &&
          fs::exists(root / mode), "refuse inbound command approvals and dynamic tools");
  }
  check(start("unexpected-item") == ChannelStatus::ok &&
        client.run(prompt, {}, {}) == ChannelStatus::rejected, "stop on unexpected tool activity");
  check(start("cancel") == ChannelStatus::ok, "initialize interrupt fixture");
  std::stop_source stop;
  check(client.run(prompt, [&](auto) { stop.request_stop(); }, stop.get_token()) == ChannelStatus::canceled &&
        fs::exists(root / "interrupted"), "interrupt the active thread and turn");
  check(start("closed") == ChannelStatus::ok && client.run(prompt, {}, {}) == ChannelStatus::closed,
        "detect process exit before turn acknowledgement");
  check(start("large-frame") == ChannelStatus::ok &&
        client.run(prompt, {}, {}) == ChannelStatus::protocol_error, "bound incoming JSONL frames");
  check(start("failed") == ChannelStatus::ok && client.run(prompt, {}, {}) == ChannelStatus::rejected,
        "report a completed server failure without exposing server error text");
}

void local_handshake(const fs::path& root, const char* bwrap, const fs::path& native_server) {
  check(native_server.is_absolute(), "pass an absolute path to the installed native static Codex executable");
  const auto profile = root / "profile";
  fs::create_directory(profile);
  CodexSession client;
  check(client.connect(root, {bwrap, "--unshare-all", "--die-with-parent", "--clearenv",
      "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--dir", "/empty",
      "--bind", profile, "/profile", "--ro-bind", native_server, "/bin/codex",
      "--setenv", "HOME", "/empty", "--setenv", "CODEX_HOME", "/profile", "--chdir", "/empty",
      "--", "/bin/codex", "app-server", "--listen", "stdio://"}, "/empty", "/profile") == ChannelStatus::ok,
      "initialize real app-server in an isolated profile and network namespace");
  CodexAccount state{};
  check(client.account(state) == ChannelStatus::ok && state == CodexAccount::signed_out,
        "read real signed-out app-server state without refreshing credentials");
  check(client.run("Offline synthetic trial", {}, {}) == ChannelStatus::ineligible,
        "keep a real signed-out app-server from receiving prompt data");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    Scratch scratch;
    if (argc == 3) fixture_tests(scratch.directory, argv[1], argv[2]);
    else if (argc == 4 && std::string_view(argv[1]) == "--local")
      local_handshake(scratch.directory, argv[2], argv[3]);
    else throw std::runtime_error("pass Python and fixture, or --local with Bubblewrap and native Codex");
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
