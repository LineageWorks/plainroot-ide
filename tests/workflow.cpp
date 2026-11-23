#include "project.hpp"

#include <plainroot/editor/document.h>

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

int main() {
  std::string temporary = (fs::temp_directory_path() / "plainroot ide gates-XXXXXX").string();
  if (!mkdtemp(temporary.data())) return 1;
  int result = 0;
  try {
    document_checks(temporary);
    check(!inspect_diff(temporary, fs::path(temporary) / "notes.txt").available,
          "Git diff is unavailable outside a repository");
    git_checks(temporary);
    project_checks(temporary);
    cancellation_checks(temporary);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::error_code ignored;
  fs::remove_all(temporary, ignored);
  return result;
}
