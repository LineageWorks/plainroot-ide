#include "project.hpp"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace plainroot::ide;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void expect(const ProcessResult& result, const char* message) {
  if (!result.ok())
    std::cerr << result.exit_code << " / " << result.spawn_error << '\n' << result.output;
  check(result.ok(), message);
}

void exercise(const fs::path& parent, const fs::path& fixture) {
  const auto root = parent / "Make example";
  fs::copy(fixture, root, fs::copy_options::recursive);
  const auto directory = root / "native sources";
  BuildProfile profile{root};
  profile.backend = MakeProfile{"Build Rules.mk", directory.filename(), {"application", "receipt"},
                              {"sh", "checkout.sh", "one argument $literal ; still one"}, directory.filename()};
  auto& config = std::get<MakeProfile>(profile.backend);
  check(validate_make_profile(root, config) == MakeIssue::none, "select explicit existing Make profile");
  const auto arguments = parse_task_arguments("sh checkout.sh 'one argument $literal ; still one'");
  check(arguments == config.test_command && !parse_task_arguments("sh '"),
        "quote grouped arguments without expanding shell syntax");
  check(!fs::exists(directory / "app") && !fs::exists(directory / "unwanted"),
        "profile inspection does not evaluate Make");
  auto invalid = config;
  invalid.targets = {"-f"};
  check(validate_make_profile(root, invalid) == MakeIssue::targets && !make_task(root, invalid, false),
        "reject target arguments interpreted as options");
  invalid = config;
  invalid.targets = {"NAME=value"};
  check(validate_make_profile(root, invalid) == MakeIssue::targets, "reject assignments as target names");
  invalid = config;
  invalid.directory = parent;
  check(validate_make_profile(root, invalid) == MakeIssue::directory, "reject directories outside workspace");
  std::ofstream(parent / "outside.mk") << "all:\n";
  fs::create_symlink(parent / "outside.mk", root / "linked.mk");
  invalid = config;
  invalid.makefile = "linked.mk";
  check(validate_make_profile(root, invalid) == MakeIssue::makefile && !make_task(root, invalid, false),
        "reject Makefile symlinks outside workspace");
  check(compile_commands_directory(profile).empty(), "report optional compilation database unavailable");
  std::ofstream(parent / "outside.json") << "[]";
  fs::create_symlink(parent / "outside.json", directory / "compile_commands.json");
  check(compile_commands_directory(profile).empty(), "avoid handing outside compilation database to clangd");
  fs::remove(directory / "compile_commands.json");
  std::ofstream(directory / "compile_commands.json") << "[]";
  check(compile_commands_directory(profile) == directory, "report explicitly selected database in workspace");

  check(build_project(profile, BuildAction::configure).spawn_error == ENOTSUP &&
        resolve_runnable_target(profile).error == ENOTSUP, "avoid using Meson metadata for a Make workspace");
  const auto source = directory / "main.c";
  std::ifstream input(source);
  const std::string original(std::istreambuf_iterator<char>(input), {});
  input.close();
  std::ofstream(source, std::ios::app) << "\n#error deliberately broken\n";
  const auto failed = build_project(profile, BuildAction::build);
  const auto diagnostic = first_diagnostic(failed.output, profile);
  check(!failed.ok() && diagnostic && diagnostic->path == source && diagnostic->line != 0,
        "resolve relative compiler diagnostics against the selected working directory");
  std::ofstream(source) << original;
  const auto build = build_project(profile, BuildAction::build);
  expect(build, "compile existing Make project and build both targets");
  check(build.output.starts_with(directory.string()) && fs::is_regular_file(directory / "receipt.txt") &&
        !fs::exists(directory / "unwanted"), "use exact working directory and targets");
  const auto test = build_project(profile, BuildAction::test);
  expect(test, "invoke project test command");
  check(test.output.ends_with("Make fixture\n"), "pass arguments literally to project test command");

  config.test_command = {"make", "--file=" + (root / config.makefile).string(), "slow"};
  std::stop_source cancel;
  ProcessResult stopped;
  std::jthread running([&] { stopped = build_project(profile, BuildAction::test, cancel.get_token()); });
  for (unsigned i = 0; i < 500 && !fs::exists(directory / "test.started"); ++i)
    std::this_thread::sleep_for(10ms);
  const bool started = fs::exists(directory / "test.started");
  cancel.request_stop();
  running.join();
  check(started && stopped.canceled && !fs::exists(directory / "test.finished"),
        "cancel running Make test and stop its recipe group");
  expect(build_project(profile, BuildAction::build), "rebuild immediately after canceling");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 1;
  std::string temp = (fs::temp_directory_path() / "plainroot-ide-make.XXXXXX").string();
  if (!mkdtemp(temp.data())) return 1;
  int result = 0;
  try {
    exercise(fs::canonical(temp), fs::canonical(argv[1]));
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(temp, ignored);
  return result;
}
