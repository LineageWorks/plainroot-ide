#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace plainroot::ide {

enum class PositionEncoding { utf8, utf16 };

struct LspPosition {
  size_t line;
  size_t character;
  bool operator==(const LspPosition&) const = default;
};

std::optional<LspPosition> to_lsp_position(std::string_view text, size_t offset,
                                           PositionEncoding encoding);
std::optional<size_t> from_lsp_position(std::string_view text, LspPosition position,
                                         PositionEncoding encoding);

}  // namespace plainroot::ide
