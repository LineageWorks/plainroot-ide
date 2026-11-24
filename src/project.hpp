#pragma once

#include "process.hpp"
#include "make_project.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace plainroot::ide {

enum class Language { c, cpp, lua };
enum class TargetKind { executable, shared_library, static_library, plainroot_app, plainroot_widget };
enum class Compiler { system, gcc, clang };
enum class BuildAction { configure, build, test, run, stage };

struct ProjectSpec {
  std::string name;
  Language language;
  TargetKind kind;
  std::string display_name{};
  std::string identity{};
};

struct GeneratedFile {
  std::string path;
  std::string content;
};

using ProjectFiles = std::vector<GeneratedFile>;

std::optional<ProjectFiles> plan_project(const ProjectSpec& spec);
std::error_code generate_project(const std::filesystem::path& parent,
                                 const std::string& name,
                                 const ProjectFiles& files);
struct BuildProfile {
  std::filesystem::path root;
  std::string build_directory = "build";
  std::string meson = "meson";
  std::string build_type = "debug";
  Compiler compiler = Compiler::system;
  std::optional<MakeProfile> make{};
};
struct RunnableTarget {
  std::filesystem::path executable;
  int error = 0;
};
RunnableTarget resolve_runnable_target(const BuildProfile& profile);
std::filesystem::path compile_commands_directory(const BuildProfile& profile);
ProcessResult build_project(const BuildProfile& profile, BuildAction action,
                            std::stop_token stop = {});

struct Diagnostic {
  std::filesystem::path path;
  std::size_t line = 0;
};
std::optional<Diagnostic> first_diagnostic(std::string_view output,
                                           const BuildProfile& profile);

struct Diff {
  std::string status;
  std::string unstaged;
  std::string staged;
  bool truncated = false;
  bool available = false;
};
Diff inspect_diff(const std::filesystem::path& root,
                  const std::filesystem::path& file,
                  std::stop_token stop = {});

}  // namespace plainroot::ide
