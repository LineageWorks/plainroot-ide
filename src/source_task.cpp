#include "source_task.hpp"

#include <cerrno>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;

bool command_word(std::string_view word) {
  constexpr std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
  constexpr std::string_view rest = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789-.";
  return !word.empty() && letters.contains(word.front()) && word.find_first_not_of(rest) == word.npos;
}

ProcessResult failed(int code) {
  ProcessResult result;
  result.spawn_error = code;
  return result;
}

}  // namespace

bool has_source_task(plainroot_source_language_v1 mode) {
  switch (mode) {
    case PLAINROOT_SOURCE_BASH:
    case PLAINROOT_SOURCE_PYTHON:
    case PLAINROOT_SOURCE_LUA:
    case PLAINROOT_SOURCE_JUST:
    case PLAINROOT_SOURCE_GLSL:
    case PLAINROOT_SOURCE_GETTEXT:
      return true;
    default: return false;
  }
}

ProcessResult run_saved_source_task(const fs::path& root, const fs::path& file,
                                    plainroot_source_language_v1 mode, std::string_view selection,
                                    std::stop_token stop) {
  if (!has_source_task(mode)) return failed(EINVAL);
  std::error_code error;
  const auto canonical = fs::canonical(file, error);
  if (error) return failed(error.value());
  const auto relative = canonical.lexically_relative(root);
  if (relative.empty() || *relative.begin() == ".." || relative == ".") return failed(EACCES);
  if (!fs::is_regular_file(canonical, error)) return failed(error ? error.value() : EINVAL);
  const auto input = canonical.string();
  switch (mode) {
    case PLAINROOT_SOURCE_BASH:
      return run_process(root, {"bash", "--noprofile", "--norc", "-p", "-n", "--", input}, stop);
    case PLAINROOT_SOURCE_LUA:
      return run_process(root, {"luac", "-p", "--", input}, stop);
    case PLAINROOT_SOURCE_PYTHON: {
      if (selection.contains('\0') || (!command_word(selection) && !fs::path(selection).is_absolute()))
        return failed(EINVAL);
      constexpr auto compile = "import sys\n"
                               "with open(sys.argv[1], 'rb') as source:\n"
                               "    compile(source.read(), sys.argv[1], 'exec')\n";
      return run_process(root, {std::string(selection), "-I", "-S", "-c", compile, input}, stop);
    }
    case PLAINROOT_SOURCE_JUST:
      if (!command_word(selection)) return failed(EINVAL);
      return run_process(canonical.parent_path(), {"just", "--justfile", input, "--", std::string(selection)}, stop);
    case PLAINROOT_SOURCE_GLSL:
      return run_process(root, {"glslc", "-o", "/dev/null", input}, stop);
    case PLAINROOT_SOURCE_GETTEXT:
      return run_process(root, {"msgfmt", "--check", "--check-format", "--output-file=/dev/null", "--", input}, stop);
    default: return failed(EINVAL);
  }
}

}  // namespace plainroot::ide
