#include "build_preferences.hpp"

#include <glib.h>

#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace plainroot::ide;
namespace fs = std::filesystem;

struct TemporaryDirectory {
  fs::path path;
  ~TemporaryDirectory() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void exercise(const fs::path& parent) {
  const auto config = parent / "config";
  check(g_setenv("XDG_CONFIG_HOME", config.c_str(), true), "select private config");
  const auto first = parent / "one" / "example";
  const auto second = parent / "two" / "example";
  fs::create_directories(first);
  fs::create_directories(second);
  check(!load_build_preferences(first) && !fs::exists(config), "opening creates no files");

  const auto cmake = CMakeProfile{"sources café", false};
  const MakeSetupFields make{" Rules.mk", ".", "app docs",
                            "sh check 'literal ; $argument' -- \\name", ""};
  check(save_build_preferences(first, {cmake, Compiler::clang, true}), "save CMake settings");
  check(!load_build_preferences(second), "same project name uses different settings");
  check(save_build_preferences(second, {make, Compiler::gcc, false}), "save Make settings");
  auto a = load_build_preferences(first);
  auto b = load_build_preferences(second);
  check(a && a->compiler == Compiler::clang && a->release, "restore Clang and Release");
  const auto cmake_result = std::get<CMakeProfile>(a->setup);
  check(cmake_result.source_directory == cmake.source_directory &&
            !cmake_result.export_compile_commands, "restore CMake source and database choice");
  check(b && b->compiler == Compiler::gcc && !b->release &&
            std::get<MakeSetupFields>(b->setup) == make, "restore literal Make fields and Debug");
  check(fs::is_empty(first) && fs::is_empty(second), "no files written inside either project");

  check(save_build_preferences(first, {}), "switch an existing workspace back to defaults");
  a = load_build_preferences(first);
  check(a && a->compiler == Compiler::system && !a->release &&
            std::holds_alternative<std::monostate>(a->setup), "restore Meson defaults");

  const auto storage = config / "plainroot" / "ide" / "build-profiles";
  for (const auto& file : fs::directory_iterator(storage)) {
    const auto permissions = file.status().permissions();
    check(permissions == (fs::perms::owner_read | fs::perms::owner_write), "preferences are private");
    std::ofstream(file.path()) << "[Build]\nVersion=2\nCompiler=gcc\nRelease=true\nSystem=meson\n";
  }
  check(!load_build_preferences(first) && !load_build_preferences(second), "ignore unknown schemas");
  fs::remove_all(storage);
  std::ofstream(storage) << "directory unavailable";
  check(!save_build_preferences(first, {}), "report write failure");
}

void exercise_portable_profiles(const fs::path& parent) {
  const auto source = parent / "source";
  const auto target = parent / "relocated source";
  const auto cmake_dir = fs::path("CMake sources café");
  fs::create_directories(source / cmake_dir);
  fs::create_directories(target / cmake_dir);
  fs::remove(parent / "config/plainroot/ide/build-profiles");
  check(save_build_preferences(target, {std::monostate{}, Compiler::clang, true}),
        "save distinct local settings before reading portable profiles");
  const auto cmake_file = parent / "cmake.plainroot-build.ini";
  check(write_portable_build_profile(cmake_file, source,
            {CMakeProfile{source / cmake_dir, false}, Compiler::gcc, true}) == BuildProfileExport::saved,
        "export and normalize the CMake source directory");
  check(write_portable_build_profile(cmake_file, source, {}) == BuildProfileExport::exists,
        "reject an existing destination without replacing it");
  auto cmake = read_portable_build_profile(cmake_file, target);
  check(cmake && cmake->compiler == Compiler::gcc && cmake->release &&
            std::get<CMakeProfile>(cmake->setup).source_directory == cmake_dir &&
            !std::get<CMakeProfile>(cmake->setup).export_compile_commands, "restore a moved CMake profile");
  const auto meson_file = parent / "meson.plainroot-build.ini";
  check(write_portable_build_profile(meson_file, source, {}) == BuildProfileExport::saved,
        "export a default Meson profile");
  const auto meson = read_portable_build_profile(meson_file, target);
  check(meson && std::holds_alternative<std::monostate>(meson->setup), "read a portable Meson profile");

  MakeSetupFields make{(source / "Build Rules.mk").native(), ".", "app docs",
                       "./check 'literal ; $argument'", "build-cache"};
  const auto make_file = parent / "make.plainroot-build.ini";
  check(write_portable_build_profile(make_file, source, {make}) == BuildProfileExport::saved,
        "export Make paths and literal test arguments");
  make[makefile] = "Build Rules.mk";
  const auto loaded = read_portable_build_profile(make_file, target);
  check(loaded && std::get<MakeSetupFields>(loaded->setup) == make, "restore a moved Make profile");
  fs::create_directory_symlink(parent, target / "build-cache");
  check(!read_portable_build_profile(make_file, target), "reject a directory alias outside the target");
  check(write_portable_build_profile(parent / "outside.ini", source, {CMakeProfile{parent}}) ==
        BuildProfileExport::invalid, "reject export paths outside the project");
  make[tests] = "/usr/bin/make check";
  check(write_portable_build_profile(parent / "absolute-tool.ini", source, {make}) ==
        BuildProfileExport::invalid, "reject a machine-specific test executable");

  const auto invalid = parent / "invalid.ini";
  const auto write_cmake_profile = [&](std::string_view path) {
    std::ofstream(invalid) << "[Plainroot IDE Build Profile]\nVersion=1\nCompiler=system\nRelease=false\n"
                             "System=cmake\nExportCompilationDatabase=true\nSourceDirectory=" << path << '\n';
  };
  write_cmake_profile(target.native());
  check(!read_portable_build_profile(invalid, target), "reject absolute paths in an imported file");
  write_cmake_profile("src/../src");
  check(!read_portable_build_profile(invalid, target), "reject parent segments in an imported file");
  const auto local = load_build_preferences(target);
  check(local && local->compiler == Compiler::clang && local->release &&
            std::holds_alternative<std::monostate>(local->setup),
        "reading a portable file leaves local settings untouched");
}
}  // namespace

int main() {
  try {
    const std::unique_ptr<char, decltype(&g_free)> path(g_dir_make_tmp("plainroot-ide-settings-XXXXXX", nullptr), g_free);
    check(bool(path), "create temporary fixture");
    const TemporaryDirectory fixture{path.get()};
    exercise(fixture.path);
    exercise_portable_profiles(fixture.path);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
