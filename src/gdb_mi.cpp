#include "gdb_mi.hpp"

#include <charconv>
#include <utility>

namespace plainroot::ide {
namespace {

bool digit(char byte) { return byte >= '0' && byte <= '9'; }

bool identifier_byte(char byte) {
  return digit(byte) || (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
         byte == '-' || byte == '_';
}

class Parser {
 public:
  explicit Parser(std::string_view input) : input_(input) {}

  std::optional<MiRecord> record() {
    MiRecord result;
    const auto start = cursor_;
    while (cursor_ < input_.size() && digit(input_[cursor_])) ++cursor_;
    if (cursor_ > start) {
      const auto parsed = std::from_chars(input_.data(), input_.data() + cursor_, result.token);
      if (parsed.ec != std::errc{}) return {};
    }
    if (cursor_ >= input_.size()) return {};
    result.marker = input_[cursor_++];
    if (result.marker == '&') {
      if (!take('"') || !quoted(result.values.text) || cursor_ != input_.size()) return {};
      return result;
    }
    if (result.marker != '^' && result.marker != '*' && result.marker != '=') return {};
    result.kind = identifier();
    if (result.kind.empty()) return {};
    while (cursor_ < input_.size()) {
      if (!take(',')) return {};
      MiValue entry;
      if (!member(entry, 0, true)) return {};
      result.values.children.push_back(std::move(entry));
    }
    return result;
  }

 private:
  bool take(char value) {
    if (cursor_ == input_.size() || input_[cursor_] != value) return false;
    ++cursor_;
    return true;
  }

  std::string_view identifier() {
    const auto begin = cursor_;
    while (cursor_ < input_.size() && identifier_byte(input_[cursor_])) ++cursor_;
    return input_.substr(begin, cursor_ - begin);
  }

  bool quoted(std::string& text) {
    while (cursor_ < input_.size()) {
      char byte = input_[cursor_++];
      if (byte == '"') return true;
      if (byte == '\\') {
        if (cursor_ == input_.size()) return false;
        byte = input_[cursor_++];
        switch (byte) {
          case 'a': byte = '\a'; break;
          case 'b': byte = '\b'; break;
          case 'f': byte = '\f'; break;
          case 'n': byte = '\n'; break;
          case 'r': byte = '\r'; break;
          case 't': byte = '\t'; break;
          case 'v': byte = '\v'; break;
          default:
            if (byte >= '0' && byte <= '7') {
              unsigned value = byte - '0';
              for (int count = 1; count < 3 && cursor_ < input_.size() &&
                   input_[cursor_] >= '0' && input_[cursor_] <= '7'; ++count)
                value = 8 * value + (input_[cursor_++] - '0');
              byte = static_cast<char>(value);
            }
        }
      }
      text.push_back(byte);
    }
    return false;
  }

  bool member(MiValue& entry, unsigned depth, bool keyed) {
    if (++nodes_ > 4096 || depth > 16) return false;
    if (keyed || (cursor_ < input_.size() && identifier_byte(input_[cursor_]))) {
      entry.name = identifier();
      if (entry.name.empty() || !take('=')) return false;
    }
    if (take('"')) return quoted(entry.text);
    const bool tuple = take('{');
    if (!tuple && !take('[')) return false;
    const char close = tuple ? '}' : ']';
    if (take(close)) return true;
    do {
      MiValue child;
      if (!member(child, depth + 1, tuple)) return false;
      entry.children.push_back(std::move(child));
      if (take(close)) return true;
    } while (take(','));
    return false;
  }

  std::string_view input_;
  size_t cursor_ = 0;
  unsigned nodes_ = 0;
};

}  // namespace

const MiValue* MiValue::find(std::string_view key) const {
  for (const auto& item : children)
    if (item.name == key) return &item;
  return nullptr;
}

std::string_view MiValue::field(std::string_view key) const {
  const auto* value = find(key);
  return value ? std::string_view(value->text) : std::string_view{};
}

std::optional<MiRecord> parse_mi_record(std::string_view line) { return Parser(line).record(); }

std::string quote_mi(std::string_view text) {
  std::string output = "\"";
  for (const unsigned char byte : text) {
    if (byte == '"' || byte == '\\') output.push_back('\\');
    if (byte < 32 || byte == 127) {
      output.push_back('\\');
      output.push_back('0' + (byte >> 6));
      output.push_back('0' + ((byte >> 3) & 7));
      output.push_back('0' + (byte & 7));
    } else output.push_back(static_cast<char>(byte));
  }
  output.push_back('"');
  return output;
}

}  // namespace plainroot::ide
