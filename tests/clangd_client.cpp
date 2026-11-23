#include "clangd_client.hpp"
#include "process.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

using namespace plainroot::ide;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void expect(LspStatus actual, LspStatus expected, const char* message) {
  if (actual != expected) {
    std::cerr << message << " status " << static_cast<int>(actual) << '\n';
    throw std::runtime_error(message);
  }
}

struct TemporaryDirectory {
  fs::path path;
  TemporaryDirectory() {
    char name[] = "/tmp/plainroot-lsp.XXXXXX";
    const auto* directory = mkdtemp(name);
    check(directory != nullptr, "create language fixture directory");
    path = directory;
  }
  ~TemporaryDirectory() {
    std::error_code error;
    fs::remove_all(path, error);
  }
};

void put(const fs::path& path, std::string_view contents) {
  std::ofstream file(path);
  file << contents;
  check(static_cast<bool>(file), "write fixture file");
}

void test_positions() {
  constexpr std::string_view text = "aé😀!\r\nф\n";
  check(to_lsp_position(text, 7, PositionEncoding::utf8) == LspPosition{0, 7}, "UTF-8 byte position");
  check(to_lsp_position(text, 7, PositionEncoding::utf16) == LspPosition{0, 4}, "UTF-16 surrogate pair");
  check(from_lsp_position(text, {0, 4}, PositionEncoding::utf16) == 7, "UTF-16 back to byte offset");
  check(!from_lsp_position(text, {0, 3}, PositionEncoding::utf16), "reject a split surrogate pair");
  check(!to_lsp_position(text, 4, PositionEncoding::utf8), "reject a split UTF-8 code point");
  check(from_lsp_position(text, {1, 1}, PositionEncoding::utf16) == 12, "translate after CRLF");
  check(!to_lsp_position(text, 9, PositionEncoding::utf8), "reject a split CRLF");
  check(to_lsp_position("a\ré", 4, PositionEncoding::utf16) == LspPosition{1, 1} &&
        from_lsp_position("a\ré", {1, 1}, PositionEncoding::utf16) == 4,
        "translate after a standalone carriage return");
}

void test_peer(const fs::path& peer) {
  TemporaryDirectory fixture;
  const auto root = fixture.path;
  const auto file = root / "source #.cpp";
  put(root / "compile_commands.json", "[]");
  put(file, "😀x");
  ClangdClient client;
  std::vector<ClangdDiagnostic> diagnostics;
  std::vector<ClangdCompletion> labels;
  for (const auto [mode, expected] : std::array{
       std::pair{"malformed", LspStatus::protocol_error},
       std::pair{"exit", LspStatus::closed}}) {
    setenv("PLAINROOT_TEST_LSP_CASE", mode, 1);
    expect(client.start(root, root, {}, peer), LspStatus::ok, "initialize fake peer");
    check(client.encoding() == PositionEncoding::utf16, "match negotiated UTF-16");
    expect(client.set_document(file, "😀x"), LspStatus::ok, "open percent-escaped source URI");
    expect(client.diagnostics(diagnostics), LspStatus::ok, "receive synthetic diagnostics");
    check(diagnostics.size() == 1 && diagnostics.front().message == "current" &&
          diagnostics.front().from == 4 && diagnostics.front().to == 5,
          "discard stale diagnostics and translate their current byte range");
    expect(client.complete(4, labels), expected, "handle transport failure during completion");
    check(!client.running() && labels.empty(), "discard results and reap the failed server");
  }
  expect(client.start(root, root, {}, peer), LspStatus::unavailable, "cap server starts");

  ClangdClient selected_mode;
  setenv("PLAINROOT_TEST_LSP_CASE", "mode", 1);
  expect(selected_mode.start(root, root, {}, peer), LspStatus::ok, "start mode fixture");
  expect(selected_mode.set_document(file, "😀x", {}, PLAINROOT_SOURCE_CPP), LspStatus::ok,
         "open the selected C++ mode");
  expect(selected_mode.diagnostics(diagnostics), LspStatus::ok, "receive C++ diagnostic marker");
  check(diagnostics.size() == 1 && diagnostics.front().message == "cpp", "send C++ language ID");
  expect(selected_mode.set_document(file, "😀x", {}, PLAINROOT_SOURCE_C), LspStatus::ok,
         "reopen an unchanged file after a mode change");
  expect(selected_mode.diagnostics(diagnostics), LspStatus::ok, "receive C diagnostic marker");
  check(diagnostics.size() == 1 && diagnostics.front().message == "c", "send the updated C language ID");

  ClangdClient invalid_json;
  setenv("PLAINROOT_TEST_LSP_CASE", "invalid-json", 1);
  expect(invalid_json.start(root, root, {}, peer), LspStatus::ok, "start invalid JSON fixture");
  expect(invalid_json.set_document(file, "😀x"), LspStatus::ok, "open invalid JSON fixture");
  expect(invalid_json.complete(4, labels), LspStatus::protocol_error, "reject invalid JSON inside a bounded frame");

  ClangdClient canceled;
  setenv("PLAINROOT_TEST_LSP_CASE", "hang", 1);
  expect(canceled.start(root, root, {}, peer), LspStatus::ok, "start cancel fixture");
  expect(canceled.set_document(file, "😀x"), LspStatus::ok, "open cancel fixture");
  std::stop_source cancellation;
  std::jthread timer([&] {
    std::this_thread::sleep_for(75ms);
    cancellation.request_stop();
  });
  expect(canceled.complete(4, labels, cancellation.get_token()), LspStatus::canceled, "cancel an in-flight request");
  check(!canceled.running() && labels.empty(), "cancellation closes the session");
}

void test_clangd(const std::string& executable, bool c_language) {
  TemporaryDirectory fixture;
  const auto root = fixture.path / "project with spaces";
  fs::create_directory(root);
  const auto main = root / (c_language ? "main.c" : "main.cpp");
  const auto header = root / (c_language ? "functions.h" : "functions.hpp");
  const auto build = root / "build";
  constexpr std::string_view definitions = "#pragma once\n/* 😃 */ static inline int greet(int x) { return x; }\n";
  const std::string prefix = "#include \"" + header.filename().string() + "\"\n"
      "int main(void) { /* café 😃 */ return ";
  const std::string fixed = prefix + "greet(5); }\n";
  constexpr std::string_view missing = "not_declared_in_fixture";
  const std::string broken = prefix + std::string(missing) + "(5); }\n";
  put(root / "meson.build", std::string("project('language-fixture', '") + (c_language ? "c" : "cpp") +
      "')\nexecutable('fixture', '" + main.filename().string() + "')\n");
  put(main, fixed);
  put(header, definitions);
  const auto configured = run_process(root, {"meson", "setup", "build"});
  check(configured.exit_code == 0 && fs::is_regular_file(build / "compile_commands.json"),
        "configure a real compilation database for two source files");

  ClangdClient server;
  expect(server.start(root, build, {}, executable), LspStatus::ok, "initialize real clangd");
  expect(server.set_document(main, broken), LspStatus::ok, "send an unsaved error");
  std::vector<ClangdDiagnostic> diagnostics;
  expect(server.diagnostics(diagnostics), LspStatus::ok, "receive clangd diagnostics");
  check(std::ranges::any_of(diagnostics, [&broken, missing](const auto& item) {
    return item.severity == 1 && item.from == broken.find(missing) && item.to == item.from + missing.size() &&
           item.message.find(missing) != std::string::npos;
  }), "get an error at the exact UTF-8 reference offset after non-ASCII text");
  expect(server.set_document(main, fixed), LspStatus::ok, "send a fix");
  expect(server.diagnostics(diagnostics), LspStatus::ok, "receive a new diagnostic revision");
  check(diagnostics.empty(), "fixed revision clears the unsaved diagnostic");

  std::optional<ClangdDefinition> definition;
  expect(server.definition(fixed.find("greet") + 2, definition), LspStatus::ok, "ask for a definition");
  check(definition && definition->path == header &&
        from_lsp_position(definitions, definition->position, definition->encoding) == definitions.find("greet"),
        "definition targets the exact identifier in the other project file");

  expect(server.set_document(main, prefix + "gre; }\n"), LspStatus::ok, "send unfinished completion prefix");
  std::vector<ClangdCompletion> labels;
  expect(server.complete(prefix.size() + 3, labels), LspStatus::ok, "request real completion");
  check(std::ranges::any_of(labels, [&prefix](const auto& item) {
    return item.label.find("greet") != item.label.npos && item.edit &&
        item.edit->from == prefix.size() && item.edit->to == prefix.size() + 3 &&
        item.edit->text.find("greet") != item.edit->text.npos;
  }), "complete the name defined in the header with an exact replacement range");

  const auto outside = fixture.path / "outside.hpp";
  put(outside, definitions);
  fs::create_symlink(outside, root / "escape.hpp");
  expect(server.set_document(root / "escape.hpp", definitions), LspStatus::ineligible,
         "reject a symlink outside the selected workspace");
  expect(server.complete(0, labels), LspStatus::ineligible, "do not use the previously selected document");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    check(argc == 3, "pass a mode and a peer executable");
    test_positions();
    if (std::string_view(argv[1]) == "fake") test_peer(argv[2]);
    else {
      test_clangd(argv[2], false);
      test_clangd(argv[2], true);
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
