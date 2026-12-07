#pragma once

#include "project.hpp"

#include <array>

namespace plainroot::ide {

inline constexpr size_t build_setup_field_limit = 4096;
enum MakeField : size_t { makefile, directory, targets, tests, compile_directory, make_field_count };
using MakeSetupFields = std::array<std::string, make_field_count>;
using BuildSetup = std::variant<std::monostate, MakeSetupFields, CMakeProfile>;

struct BuildPreferences {
  BuildSetup setup;
  Compiler compiler = Compiler::system;
  bool release = false;
};

// Workspaces are identified by their canonical local paths.
std::optional<BuildPreferences> load_build_preferences(const std::filesystem::path& workspace);
bool save_build_preferences(const std::filesystem::path& workspace, const BuildPreferences& settings);

enum class BuildProfileExport { saved, invalid, exists, failed };

// Portable files store relative project paths and are loaded only when selected.
std::optional<BuildPreferences> read_portable_build_profile(const std::filesystem::path& path,
                                                           const std::filesystem::path& workspace);
BuildProfileExport write_portable_build_profile(const std::filesystem::path& path,
                                                const std::filesystem::path& workspace,
                                                BuildPreferences settings);

}  // namespace plainroot::ide
