#include "lsp_positions.hpp"

#include <glib.h>

namespace plainroot::ide {
namespace {

struct Unit { size_t bytes; size_t characters; };

std::optional<Unit> read_unit(std::string_view line, PositionEncoding encoding) {
  const gunichar point = g_utf8_get_char_validated(line.data(), line.size());
  if (point == static_cast<gunichar>(-1) || point == static_cast<gunichar>(-2))
    return std::nullopt;
  const size_t bytes = static_cast<size_t>(g_utf8_next_char(line.data()) - line.data());
  return Unit{bytes, encoding == PositionEncoding::utf8 ? bytes : point > 0xffff ? 2U : 1U};
}

size_t after_line_ending(std::string_view text, size_t at) {
  return at + (text.substr(at).starts_with("\r\n") ? 2 : 1);
}

}  // namespace

std::optional<LspPosition> to_lsp_position(std::string_view text, size_t offset,
                                           PositionEncoding encoding) {
  if (offset > text.size()) return std::nullopt;
  LspPosition position{0, 0};
  size_t start = 0;
  for (auto ending = text.find_first_of("\r\n"); ending < offset;
       ending = text.find_first_of("\r\n", start)) {
    start = after_line_ending(text, ending);
    if (start > offset) return std::nullopt;
    ++position.line;
  }
  auto prefix = text.substr(start, offset - start);
  while (!prefix.empty()) {
    const auto unit = read_unit(prefix, encoding);
    if (!unit) return std::nullopt;
    prefix.remove_prefix(unit->bytes);
    position.character += unit->characters;
  }
  return position;
}

std::optional<size_t> from_lsp_position(std::string_view text, LspPosition position,
                                         PositionEncoding encoding) {
  size_t start = 0;
  for (size_t line = 0; line < position.line; ++line) {
    const auto newline = text.find_first_of("\r\n", start);
    if (newline == text.npos) return std::nullopt;
    start = after_line_ending(text, newline);
  }
  auto line = text.substr(start);
  line = line.substr(0, line.find_first_of("\r\n"));
  size_t offset = start;
  while (position.character != 0) {
    if (line.empty()) return std::nullopt;
    const auto unit = read_unit(line, encoding);
    if (!unit || position.character < unit->characters) return std::nullopt;
    position.character -= unit->characters;
    offset += unit->bytes;
    line.remove_prefix(unit->bytes);
  }
  return offset;
}

}  // namespace plainroot::ide
