#include "project.hpp"

#include <jansson.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace plainroot::ide;
namespace fs = std::filesystem;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void expect(const ProcessResult& result, const char* message) {
  if (!result.ok())
    std::cerr << result.exit_code << " / " << result.spawn_error << '\n' << result.output;
  check(result.ok(), message);
}

std::string read(const fs::path& path) {
  std::ifstream input(path);
  check(input.good(), "read fixture");
  return {std::istreambuf_iterator<char>(input), {}};
}

void write(const fs::path& path, std::string_view content) {
  std::ofstream output(path);
  output << content;
  output.flush();
  check(output.good(), "write fixture");
}

void substitute(std::string& model, std::string_view tag, const fs::path& path) {
  const auto position = model.find(tag);
  check(position != model.npos, "find reply placeholder");
  const std::unique_ptr<json_t, decltype(&json_decref)> value(json_string(path.c_str()), json_decref);
  const std::unique_ptr<char, decltype(&free)> encoded(json_dumps(value.get(), JSON_ENCODE_ANY), free);
  check(static_cast<bool>(encoded), "encode fixture path");
  model.replace(position, tag.size(), encoded.get());
}

void parser(const fs::path& root, const fs::path& fixture) {
  const auto source = root / "sample source", build = root / "sample build";
  const auto reply = build / ".cmake/api/v1/reply";
  fs::create_directories(reply);
  const auto index = "index-2026-11-23T06-12-09-0000.json";
  fs::copy_file(fixture / index, reply / index);
  auto model = read(fixture / "codemodel-fixture.json.in");
  substitute(model, "@SOURCE@", source);
  substitute(model, "@BUILD@", build);
  const auto model_file = reply / "codemodel-fixture.json";
  write(model_file, model);
  write(reply / "index-2025-10-01T00-00-00-0000.json", "{}");
  const auto targets = read_cmake_targets(source, build);
  check(targets && targets->configuration == "Debug" &&
        targets->names == std::vector<std::string>{"fixture-exe", "fixture-lib"},
        "select current index and follow the versioned client reply");
  check(!read_cmake_targets(root, build), "reject replies for other sources");
  const auto error = reply / "error-2026-11-23T06-12-10-0000.json";
  write(error, "{}");
  check(!read_cmake_targets(source, build), "newer configure error hides stale success replies");
  fs::remove(error);
  write(root / "outside.json", model);
  fs::remove(model_file);
  fs::create_symlink(root / "outside.json", model_file);
  check(!read_cmake_targets(source, build), "reject File API references outside the reply directory");
  fs::remove(model_file);
  write(model_file, "invalid JSON");
  check(!read_cmake_targets(source, build), "reject truncated or malformed reply");
  check(!read_ctest_names(R"({"kind":"ctestInfo","version":{"major":2},"tests":[]})"),
        "reject a different CTest schema");
}

void exercise(const fs::path& root, const fs::path& fixture) {
  const auto source = root / "native sources";
  fs::copy(fixture, source, fs::copy_options::recursive);
  BuildProfile profile{root, "cmake build"};
  profile.backend = CMakeProfile{source.filename()};
  const auto& config = std::get<CMakeProfile>(profile.backend);
  const auto directory = root / profile.build_directory;
  check(cmake_source_directory(root, config) == source && !fs::exists(directory),
        "select CMakeLists without configuring");
  check(cmake_source_directory(root, CMakeProfile{".."}).empty(), "reject source outside workspace");
  check(build_project(profile, BuildAction::build).spawn_error == ENODATA,
        "require the matching selected build to be configured");
  expect(build_project(profile, BuildAction::configure), "configure actual Ninja CMake project");
  check(compile_commands_directory(profile) == directory &&
        fs::is_regular_file(directory / "compile_commands.json"), "expose exported compilation database");
  const auto targets = read_cmake_targets(source, directory);
  check(targets && targets->configuration == "Debug" &&
        std::ranges::find(targets->names, "cmake-fixture") != targets->names.end() &&
        std::ranges::find(targets->names, "fixture-data") != targets->names.end(),
        "read live File API targets from the nested project");
  expect(build_project(profile, BuildAction::build), "build actual CMake fixture");
  const auto discovery = build_project(profile, BuildAction::discover);
  expect(discovery, "discover CTest tests");
  const auto tests = read_ctest_names(discovery.output);
  check(tests && *tests == std::vector<std::string>{"fixture.smoke", "fixture.nested"},
        "read both test names from the JSON discovery command");
  const auto tested = build_project(profile, BuildAction::test);
  expect(tested, "run actual CTest suite");
  check(tested.output.find("100% tests passed") != tested.output.npos, "CTest reports passing tests");
  expect(build_project(profile, BuildAction::stage), "stage CMake install");
  const auto started = run_process(root, {(directory / "stage/usr/local/bin/cmake-fixture").string()});
  check(started.ok() && started.output == "CMake fixture\n", "run the installed executable from outside build");

  auto release = profile;
  release.build_directory = "build-cmake-release";
  release.build_type = "release";
  std::get<CMakeProfile>(release.backend).export_compile_commands = false;
  expect(build_project(release, BuildAction::configure), "configure separate Release with database export off");
  check(compile_commands_directory(release).empty() &&
        !fs::exists(root / release.build_directory / "compile_commands.json") &&
        compile_commands_directory(profile) == directory, "preserve separate profile and honor database opt-out");

  auto missing = profile;
  missing.build_directory = "different-build";
  fs::create_directory(root / missing.build_directory);
  fs::create_directory_symlink(directory / ".cmake", root / missing.build_directory / ".cmake");
  check(build_project(missing, BuildAction::configure).spawn_error == EINVAL,
        "avoid writing a File API query through a metadata directory symlink");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 1;
  std::string temp = (fs::temp_directory_path() / "plainroot-ide-cmake.XXXXXX").string();
  if (!mkdtemp(temp.data())) return 1;
  int result = 0;
  try {
    const auto root = fs::canonical(temp);
    parser(root, fs::canonical(argv[2]));
    exercise(root, fs::canonical(argv[1]));
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(temp, ignored);
  return result;
}
