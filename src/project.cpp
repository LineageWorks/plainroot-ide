#include "project.hpp"

#include <plainroot/core/filesystem.hpp>

#include <jansson.h>
#include <glib.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <regex>
#include <unistd.h>

namespace plainroot::ide {
namespace fs = std::filesystem;

bool append_plainroot_app_files(const ProjectSpec& spec, ProjectFiles& files);
bool append_plainroot_widget_files(const ProjectSpec& spec, ProjectFiles& files);

namespace {

bool valid_project_name(std::string_view name) {
  return !name.empty() && name.size() <= 48 &&
         name.front() >= 'a' && name.front() <= 'z' &&
         name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == name.npos &&
         name != "meson" && name != "test" && name != "all" && name != "clean" &&
         name != "install" && name != "build";
}

struct TemporaryDirectory {
  fs::path path;
  ~TemporaryDirectory() {
    if (path.empty()) return;
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

bool child_of(const fs::path& child, const fs::path& root) {
  const auto relative = child.lexically_relative(root);
  return !relative.empty() && *relative.begin() != ".." && relative != ".";
}

ProcessResult invalid(int code) {
  ProcessResult result;
  result.spawn_error = code;
  return result;
}

}  // namespace

std::optional<ProjectFiles> plan_project(const ProjectSpec& spec) {
  if (!valid_project_name(spec.name)) return std::nullopt;
  ProjectFiles files{
      {".gitignore", "/build/\n/build-release/\n/build-gcc/\n/build-clang/\n/build-release-gcc/\n/build-release-clang/\n"},
  };
  if (spec.kind == TargetKind::plainroot_app) {
    if (!append_plainroot_app_files(spec, files)) return std::nullopt;
    return files;
  }

  if (spec.kind == TargetKind::plainroot_widget) {
    if (!append_plainroot_widget_files(spec, files)) return std::nullopt;
    return files;
  }

  if (spec.language == Language::lua) return std::nullopt;
  const bool cpp = spec.language == Language::cpp;
  const std::string suffix = cpp ? ".cpp" : ".c";
  const std::string header = cpp ? "sample.hpp" : "sample.h";
  const std::string source = "src/sample" + suffix;
  std::string meson = "project('" + spec.name + "', '" + (cpp ? "cpp" : "c") +
      "', version: '0.1.0', default_options: ['" + (cpp ? "cpp_std=c++23" : "c_std=c11") + "'])\n\n";
  meson += "headers = include_directories('include')\n";
  const auto program = "main" + suffix;
  const auto test_source = "tests/check" + suffix;
  files.push_back({"include/" + header, "#pragma once\n\nint sample_answer(void);\n"});
  files.push_back({source, "#include \"" + header + "\"\n\nint sample_answer(void) { return 42; }\n"});
  files.push_back({test_source, "#include \"" + header + "\"\n\nint main(void) { return sample_answer() != 42; }\n"});
  if (spec.kind == TargetKind::executable) {
    files.push_back({"src/" + program, "#include \"" + header +
        "\"\n#include <stdio.h>\n\nint main(void) { printf(\"%d\\n\", sample_answer()); return 0; }\n"});
    meson += "executable('" + spec.name + "', ['src/" + program + "', '" + source +
        "'], include_directories: headers, install: true)\n";
    meson += "check = executable('" + spec.name + "-test', ['" + test_source + "', '" + source +
        "'], include_directories: headers)\n";
  } else {
    const auto library = spec.kind == TargetKind::shared_library ? "shared_library" : "static_library";
    meson += std::string("sample = ") + library + "('" + spec.name + "', '" + source +
        "', include_directories: headers, install: true)\n";
    meson += "install_headers('include/" + header + "', subdir: '" + spec.name + "')\n";
    meson += "import('pkgconfig').generate(sample, description: '" + spec.name +
        " sample library', subdirs: '" + spec.name + "')\n";
    meson += "check = executable('" + spec.name + "-test', '" + test_source +
        "', include_directories: headers, link_with: sample)\n";
  }
  meson += "test('sample', check)\n";
  files.push_back({"meson.build", std::move(meson)});
  return files;
}

std::error_code generate_project(const fs::path& parent, const std::string& name,
                                 const ProjectFiles& files) {
  if (!valid_project_name(name) || files.empty()) return std::make_error_code(std::errc::invalid_argument);
  std::error_code error;
  auto directory = fs::canonical(parent, error);
  if (error) return error;
  if (!fs::is_directory(directory, error)) return error ? error : std::make_error_code(std::errc::not_a_directory);
  auto pattern = (directory / ".plainroot-ide-XXXXXX").string();
  if (!mkdtemp(pattern.data())) return {errno, std::generic_category()};
  TemporaryDirectory temporary{pattern};

  for (const auto& file : files) {
    const fs::path relative(file.path);
    if (relative.is_absolute() || relative.empty() ||
        std::any_of(relative.begin(), relative.end(), [](const auto& part) {
          return part == ".." || part == "." || part.empty();
        }))
      return std::make_error_code(std::errc::invalid_argument);
    const auto dest = temporary.path / relative;
    fs::create_directories(dest.parent_path(), error);
    if (error) return error;
    if (fs::exists(dest, error)) return std::make_error_code(std::errc::file_exists);
    if (error) return error;
    int32_t native = 0;
    if (plainroot::core::filesystem::write_utf8(dest.string(), file.content, {}, &native) != PLAINROOT_CORE_FS_OK)
      return {native ? native : EIO, std::generic_category()};
  }
  if (renameat2(AT_FDCWD, temporary.path.c_str(), AT_FDCWD,
                (directory / name).c_str(), RENAME_NOREPLACE) != 0)
    return {errno, std::generic_category()};
  temporary.path.clear();
  return {};
}

BuildSystem build_system(const BuildBackend& backend) {
  if (std::holds_alternative<MakeProfile>(backend)) return BuildSystem::make;
  if (std::holds_alternative<CMakeProfile>(backend)) return BuildSystem::cmake;
  return BuildSystem::meson;
}

fs::path project_build_directory(const BuildProfile& profile) {
  const fs::path build(profile.build_directory);
  if (build.empty() || build.is_absolute() || build.has_parent_path() || build == "." || build == "..")
    return {};
  std::error_code error;
  const auto directory = fs::weakly_canonical(profile.root / build, error);
  return !error && child_of(directory, profile.root) ? directory : fs::path{};
}

namespace {

RunnableTarget runnable_target(const fs::path& abs_build) {
  std::error_code error;
  using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
  plainroot::core::filesystem::Buffer info;
  const auto introspection = abs_build / "meson-info/intro-targets.json";
  if (plainroot::core::filesystem::read_utf8(
          introspection.string(), info, {.maximum_bytes = 4 * 1024 * 1024}) != PLAINROOT_CORE_FS_OK)
    return {{}, ENOENT};
  Json targets(json_loadb(info.text().data(), info.text().size(), 0, nullptr), json_decref);
  if (!json_is_array(targets.get())) return {{}, ENOENT};
  size_t index;
  json_t* target;
  std::vector<fs::path> installed, local;
  json_array_foreach(targets.get(), index, target) {
    const auto* kind = json_string_value(json_object_get(target, "type"));
    const auto* filename = json_string_value(json_array_get(json_object_get(target, "filename"), 0));
    if (!kind || std::string_view(kind) != "executable" || !filename) continue;
    auto path = fs::weakly_canonical(abs_build / filename, error);
    if (!error && child_of(path, abs_build) && fs::is_regular_file(path, error)) {
      auto& candidates = json_is_true(json_object_get(target, "installed")) ? installed : local;
      candidates.push_back(std::move(path));
    }
  }
  const auto& candidates = installed.empty() ? local : installed;
  if (candidates.size() > 1) return {{}, ENOTUNIQ};
  if (candidates.empty()) return {{}, ENOENT};
  return {candidates.front()};
}

}  // namespace

RunnableTarget resolve_runnable_target(const BuildProfile& profile) {
  if (build_system(profile.backend) != BuildSystem::meson) return {{}, ENOTSUP};
  const auto directory = project_build_directory(profile);
  return directory.empty() ? RunnableTarget{{}, EINVAL} : runnable_target(directory);
}

fs::path compile_commands_directory(const BuildProfile& profile) {
  if (const auto* make = std::get_if<MakeProfile>(&profile.backend)) {
    const auto database = make_compile_database(profile.root, *make);
    return database.empty() ? fs::path{} : profile.root / make->compile_directory;
  }
  if (const auto* cmake = std::get_if<CMakeProfile>(&profile.backend))
    return cmake_compile_commands_directory(profile, *cmake);
  return profile.root / profile.build_directory;
}

ProcessResult build_project(const BuildProfile& profile, BuildAction action,
                            std::stop_token stop) {
  const auto& root = profile.root;
  if (const auto* cmake = std::get_if<CMakeProfile>(&profile.backend))
    return build_cmake_project(profile, *cmake, action, stop);
  if (const auto* make = std::get_if<MakeProfile>(&profile.backend)) {
    if (action != BuildAction::build && action != BuildAction::test) return invalid(ENOTSUP);
    auto task = make_task(root, *make, action == BuildAction::test);
    if (!task) return invalid(EINVAL);
    auto result = run_process(task->directory, task->arguments, stop);
    std::string command;
    for (const auto& argument : task->arguments) {
      const std::unique_ptr<char, decltype(&g_free)> quoted(g_shell_quote(argument.c_str()), g_free);
      if (!command.empty()) command += ' ';
      command += quoted.get();
    }
    result.output = task->directory.string() + "\n\n" + command + "\n\n" + result.output;
    return result;
  }
  if (action == BuildAction::discover) return invalid(ENOTSUP);
  const auto abs_build = project_build_directory(profile);
  if (abs_build.empty()) return invalid(EINVAL);
  std::error_code error;
  if (action == BuildAction::configure) {
    const bool configured = fs::is_regular_file(abs_build / "meson-private/coredata.dat", error);
    std::vector<std::string> args;
    if (profile.compiler == Compiler::gcc) args = {"env", "CC=gcc", "CXX=g++"};
    if (profile.compiler == Compiler::clang) args = {"env", "CC=clang", "CXX=clang++"};
    args.insert(args.end(), {profile.meson, "setup", "--backend=ninja", "--buildtype=" + profile.build_type});
    if (configured) args.push_back("--reconfigure");
    args.insert(args.end(), {abs_build.string(), root.string()});
    return run_process(root, args, stop);
  }
  if (action == BuildAction::build)
    return run_process(root, {profile.meson, "compile", "-C", abs_build.string()}, stop);
  if (action == BuildAction::test)
    return run_process(root, {profile.meson, "test", "-C", abs_build.string(), "--print-errorlogs"}, stop);
  if (action == BuildAction::stage) {
    const auto stage = fs::weakly_canonical(abs_build / "stage", error);
    if (error || !child_of(stage, abs_build)) return invalid(EINVAL);
    return run_process(root, {profile.meson, "install", "-C", abs_build.string(), "--destdir", stage.string()}, stop);
  }

  auto target = runnable_target(abs_build);
  if (target.error) return invalid(target.error);
  const auto catalogs = abs_build / "po";
  if (fs::is_directory(catalogs, error))
    return run_process(root, {"env", "PLAINROOT_I18N_LOCALE_DIR=" + catalogs.string(),
                             target.executable.string()}, stop);
  return run_process(root, {target.executable.string()}, stop);
}

std::optional<Diagnostic> first_diagnostic(std::string_view output,
                                           const BuildProfile& profile) {
  const auto& root = profile.root;
  const auto* make = std::get_if<MakeProfile>(&profile.backend);
  const auto directory = root / (make ? make->directory : fs::path(profile.build_directory));
  static const std::regex location(R"(^(.+):([0-9]+):([0-9]+): )");
  while (!output.empty()) {
    const auto end = output.find('\n');
    const std::string line(output.substr(0, end));
    std::smatch match;
    if (line.size() <= 4096 && std::regex_search(line, match, location)) {
      const auto number = match[2].str();
      std::size_t row = 0;
      const auto parsed = std::from_chars(number.data(), number.data() + number.size(), row);
      if (parsed.ec == std::errc{} && row) {
        for (const auto& base : {directory, root}) {
          std::error_code error;
          auto path = fs::weakly_canonical(base / match[1].str(), error);
          if (!error && child_of(path, root) && fs::is_regular_file(path, error))
            return Diagnostic{std::move(path), row};
        }
      }
    }
    if (end == output.npos) break;
    output.remove_prefix(end + 1);
  }
  return std::nullopt;
}

Diff inspect_diff(const fs::path& root, const fs::path& file, std::stop_token stop) {
  Diff diff;
  if (!child_of(file, root)) return diff;
  const auto path = file.lexically_relative(root).string();
  auto status = run_process(root, {"git", "--no-optional-locks", "--literal-pathspecs",
                                   "status", "--porcelain=v1", "--", path}, stop);
  if (!status.ok()) return diff;
  auto unstaged = run_process(root, {"git", "--no-optional-locks", "--literal-pathspecs",
                                     "diff", "--no-ext-diff", "--no-textconv", "--", path}, stop);
  auto staged = run_process(root, {"git", "--no-optional-locks", "--literal-pathspecs",
                                   "diff", "--cached", "--no-ext-diff", "--no-textconv", "--", path}, stop);
  if (!unstaged.ok() || !staged.ok()) return diff;
  diff.status = std::move(status.output);
  diff.unstaged = std::move(unstaged.output);
  diff.staged = std::move(staged.output);
  diff.truncated = unstaged.truncated || staged.truncated || status.truncated;
  diff.available = true;
  return diff;
}

}  // namespace plainroot::ide
