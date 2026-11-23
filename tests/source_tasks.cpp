#include "source_task.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using plainroot::ide::run_saved_source_task;

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void write(const fs::path& path, std::string_view content) {
  std::ofstream file(path, std::ios::binary);
  file << content;
  file.close();
  check(static_cast<bool>(file), "write fixture");
}

struct Scratch {
  Scratch() {
    char pattern[] = "/tmp/plainroot-ide-source.XXXXXX";
    const char* created = mkdtemp(pattern);
    if (!created) throw std::runtime_error("create temporary directory");
    path = created;
  }
  ~Scratch() {
    std::error_code error;
    fs::remove_all(path, error);
  }
  fs::path path;
};

}  // namespace

int main(int argc, char** argv) {
  try {
    check(argc == 3, "supply a tool and a Python interpreter");
    Scratch scratch;
    const auto root = scratch.path / "workspace space";
    fs::create_directory(root);
    const std::string_view tool = argv[1];
    if (tool == "bash") {
      const auto file = root / "stage space.sh";
      const auto startup = root / "startup";
      write(startup, "touch unwanted\n");
      check(setenv("BASH_ENV", startup.c_str(), 1) == 0, "set Bash startup fixture");
      write(file, "touch unintended\nif [[ -d \"${PWD}\" ]]; then\n  cat <<'EOF'\ncafé\nEOF\nfi\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_BASH, {}).ok(), "Bash accepts a saved script");
      check(!fs::exists(root / "unintended") && !fs::exists(root / "unwanted"), "Bash parses only");
      write(file, "if true; then\n");
      check(!run_saved_source_task(root, file, PLAINROOT_SOURCE_BASH, {}).ok(), "Bash rejects an unfinished block");
    } else if (tool == "python") {
      const auto file = root / "generate.py";
      write(file, "@fixture\ndef emit():\n    return \"\"\"multiline\ncafé\"\"\"\nraise RuntimeError()\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_PYTHON, argv[2]).ok(),
            "selected Python interpreter parses without running the document");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_PYTHON, "/no-such-python").spawn_error != 0,
            "missing interpreter reports a spawn error");
      write(file, "def broken(\n");
      const auto rejected = run_saved_source_task(root, file, PLAINROOT_SOURCE_PYTHON, argv[2]);
      check(!rejected.ok() && rejected.output.contains("SyntaxError"), "Python supplies a syntax diagnostic");
    } else if (tool == "lua") {
      const auto file = root / "clock.lua";
      write(file, "error('compile only')\nreturn {label = 'ساعة', interval = 60}\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_LUA, {}).ok(), "Lua parses without execution");
      write(file, "return {label = }\n");
      check(!run_saved_source_task(root, file, PLAINROOT_SOURCE_LUA, {}).ok(), "Lua rejects an invalid table");
    } else if (tool == "just") {
      const auto file = root / "Justfile";
      write(file, "default:\n    touch unintended\n\nselected:\n    touch selected\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_JUST, "--list").spawn_error != 0,
            "a recipe selection is a recipe name");
      check(!fs::exists(root / "selected") && !fs::exists(root / "unintended"), "a bad selection starts no recipe");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_JUST, "selected").ok() &&
            fs::exists(root / "selected") && !fs::exists(root / "unintended"), "execute only the selected recipe");
    } else if (tool == "glslc") {
      const auto file = root / "image.vert";
      write(file, "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_GLSL, {}).ok(), "compile a Vulkan vertex fixture");
      check(!fs::exists(root / "image.vert.spv"), "shader check leaves the workspace free of compiler output");
      write(file, "#version 450\nvoid main() { gl_Position = unresolved; }\n");
      const auto rejected = run_saved_source_task(root, file, PLAINROOT_SOURCE_GLSL, {});
      check(!rejected.ok() && rejected.output.contains("image.vert:2:"), "shader compiler reports the source line");
    } else if (tool == "msgfmt") {
      const auto file = root / "de.po";
      write(file, "msgid \"\"\nmsgstr \"\"\n"
                  "\"Content-Type: text/plain; charset=UTF-8\\n\"\n"
                  "\"Language: de\\n\"\n\n"
                  "msgid \"Clock\"\nmsgstr \"Uhr\"\n");
      check(run_saved_source_task(root, file, PLAINROOT_SOURCE_GETTEXT, {}).ok(), "validate a gettext catalog");
      write(file, "msgid \"Clock\"\n");
      check(!run_saved_source_task(root, file, PLAINROOT_SOURCE_GETTEXT, {}).ok(), "reject an incomplete catalog");
    } else throw std::runtime_error("unknown test tool");

    const auto outside = scratch.path / "outside.sh";
    write(outside, "true\n");
    const auto link = root / "linked.sh";
    fs::create_symlink(outside, link);
    check(run_saved_source_task(root, link, PLAINROOT_SOURCE_BASH, {}).spawn_error != 0,
          "refuse files resolved outside the workspace");
    const auto file = root / "check.sh";
    write(file, "true\n");
    std::stop_source cancel;
    cancel.request_stop();
    check(run_saved_source_task(root, file, PLAINROOT_SOURCE_BASH, {}, cancel.get_token()).canceled,
          "a canceled operation spawns no child");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
