#pragma once

#include "process.hpp"

#include <optional>

namespace plainroot::ide {

struct CMakeProfile {
  std::filesystem::path source_directory = ".";
  bool export_compile_commands = true;
};

struct BuildProfile;
enum class BuildAction;

struct CMakeTargets {
  std::string configuration;
  std::vector<std::string> names;
};

std::filesystem::path cmake_source_directory(const std::filesystem::path& root,
                                             const CMakeProfile& profile);
std::optional<CMakeTargets> read_cmake_targets(const std::filesystem::path& source,
                                              const std::filesystem::path& build);
std::optional<std::vector<std::string>> read_ctest_names(std::string_view output);
std::filesystem::path cmake_compile_commands_directory(const BuildProfile& profile,
                                                        const CMakeProfile& config);
ProcessResult build_cmake_project(const BuildProfile& profile, const CMakeProfile& config,
                                  BuildAction action, std::stop_token stop);

}  // namespace plainroot::ide
