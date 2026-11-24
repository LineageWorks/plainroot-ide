#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::ide {

struct MiValue {
  std::string name;
  std::string text;
  std::vector<MiValue> children;
  const MiValue* find(std::string_view key) const;
  std::string_view field(std::string_view key) const;
};

struct MiRecord {
  unsigned token = 0;
  char marker = 0;
  std::string kind;
  MiValue values;
};

std::optional<MiRecord> parse_mi_record(std::string_view line);
std::string quote_mi(std::string_view text);

}  // namespace plainroot::ide
