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
}  // namespace

int main() {
  try {
    const std::unique_ptr<char, decltype(&g_free)> path(g_dir_make_tmp("plainroot-ide-settings-XXXXXX", nullptr), g_free);
    check(bool(path), "create temporary fixture");
    const TemporaryDirectory fixture{path.get()};
    exercise(fixture.path);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
