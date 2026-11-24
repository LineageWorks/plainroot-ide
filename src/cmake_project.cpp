#include "cmake_project.hpp"
#include "project.hpp"

#include <plainroot/core/filesystem.hpp>

#include <jansson.h>

#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <unistd.h>

namespace plainroot::ide {
namespace fs = std::filesystem;
namespace {

constexpr auto metadata = ".cmake/api/v1";
constexpr auto client = "client-plainroot-ide";
constexpr auto query_name = "codemodel-v2";
constexpr auto generator_name = "Ninja";
constexpr auto json_limit = 4 * 1024 * 1024;
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;

bool within(const fs::path& path, const fs::path& parent) {
  const auto relative = path.lexically_relative(parent);
  return !relative.empty() && *relative.begin() != "..";
}

bool regular_below(const fs::path& path, const fs::path& parent) {
  std::error_code error;
  const auto resolved = fs::canonical(path, error);
  return !error && within(resolved, parent) && fs::is_regular_file(resolved, error);
}

Json parse_json(std::string_view text) {
  return Json(json_loadb(text.data(), text.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
}

std::string_view string_at(const json_t* object, const char* key) {
  const auto* value = json_object_get(object, key);
  const char* text = json_string_value(value);
  return text ? std::string_view{text, json_string_length(value)} : std::string_view{};
}

bool has_version(const json_t* object, std::string_view kind, int major) {
  const auto* version = json_object_get(object, "version");
  return string_at(object, "kind") == kind &&
      json_integer_value(json_object_get(version, "major")) == major;
}

Json read_reply(const fs::path& directory, std::string_view name) {
  const fs::path relative(name);
  if (relative.has_parent_path() || !name.ends_with(".json") || name.find('\0') != name.npos)
    return Json(nullptr, json_decref);
  const auto file = directory / relative;
  plainroot::core::filesystem::Buffer bytes;
  if (!regular_below(file, directory) ||
      plainroot::core::filesystem::read_utf8(file.string(), bytes, {.maximum_bytes = json_limit}) !=
          PLAINROOT_CORE_FS_OK)
    return Json(nullptr, json_decref);
  return parse_json(bytes.text());
}

std::string current_index(const fs::path& directory) {
  std::error_code error;
  std::string index, last_failure;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    const auto name = it->path().filename().string();
    if (!name.ends_with(".json")) continue;
    if (name.starts_with("index-") && name > index) index = name;
    if (name.starts_with("error-") && name > last_failure) last_failure = name;
  }
  if (error || (!last_failure.empty() && !index.empty() &&
                last_failure.substr(6) >= index.substr(6))) return {};
  return index;
}

std::optional<std::vector<std::string>> read_names(const json_t* array) {
  if (!json_is_array(array)) return std::nullopt;
  std::vector<std::string> names;
  size_t i;
  json_t* entry;
  json_array_foreach(array, i, entry) {
    const auto name = string_at(entry, "name");
    if (name.empty()) return std::nullopt;
    names.emplace_back(name);
  }
  return names;
}

int prepare_query(const fs::path& build) {
  const auto directory = build / metadata / "query" / client;
  std::error_code error;
  if (fs::weakly_canonical(directory, error) != directory)
    return error ? error.value() : EINVAL;
  fs::create_directories(directory, error);
  if (error) return error.value();
  const auto query = directory / query_name;
  const int fd = open(query.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd >= 0) {
    close(fd);
    return 0;
  }
  const auto failure = errno;
  if (failure == EEXIST && fs::symlink_status(query, error).type() == fs::file_type::regular)
    return 0;
  return failure;
}

std::string_view configuration(const BuildProfile& profile) {
  return profile.build_type == "release" ? "Release" : "Debug";
}

ProcessResult failure(int code) {
  ProcessResult result;
  result.spawn_error = code;
  return result;
}

}  // namespace

fs::path cmake_source_directory(const fs::path& root, const CMakeProfile& profile) {
  if (root.empty() || profile.source_directory.empty() ||
      profile.source_directory.native().find('\0') != std::string::npos) return {};
  std::error_code error;
  auto directory = fs::canonical(root / profile.source_directory, error);
  if (error || !within(directory, root) || !regular_below(directory / "CMakeLists.txt", root)) return {};
  return directory;
}

std::optional<CMakeTargets> read_cmake_targets(const fs::path& source, const fs::path& build) {
  if (source.empty() || build.empty()) return std::nullopt;
  const auto reply = build / metadata / "reply";
  std::error_code error;
  if (fs::canonical(reply, error) != reply || error) return std::nullopt;
  const auto index = read_reply(reply, current_index(reply));
  const auto* generator = json_object_get(json_object_get(index.get(), "cmake"), "generator");
  if (string_at(generator, "name") != generator_name ||
      !json_is_false(json_object_get(generator, "multiConfig"))) return std::nullopt;
  const auto* object = json_object_get(json_object_get(json_object_get(index.get(), "reply"), client),
                                       query_name);
  if (!has_version(object, "codemodel", 2)) return std::nullopt;
  const auto model = read_reply(reply, string_at(object, "jsonFile"));
  if (!has_version(model.get(), "codemodel", 2)) return std::nullopt;
  const auto* paths = json_object_get(model.get(), "paths");
  if (fs::path(string_at(paths, "source")) != source || fs::path(string_at(paths, "build")) != build)
    return std::nullopt;
  const auto* configurations = json_object_get(model.get(), "configurations");
  if (json_array_size(configurations) != 1) return std::nullopt;
  const auto* selected = json_array_get(configurations, 0);
  auto targets = read_names(json_object_get(selected, "targets"));
  if (!targets) return std::nullopt;
  return CMakeTargets{std::string(string_at(selected, "name")), std::move(*targets)};
}

std::optional<std::vector<std::string>> read_ctest_names(std::string_view output) {
  const auto document = parse_json(output);
  if (!has_version(document.get(), "ctestInfo", 1)) return std::nullopt;
  return read_names(json_object_get(document.get(), "tests"));
}

fs::path cmake_compile_commands_directory(const BuildProfile& profile, const CMakeProfile& config) {
  const auto build = project_build_directory(profile);
  if (!config.export_compile_commands || build.empty() ||
      !regular_below(build / "compile_commands.json", build)) return {};
  const auto targets = read_cmake_targets(cmake_source_directory(profile.root, config), build);
  return targets && targets->configuration == configuration(profile) ? build : fs::path{};
}

ProcessResult build_cmake_project(const BuildProfile& profile, const CMakeProfile& config,
                                  BuildAction action, std::stop_token stop) {
  if (stop.stop_requested()) return ProcessResult{.canceled = true, .output = {}};
  const auto source = cmake_source_directory(profile.root, config);
  const auto build = project_build_directory(profile);
  if (source.empty() || build.empty() || source == build) return failure(EINVAL);
  if (action == BuildAction::configure) {
    if (const auto error = prepare_query(build)) return failure(error);
    std::vector<std::string> command{"cmake", "-S", source.string(), "-B", build.string(),
        "-G", generator_name, "-DCMAKE_BUILD_TYPE=" + std::string(configuration(profile)),
        config.export_compile_commands ? "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"
                                       : "-DCMAKE_EXPORT_COMPILE_COMMANDS=OFF"};
    if (profile.compiler == Compiler::gcc)
      command.insert(command.end(), {"-DCMAKE_C_COMPILER=gcc", "-DCMAKE_CXX_COMPILER=g++"});
    if (profile.compiler == Compiler::clang)
      command.insert(command.end(), {"-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++"});
    auto result = run_process(profile.root, command, stop);
    if (result.ok() && !read_cmake_targets(source, build)) result.spawn_error = EPROTO;
    return result;
  }
  const auto targets = read_cmake_targets(source, build);
  if (!targets || targets->configuration != configuration(profile)) return failure(ENODATA);
  std::vector<std::string> command;
  switch (action) {
    case BuildAction::build: command = {"cmake", "--build", build.string()}; break;
    case BuildAction::test: command = {"ctest", "--test-dir", build.string(), "--output-on-failure"}; break;
    case BuildAction::discover: command = {"ctest", "--test-dir", build.string(), "--show-only=json-v1"}; break;
    case BuildAction::stage: {
      std::error_code error;
      const auto stage = fs::weakly_canonical(build / "stage", error);
      if (error || stage == build || !within(stage, build)) return failure(EINVAL);
      command = {"env", "DESTDIR=" + stage.string(), "cmake", "--install", build.string()};
      break;
    }
    default: return failure(ENOTSUP);
  }
  return run_process(profile.root, command, stop);
}

}  // namespace plainroot::ide
