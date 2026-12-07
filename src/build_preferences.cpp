#include "build_preferences.hpp"

#include <plainroot/core/filesystem.hpp>

#include <glib.h>

#include <cstring>
#include <memory>

namespace plainroot::ide {
namespace fs = std::filesystem;
namespace files = plainroot::core::filesystem;
namespace {

constexpr const char* group = "Build";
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

String setting(GKeyFile* file, const char* key) {
  String value(g_key_file_get_string(file, group, key, nullptr), g_free);
  if (value && std::strlen(value.get()) > build_setup_field_limit) value.reset();
  return value;
}

std::optional<bool> setting_bool(GKeyFile* file, const char* key) {
  GError* error = nullptr;
  const bool value = g_key_file_get_boolean(file, group, key, &error);
  if (!error) return value;
  g_error_free(error);
  return std::nullopt;
}

}  // namespace

std::optional<BuildPreferences> load_build_preferences(const fs::path& workspace) {
  const auto path = preferences_path(workspace);
  files::Buffer contents;
  if (path.empty() ||
      files::read_utf8(path.native(), contents, {128 * 1024}) != PLAINROOT_CORE_FS_OK)
    return std::nullopt;
  const KeyFile file(g_key_file_new(), g_key_file_unref);
  if (!g_key_file_load_from_data(file.get(), contents.text().data(), contents.text().size(),
                                 G_KEY_FILE_NONE, nullptr) ||
      g_key_file_get_integer(file.get(), group, "Version", nullptr) != 1)
    return std::nullopt;

  BuildPreferences result;
  const auto compiler = setting(file.get(), "Compiler");
  const auto release = setting_bool(file.get(), "Release");
  const auto backend = setting(file.get(), "System");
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
      const auto value = setting(file.get(), make_keys[i]);
      if (!value) return std::nullopt;
      fields[i] = value.get();
    }
    result.setup = std::move(fields);
  } else if (system == "cmake") {
    const auto source = setting(file.get(), "SourceDirectory");
    const auto database = setting_bool(file.get(), "ExportCompilationDatabase");
    if (!source || !database) return std::nullopt;
    result.setup = CMakeProfile{source.get(), *database};
  } else if (system != "meson") {
    return std::nullopt;
  }
  return result;
}

bool save_build_preferences(const fs::path& workspace, const BuildPreferences& settings) {
  const auto path = preferences_path(workspace);
  if (path.empty() || files::create_directories(path.parent_path().native()) != PLAINROOT_CORE_FS_OK)
    return false;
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
  return data && files::write_utf8(path.native(), {data.get(), size},
      {.flags = PLAINROOT_CORE_FS_WRITE_DURABLE}) == PLAINROOT_CORE_FS_OK;
}

}  // namespace plainroot::ide
