#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::ide {

struct MakeProfile {
  std::filesystem::path makefile;
  std::filesystem::path directory;
  std::vector<std::string> targets;
  std::vector<std::string> test_command;
  std::filesystem::path compile_directory;
};

enum class MakeIssue { none, makefile, directory, targets, test_command, compile_directory };

struct MakeTask {
  std::filesystem::path directory;
  std::vector<std::string> arguments;
};

// Text entry accepts quoting for a single argument; it performs no shell expansion.
std::optional<std::vector<std::string>> parse_task_arguments(std::string_view text);
MakeIssue validate_make_profile(const std::filesystem::path& root, const MakeProfile& profile);
std::optional<MakeTask> make_task(const std::filesystem::path& root, const MakeProfile& profile,
                                  bool test);
std::filesystem::path make_compile_database(const std::filesystem::path& root,
                                            const MakeProfile& profile);

}  // namespace plainroot::ide
