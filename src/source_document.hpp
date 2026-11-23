#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace plainroot::ide {

struct JsonSourceError {
  int line;
  int column;
  std::string message;
};

struct JsonSourceResult {
  std::optional<JsonSourceError> error;
  std::optional<std::string> formatted;
};

enum class CssSourceResult { accepted, rejected, unavailable };
JsonSourceResult inspect_json_source(std::string_view text, bool format);
CssSourceResult inspect_plainroot_css(std::string_view text);

}  // namespace plainroot::ide
