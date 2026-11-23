#include "project.hpp"

#include <plainroot/editor/document.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using namespace plainroot::ide;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void write(const fs::path& path, std::string_view content) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(content.data(), content.size());
  file.flush();
  check(file.good(), "write fixture");
}

std::string bytes(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

void expect(ProcessResult result, const char* message) {
  if (!result.ok()) std::cerr << result.exit_code << " / " << result.spawn_error << '\n' << result.output;
  check(result.ok(), message);
}

void document_checks(const fs::path& root) {
  const auto path = root / "notes.txt";
  const std::string original = "\xef\xbb\xbf" "one é\r\ntwo\r\n";
  write(path, original);
  auto document = std::unique_ptr<plainroot_editor_document, decltype(&plainroot_editor_document_release_v1)>(
      plainroot_editor_document_create_v1(), plainroot_editor_document_release_v1);
  check(plainroot_editor_document_open_v1(document.get(), path.c_str(), 1) == PLAINROOT_CORE_FS_TOO_LARGE,
        "bound the ordinary document read");
  check(plainroot_editor_document_open_v1(document.get(), path.c_str(), 4096) == PLAINROOT_CORE_FS_OK, "open document");
  size_t size = 0;
  const char* text = plainroot_editor_document_text_v1(document.get(), &size);
  check(std::string_view(text, size) == "one é\ntwo\n", "decode BOM and CRLF");
  const std::string updated = "two é\ntwo\n";
  check(plainroot_editor_document_edit_v1(document.get(), updated.data(), updated.size(), 0, 0), "edit UTF-8");
  size_t anchor = 0, cursor = 0;
  check(plainroot_editor_document_history_v1(document.get(), 0, &anchor, &cursor), "undo");
  check(!plainroot_editor_document_dirty_v1(document.get()), "undo returns to saved content");
  check(plainroot_editor_document_history_v1(document.get(), 1, &anchor, &cursor), "redo");
  check(plainroot_editor_document_save_v1(document.get()) == PLAINROOT_CORE_FS_OK, "save");
  check(bytes(path) == "\xef\xbb\xbf" "two é\r\ntwo\r\n", "save preserves BOM and CRLF");
  check(plainroot_editor_document_edit_v1(document.get(), "draft", 5, 5, 5), "edit again");
  write(path, "external\n");
  check(plainroot_editor_document_save_v1(document.get()) == PLAINROOT_CORE_FS_BUSY, "detect competing write");
  check(bytes(path) == "external\n" && plainroot_editor_document_dirty_v1(document.get()),
        "preserve external file and dirty buffer");
  fs::remove(path);
  fs::create_directory(path);
  check(plainroot_editor_document_save_v1(document.get()) != PLAINROOT_CORE_FS_OK &&
        plainroot_editor_document_dirty_v1(document.get()), "failed save retains buffer");
  fs::remove(path);
}

void git_checks(const fs::path& root) {
  expect(run_process(root, {"git", "init", "-q"}), "initialize temporary Git repository");
  const auto path = root / "-notes.txt";
  write(path, "old\n");
  expect(run_process(root, {"git", "add", "--", "-notes.txt"}), "stage fixture");
  write(path, "new\n");
  const auto diff = inspect_diff(root, path);
  check(diff.available && diff.status.starts_with("AM ") &&
        diff.unstaged.find("+new") != std::string::npos &&
        diff.staged.find("+old") != std::string::npos,
        "read separate staged and unstaged diffs");
}

void project_checks(const fs::path& root) {
  check(!plan_project({"../escape", Language::c, TargetKind::executable}), "reject invalid name");
  int id = 0;
  for (auto language : {Language::c, Language::cpp}) {
    for (auto kind : {TargetKind::executable, TargetKind::shared_library, TargetKind::static_library}) {
      const ProjectSpec spec{"sample-" + std::to_string(++id), language, kind};
      const auto files = plan_project(spec);
      check(files.has_value(), "plan project");
      check(!generate_project(root, spec.name, *files), "generate project");
      const BuildProfile profile{root / spec.name};
      const auto source = profile.root / (language == Language::c ? "src/sample.c" : "src/sample.cpp");
      const auto original = bytes(source);
      check(generate_project(root, spec.name, *files) == std::errc::file_exists &&
            bytes(source) == original, "reject project collision without touching source");
      expect(build_project(profile, BuildAction::configure), "configure with Meson and Ninja");
      check(fs::exists(profile.root / "build/compile_commands.json"), "compilation database emitted");
      if (id == 1) {
        write(source, original + "\nthis is not C\n");
        const auto result = build_project(profile, BuildAction::build);
        auto diagnostic = first_diagnostic(result.output, profile);
        if (!diagnostic) std::cerr << result.output;
        check(!result.ok() && diagnostic && diagnostic->path == source && diagnostic->line != 0,
              "resolve compiler error to source");
        write(source, original);
      }
      expect(build_project(profile, BuildAction::build), "build after configure");
      if (id == 1) {
        const BuildProfile release{profile.root, "build-release", "meson", "release"};
        expect(build_project(release, BuildAction::configure), "configure a second build profile");
        check(fs::is_regular_file(release.root / "build-release/compile_commands.json") &&
              fs::is_regular_file(profile.root / "build/compile_commands.json"), "keep both build profiles");
        if (run_process(root, {"clang", "--version"}).ok()) {
          const BuildProfile clang{profile.root, "build-clang", "meson", "debug", Compiler::clang};
          expect(build_project(clang, BuildAction::configure), "configure an explicit Clang build");
          check(bytes(clang.root / "build-clang/compile_commands.json").find("clang") != std::string::npos,
                "selected compiler appears in its compilation database");
        }
      }
      expect(build_project(profile, BuildAction::test), "test generated project");
      const auto run = build_project(profile, BuildAction::run);
      check(run.ok() && (kind != TargetKind::executable || run.output == "42\n"), "run generated executable");
      expect(build_project(profile, BuildAction::stage), "stage generated project");
      if (kind == TargetKind::executable) {
        fs::path installed;
        for (const auto& entry : fs::recursive_directory_iterator(profile.root / "build/stage")) {
          if (entry.is_regular_file() && entry.path().filename() == spec.name) installed = entry.path();
        }
        check(!installed.empty(), "locate the staged executable");
        auto launched = run_process(root, {installed.string()});
        check(launched.ok() && launched.output == "42\n", "run the staged executable independently");
        continue;
      }
      const auto suffix = language == Language::c ? ".c" : ".cpp";
      const auto header = language == Language::c ? "sample.h" : "sample.hpp";
      fs::path library, include;
      for (const auto& entry : fs::recursive_directory_iterator(profile.root / "build/stage")) {
        const std::string filename = entry.path().filename().string();
        if (filename == header) include = entry.path().parent_path();
        if (filename == "lib" + spec.name + (kind == TargetKind::shared_library ? ".so" : ".a"))
          library = entry.path();
      }
      check(!library.empty() && !include.empty(), "generated library installs its public interface");
      const auto consumer = root / ("external" + std::string(suffix));
      write(consumer, "#include \"" + std::string(header) + "\"\nint main(void) { return sample_answer() != 42; }\n");
      const auto executable = root / "external-consumer";
      expect(run_process(root, {language == Language::c ? "cc" : "c++",
                               "-I" + include.string(), consumer.string(), library.string(),
                               "-Wl,-rpath," + library.parent_path().string(),
                               "-o", executable.string()}), "link staged library from external source");
      expect(run_process(root, {executable.string()}), "run external consumer");
    }
  }
}

void sdk_app_checks(const fs::path& root) {
  const ProjectSpec spec{"sdk-greeting", Language::cpp, TargetKind::plainroot_app,
                         "Greeting \"Lab\" \\ Demo", "com.example.Greeting_Lab"};
  auto invalid = spec;
  invalid.identity = "org..greeting";
  check(!plan_project(invalid), "reject an invalid application ID");
  invalid = spec;
  invalid.display_name = "Heading\nExec=invalid";
  check(!plan_project(invalid), "reject a multi-line display name");
  invalid = spec;
  invalid.language = Language::c;
  check(!plan_project(invalid), "reject a C SDK application");
  const auto files = plan_project(spec);
  check(files.has_value(), "preview the native application template");
  check(!generate_project(root, spec.name, *files), "generate the native application");
  const BuildProfile profile{root / spec.name};
  const auto empty_packages = root / "empty-pkgconfig";
  fs::create_directory(empty_packages);
  const auto source = profile.root / "src/main.cpp";
  const auto source_bytes = bytes(source);
  check(!source_bytes.empty(), "generated source exists");
  check(fs::is_regular_file(profile.root / "po" / (spec.name + ".pot")),
        "match the gettext template to the application domain");
  const auto missing = run_process(profile.root, {"env", "-u", "PKG_CONFIG_PATH",
      "PKG_CONFIG_LIBDIR=" + empty_packages.string(), "meson", "setup", "--backend=ninja",
      (profile.root / profile.build_directory).string(), profile.root.string()});
  check(!missing.ok() && missing.output.find("plainroot-toolkit") != std::string::npos &&
        bytes(source) == source_bytes, "report missing SDK and preserve the generated source");
  expect(build_project(profile, BuildAction::configure), "retry configure with the SDK available");
  expect(build_project(profile, BuildAction::build), "build the generated application");
  expect(build_project(profile, BuildAction::test), "exercise the generated keyboard action");
  expect(build_project(profile, BuildAction::stage), "stage the generated application");

  const auto prefix = profile.root / "build/stage/usr/local";
  const auto desktop = prefix / "share/applications" / (spec.identity + ".desktop");
  const auto launcher = bytes(desktop);
  check(launcher.find("Name=Greeting \"Lab\" \\\\ Demo\n") != std::string::npos &&
        launcher.find("Exec=" + spec.name + "\n") != std::string::npos,
        "match the staged desktop entry to the generated program");
  const auto catalog_root = prefix / "share/locale";
  for (const auto language : {"de", "ru", "ar", "he"})
    check(fs::is_regular_file(catalog_root / language / "LC_MESSAGES" / (spec.name + ".mo")),
          "install every generated message catalog");

  const std::array locales{
      std::pair{"C.utf8", "Hello from Plainroot!"},
      std::pair{"de_DE.utf8", "Hallo von Plainroot!"},
      std::pair{"ru_RU.utf8", "Привет от Plainroot!"},
      std::pair{"ar_SA.utf8", "مرحبًا من Plainroot!"},
      std::pair{"he_IL.utf8", "שלום מ־Plainroot!"},
  };
  const auto available = run_process(root, {"locale", "-a"});
  const auto executable = prefix / "bin" / spec.name;
  const auto empty_cwd = root / "staged-launch";
  fs::create_directory(empty_cwd);
  for (const auto& [locale, greeting] : locales) {
    if (locale != locales.front().first && available.output.find(locale) == std::string::npos) {
      std::cout << "Locale unavailable: " << locale << '\n';
      continue;
    }
    const auto launched = run_process(empty_cwd, {"env", "-u", "LANGUAGE", "LC_ALL=" + std::string(locale),
        "PLAINROOT_I18N_LOCALE_DIR=" + catalog_root.string(), executable.string(), "--test-view"});
    expect(launched, "launch the staged keyboard action outside the project directory");
    check(launched.output == std::string(greeting) + "\n", "verify the resolved greeting catalog");
  }
}

void sdk_widget_checks(const fs::path& root, const char* host) {
  const ProjectSpec spec{"sdk-clock", Language::lua, TargetKind::plainroot_widget,
                         {}, "com.example.ClockFixture"};
  auto invalid = spec;
  invalid.identity = "com.example/../clock";
  check(!plan_project(invalid), "reject a package ID containing a path");
  invalid = spec;
  invalid.language = Language::cpp;
  check(!plan_project(invalid), "reject a compiled widget package");
  const auto files = plan_project(spec);
  check(files.has_value(), "preview the Lua widget package");
  check(!generate_project(root, spec.name, *files), "generate the Lua widget package");
  const BuildProfile profile{root / spec.name};
  expect(build_project(profile, BuildAction::configure), "configure the widget package");
  expect(build_project(profile, BuildAction::test), "validate the source package");
  expect(build_project(profile, BuildAction::stage), "stage the generated package");

  const auto data = profile.root / "build/stage/usr/local/share";
  const auto layout = data / "plainroot-plugins/examples" / spec.identity / "layout.json";
  const auto manifest = data / "plainroot-plugins/packages" / spec.identity / "plugin.lua";
  const auto original_manifest = bytes(manifest);
  check(!original_manifest.empty() && fs::is_regular_file(layout), "stage the manifest and example layout");
  const auto isolated_data = root / "user-data";
  const auto validate = [&] {
    return run_process(root, {"env", "XDG_DATA_HOME=" + isolated_data.string(),
        "XDG_DATA_DIRS=" + data.string(), host, "--config", layout.string(), "--check"});
  };
  const auto loaded = validate();
  expect(loaded, "load the staged clock package from its installed example");
  check(loaded.output.starts_with(spec.name + " "), "select the generated desktop instance");

  write(manifest, "return { api_version = 2 }\n");
  const auto malformed = validate();
  check(!malformed.ok() && malformed.output.find("invalid plugin manifest") != std::string::npos,
        "reject the malformed staged manifest");
  auto unknown_service = original_manifest;
  const auto registration = unknown_service.find("service = \"clock\"");
  check(registration != std::string::npos, "locate the generated service reference");
  unknown_service.replace(registration, std::string_view("service = \"clock\"").size(), "service = \"absent\"");
  write(manifest, unknown_service);
  const auto unresolved = validate();
  check(!unresolved.ok() && unresolved.output.find("unknown plugin service") != std::string::npos,
        "reject the unresolved staged service");
}

void cancellation_checks(const fs::path& root) {
  ProcessResult result;
  std::jthread running([&](std::stop_token stop) {
    result = run_process(root, {"sh", "-c",
        "sleep 60 & printf 'running\\n'; printf '%s' \"$!\" > child.pid; wait"}, stop);
  });
  for (int i = 0; i < 200 && !fs::exists(root / "child.pid"); ++i)
    std::this_thread::sleep_for(10ms);
  running.request_stop();
  running.join();
  const auto pid = bytes(root / "child.pid");
  check(!pid.empty() && result.canceled && !result.ok() &&
        result.output.find("running") != std::string::npos, "cancel a running job with output and a child");
  const auto child_status = bytes(fs::path("/proc") / pid / "status");
  check(child_status.empty() || child_status.find("State:\tZ") != std::string::npos,
        "cancel the descendant as well as its parent");
  expect(build_project(BuildProfile{root / "sample-1"}, BuildAction::build),
         "rebuild immediately after cancellation");
}

}  // namespace

int main(int argc, char** argv) {
  const bool sdk_app = argc == 2 && std::string_view(argv[1]) == "--sdk-app";
  std::string temporary = (fs::temp_directory_path() / "plainroot ide gates-XXXXXX").string();
  if (!mkdtemp(temporary.data())) return 1;
  int result = 0;
  try {
    if (argc == 3 && std::string_view(argv[1]) == "--sdk-widget") {
      sdk_widget_checks(temporary, argv[2]);
    } else if (sdk_app) {
      sdk_app_checks(temporary);
    } else {
      document_checks(temporary);
      check(!inspect_diff(temporary, fs::path(temporary) / "notes.txt").available,
            "Git diff is unavailable outside a repository");
      git_checks(temporary);
      project_checks(temporary);
      cancellation_checks(temporary);
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(temporary, ignored);
  return result;
}
