#include "source_document.hpp"

#include <plainroot/source/source.h>
#include <plainroot/toolkit/toolkit.h>
#include <plainroot/ui/style.h>

#include <jansson.h>

#include <memory>

namespace plainroot::ide {
namespace {

constexpr size_t limit = PLAINROOT_SOURCE_MAX_HIGHLIGHT_BYTES;
constexpr std::string_view whitespace = " \t\r\n";

std::optional<std::string> format_json(std::string_view text) {
  std::string output;
  output.reserve(text.size());
  size_t depth = 0;
  const auto new_line = [&] {
    if (output.size() + 1 + 2 * depth > limit) return false;
    output.push_back('\n');
    output.append(2 * depth, ' ');
    return true;
  };
  for (size_t pos = 0; pos < text.size();) {
    const auto value = text[pos++];
    if (whitespace.contains(value)) continue;
    switch (value) {
      case '{': case '[': {
        output.push_back(value);
        const auto next = text.find_first_not_of(whitespace, pos);
        if (next < text.size() && text[next] == (value == '{' ? '}' : ']')) {
          output.push_back(text[next]);
          pos = next + 1;
        } else {
          ++depth;
          if (!new_line()) return {};
        }
        break;
      }
      case '}': case ']':
        --depth;
        if (!new_line()) return {};
        output.push_back(value);
        break;
      case ',':
        output.push_back(value);
        if (!new_line()) return {};
        break;
      case ':':
        output.append(": ");
        break;
      case '"': {
        const size_t begin = pos - 1;
        while (pos < text.size()) {
          const auto next = text[pos++];
          if (next == '"') break;
          if (next == '\\' && pos < text.size()) ++pos;
        }
        output.append(text.substr(begin, pos - begin));
        break;
      }
      default:
        output.push_back(value);
        break;
    }
    if (output.size() >= limit) return {};
  }
  output.push_back('\n');
  return output;
}

}  // namespace

JsonSourceResult inspect_json_source(std::string_view text, bool format) {
  if (text.size() > limit) return {};
  json_error_t error{};
  const std::unique_ptr<json_t, decltype(&json_decref)> value(
      json_loadb(text.data(), text.size(), JSON_DECODE_ANY | JSON_ALLOW_NUL, &error), json_decref);
  if (!value) return {JsonSourceError{error.line, error.column, error.text}, {}};
  return {{}, format ? format_json(text) : std::nullopt};
}

CssSourceResult inspect_plainroot_css(std::string_view text) {
  if (text.size() > limit) return CssSourceResult::rejected;
  plainroot_toolkit_font_resolver_options_v1 font_options{};
  font_options.struct_size = sizeof(font_options);
  font_options.language = "en";
  const std::unique_ptr<plainroot_toolkit_font_set, decltype(&plainroot_toolkit_font_set_destroy)> fonts(
      plainroot_toolkit_font_set_create_v1(&font_options), plainroot_toolkit_font_set_destroy);
  if (!fonts) return CssSourceResult::unavailable;
  plainroot_ui_context_options_v5 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.base.struct_size = sizeof(options.base.base.base);
  auto& base = options.base.base.base.base;
  base.struct_size = sizeof(base);
  base.language = "en";
  base.text_direction = PLAINROOT_UI_TEXT_LTR;
  const std::unique_ptr<plainroot_ui_context, decltype(&plainroot_ui_context_destroy)> context(
      plainroot_toolkit_ui_context_create_with_fonts_v1(fonts.get(), &options), plainroot_ui_context_destroy);
  if (!context) return CssSourceResult::unavailable;
  return plainroot_ui_context_set_stylesheet_v1(context.get(), text.data(), text.size()) == PLAINROOT_UI_RESULT_OK
      ? CssSourceResult::accepted : CssSourceResult::rejected;
}

}  // namespace plainroot::ide
