#include "make_project.hpp"

#include <glib.h>

#include <algorithm>
#include <memory>

namespace plainroot::ide {
namespace fs = std::filesystem;
namespace {

fs::path scoped_path(const fs::path& root, const fs::path& input, bool directory) {
  if (root.empty() || input.empty() || input.native().find('\0') != std::string::npos) return {};
  std::error_code error;
  const auto path = fs::canonical(root / input, error);
  if (error) return {};
  const auto relative = path.lexically_relative(root);
  if (relative.empty() || *relative.begin() == "..") return {};
  const bool matches = directory ? fs::is_directory(path, error) : fs::is_regular_file(path, error);
  return matches && !error ? path : fs::path{};
}

bool contains_nul(const std::string& argument) {
  return argument.find('\0') != std::string::npos;
}

bool valid_target(const std::string& target) {
  return !target.empty() && target.front() != '-' && !contains_nul(target) &&
      target.find('=') == std::string::npos;
}

bool valid_targets(const std::vector<std::string>& targets) {
  return !targets.empty() && std::ranges::all_of(targets, valid_target);
}

bool valid_test_command(const std::vector<std::string>& args) {
  return !args.empty() && !args.front().empty() && !std::ranges::any_of(args, contains_nul);
}

}  // namespace

std::optional<std::vector<std::string>> parse_task_arguments(std::string_view text) {
  if (text.empty()) return std::vector<std::string>{};
  if (text.find_first_of("\n\r") != text.npos || text.find('\0') != text.npos) return std::nullopt;
  if (text.find_first_not_of(" \t") == text.npos) return std::vector<std::string>{};
  int count = 0;
  char** values = nullptr;
  if (!g_shell_parse_argv(std::string(text).c_str(), &count, &values, nullptr))
    return std::nullopt;
  const std::unique_ptr<char*, decltype(&g_strfreev)> owner(values, g_strfreev);
  return std::vector<std::string>(values, values + count);
}

MakeIssue validate_make_profile(const fs::path& root, const MakeProfile& profile) {
  if (scoped_path(root, profile.makefile, false).empty()) return MakeIssue::makefile;
  if (scoped_path(root, profile.directory, true).empty()) return MakeIssue::directory;
  if (!valid_targets(profile.targets)) return MakeIssue::targets;
  if (!profile.test_command.empty() && !valid_test_command(profile.test_command)) return MakeIssue::test_command;
  if (!profile.compile_directory.empty() && scoped_path(root, profile.compile_directory, true).empty())
    return MakeIssue::compile_directory;
  return MakeIssue::none;
}

std::optional<MakeTask> make_task(const fs::path& root, const MakeProfile& profile, bool test) {
  auto directory = scoped_path(root, profile.directory, true);
  if (directory.empty()) return std::nullopt;
  if (test) {
    if (!valid_test_command(profile.test_command)) return std::nullopt;
    return MakeTask{std::move(directory), profile.test_command};
  }
  const auto makefile = scoped_path(root, profile.makefile, false);
  if (makefile.empty() || !valid_targets(profile.targets)) return std::nullopt;
  std::vector<std::string> args{"make", "--file=" + makefile.string(), "--"};
  args.insert(args.end(), profile.targets.begin(), profile.targets.end());
  return MakeTask{std::move(directory), std::move(args)};
}

fs::path make_compile_database(const fs::path& root, const MakeProfile& profile) {
  const auto directory = scoped_path(root, profile.compile_directory, true);
  return directory.empty() ? fs::path{} : scoped_path(root, directory / "compile_commands.json", false);
}

}  // namespace plainroot::ide
