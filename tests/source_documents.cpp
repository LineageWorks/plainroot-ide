#include "source_document.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

}  // namespace

int main() {
  using namespace plainroot::ide;
  try {
    const auto invalid = inspect_json_source("{\n  \"label\": ]\n}\n", true);
    check(invalid.error && invalid.error->line == 2 && invalid.error->column > 0 && !invalid.formatted,
          "invalid JSON reports a source location with no edit");
    const auto formatted = inspect_json_source(
        R"({"label":"ساعة","list":[{}, [ ], 1e+05],"label":"\u0061"})", true);
    check(!formatted.error && formatted.formatted == "{\n"
          "  \"label\": \"ساعة\",\n"
          "  \"list\": [\n"
          "    {},\n"
          "    [],\n"
          "    1e+05\n"
          "  ],\n"
          "  \"label\": \"\\u0061\"\n"
          "}\n", "format whitespace and preserve duplicate keys, escapes, Unicode, and numbers");
    check(inspect_json_source(*formatted.formatted, true).formatted == formatted.formatted,
          "formatting is idempotent");
    check(!inspect_json_source("false", false).error, "accept a scalar JSON document");
    const auto oversized = inspect_json_source(std::string(800, '[') + '0' + std::string(800, ']'), true);
    check(!oversized.error && !oversized.formatted, "bound indentation expansion");
    check(inspect_plainroot_css(".style-card {\n"
          "  background-color: var(--plainroot-color-surface-container);\n"
          "  border-radius: 14px;\n"
          "}\n") == CssSourceResult::accepted, "check a Plainroot Toolkit showcase style");
    check(inspect_plainroot_css(".style-card { grid-template-columns: nope; }\n") ==
          CssSourceResult::rejected, "the Plainroot loader rejects unsupported properties");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
