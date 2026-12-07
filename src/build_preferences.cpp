#include "build_preferences.hpp"

#include <plainroot/core/filesystem.hpp>

#include <glib.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace plainroot::ide {
namespace fs = std::filesystem;
namespace files = plainroot::core::filesystem;
namespace {

constexpr const char* local_group = "Build";
constexpr const char* portable_group = "Plainroot IDE Build Profile";
constexpr std::array<const char*, make_field_count> make_keys{
    "Makefile", "WorkingDirectory", "Targets", "TestCommand", "CompilationDatabaseDirectory"};
constexpr std::array compiler_names{"system", "gcc", "clang"};
using String = std::unique_ptr<char, decltype(&g_free)>;
using KeyFile = std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)>;

fs::path preferences_path(const fs::path& workspace) {
  if (!workspace.is_absolute()) return {};
  const auto& bytes = workspace.native();
  const String key(g_compute_checksum_for_data(
      G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(bytes.data()), bytes.size()), g_free);
  return fs::path(g_get_user_config_dir()) / "plainroot" / "ide" / "build-profiles" /
         (std::string(key.get()) + ".ini");
}

String setting(GKeyFile* file, const char* group, const char* key) {
  String value(g_key_file_get_string(file, group, key, nullptr), g_free);
  if (value && std::strlen(value.get()) > build_setup_field_limit) value.reset();
  return value;
}

std::optional<bool> setting_bool(GKeyFile* file, const char* group, const char* key) {
  GError* error = nullptr;
  const bool value = g_key_file_get_boolean(file, group, key, &error);
  if (!error) return value;
  g_error_free(error);
  return std::nullopt;
}

std::optional<BuildPreferences> read_settings(const fs::path& path, const char* group) {
  files::Buffer contents;
  if (path.empty() ||
      files::read_utf8(path.native(), contents, {128 * 1024}) != PLAINROOT_CORE_FS_OK ||
      contents.text().find('\0') != std::string_view::npos)
    return std::nullopt;
  const KeyFile file(g_key_file_new(), g_key_file_unref);
  if (!g_key_file_load_from_data(file.get(), contents.text().data(), contents.text().size(),
                                 G_KEY_FILE_NONE, nullptr) ||
      g_key_file_get_integer(file.get(), group, "Version", nullptr) != 1)
    return std::nullopt;

  BuildPreferences result;
  const auto compiler = setting(file.get(), group, "Compiler");
  const auto release = setting_bool(file.get(), group, "Release");
  const auto backend = setting(file.get(), group, "System");
  if (!compiler || !release || !backend) return std::nullopt;
  const auto compiler_name = std::string_view(compiler.get());
  if (compiler_name == compiler_names[1]) result.compiler = Compiler::gcc;
  else if (compiler_name == compiler_names[2]) result.compiler = Compiler::clang;
  else if (compiler_name != compiler_names[0]) return std::nullopt;
  result.release = *release;

  const auto system = std::string_view(backend.get());
  if (system == "make") {
    MakeSetupFields fields;
    for (size_t i = 0; i < fields.size(); ++i) {
      const auto value = setting(file.get(), group, make_keys[i]);
      if (!value) return std::nullopt;
      fields[i] = value.get();
    }
    result.setup = std::move(fields);
  } else if (system == "cmake") {
    const auto source = setting(file.get(), group, "SourceDirectory");
    const auto database = setting_bool(file.get(), group, "ExportCompilationDatabase");
    if (!source || !database) return std::nullopt;
    result.setup = CMakeProfile{source.get(), *database};
  } else if (system != "meson") {
    return std::nullopt;
  }
  return result;
}

files::Result write_settings(const fs::path& path, const char* group, const BuildPreferences& settings,
                             uint32_t flags) {
  const KeyFile file(g_key_file_new(), g_key_file_unref);
  g_key_file_set_integer(file.get(), group, "Version", 1);
  g_key_file_set_string(file.get(), group, "Compiler", compiler_names[static_cast<size_t>(settings.compiler)]);
  g_key_file_set_boolean(file.get(), group, "Release", settings.release);
  if (const auto* make = std::get_if<MakeSetupFields>(&settings.setup)) {
    g_key_file_set_string(file.get(), group, "System", "make");
    for (size_t i = 0; i < make->size(); ++i)
      g_key_file_set_string(file.get(), group, make_keys[i], (*make)[i].c_str());
  } else if (const auto* cmake = std::get_if<CMakeProfile>(&settings.setup)) {
    g_key_file_set_string(file.get(), group, "System", "cmake");
    g_key_file_set_string(file.get(), group, "SourceDirectory", cmake->source_directory.c_str());
    g_key_file_set_boolean(file.get(), group, "ExportCompilationDatabase", cmake->export_compile_commands);
  } else {
    g_key_file_set_string(file.get(), group, "System", "meson");
  }
  gsize size = 0;
  const String data(g_key_file_to_data(file.get(), &size, nullptr), g_free);
  if (!data) return PLAINROOT_CORE_FS_IO_ERROR;
  return files::write_utf8(path.native(), {data.get(), size}, {.flags = flags});
}

std::optional<fs::path> relative_profile_path(const fs::path& workspace, const fs::path& path, bool importing) {
  if (path.empty() ||
      (importing && (path.has_root_path() || std::ranges::find(path, fs::path("..")) != path.end())))
    return std::nullopt;
  std::error_code error;
  const auto resolved = fs::weakly_canonical(workspace / path, error);
  if (error) return std::nullopt;
  auto relative = resolved.lexically_relative(workspace);
  const auto& name = relative.native();
  if (name.empty() || *relative.begin() == ".." || name.size() > build_setup_field_limit ||
      name.find_first_of("\r\n") != std::string::npos ||
      !g_utf8_validate(name.data(), name.size(), nullptr))
    return std::nullopt;
  return relative;
}

bool prepare_portable_paths(const fs::path& workspace, BuildPreferences& settings, bool importing) {
  if (!workspace.is_absolute()) return false;
  if (auto* make = std::get_if<MakeSetupFields>(&settings.setup)) {
    for (const auto field : {makefile, directory, compile_directory}) {
      if (field == compile_directory && (*make)[field].empty()) continue;
      const auto relative = relative_profile_path(workspace, (*make)[field], importing);
      if (!relative) return false;
      (*make)[field] = relative->native();
    }
    const auto command = parse_task_arguments((*make)[tests]);
    if (!command) return false;
    if (!command->empty() && command->front().find('/') != std::string::npos) {
      const fs::path executable(command->front());
      if (executable.is_absolute() || !relative_profile_path(workspace, (*make)[directory] / executable, false))
        return false;
    }
  } else if (auto* cmake = std::get_if<CMakeProfile>(&settings.setup)) {
    const auto relative = relative_profile_path(workspace, cmake->source_directory, importing);
    if (!relative) return false;
    cmake->source_directory = *relative;
  }
  return true;
}

}  // namespace

std::optional<BuildPreferences> load_build_preferences(const fs::path& workspace) {
  return read_settings(preferences_path(workspace), local_group);
}

bool save_build_preferences(const fs::path& workspace, const BuildPreferences& settings) {
  const auto path = preferences_path(workspace);
  return !path.empty() &&
      files::create_directories(path.parent_path().native()) == PLAINROOT_CORE_FS_OK &&
      write_settings(path, local_group, settings, PLAINROOT_CORE_FS_WRITE_DURABLE) == PLAINROOT_CORE_FS_OK;
}

std::optional<BuildPreferences> read_portable_build_profile(const fs::path& path, const fs::path& workspace) {
  auto settings = read_settings(path, portable_group);
  if (!settings || !prepare_portable_paths(workspace, *settings, true)) return std::nullopt;
  return settings;
}

BuildProfileExport write_portable_build_profile(const fs::path& path, const fs::path& workspace,
                                                BuildPreferences settings) {
  if (!prepare_portable_paths(workspace, settings, false)) return BuildProfileExport::invalid;
  switch (write_settings(path, portable_group, settings,
                         PLAINROOT_CORE_FS_WRITE_DURABLE | PLAINROOT_CORE_FS_WRITE_NO_REPLACE)) {
    case PLAINROOT_CORE_FS_OK: return BuildProfileExport::saved;
    case PLAINROOT_CORE_FS_ALREADY_EXISTS: return BuildProfileExport::exists;
    default: return BuildProfileExport::failed;
  }
}

}  // namespace plainroot::ide
