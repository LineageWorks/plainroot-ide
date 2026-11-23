#include "project.hpp"

#include "app_template_files.hpp"

#include <glib.h>

#include <algorithm>
#include <array>
#include <ranges>

namespace plainroot::ide {
namespace {

bool ascii_letter(char value) {
  return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z');
}

bool valid_application_id(std::string_view id) {
  if (id.empty() || id.size() > 127 || std::ranges::count(id, '.') < 2)
    return false;
  for (const auto component : id | std::views::split('.')) {
    if (component.empty() || !(ascii_letter(component.front()) || component.front() == '_') ||
        !std::ranges::all_of(component, [](char value) {
          return ascii_letter(value) || (value >= '0' && value <= '9') || value == '-' || value == '_';
        })) return false;
  }
  return true;
}

bool valid_display_name(std::string_view name) {
  return !name.empty() && name.size() <= 120 && name.front() != ' ' && name.back() != ' ' &&
      std::ranges::none_of(name, [](unsigned char value) { return value < 32 || value == 127; }) &&
      g_utf8_validate(name.data(), name.size(), nullptr);
}

std::string escape_name(std::string_view name, bool cpp) {
  std::string escaped;
  for (const auto value : name) {
    if (value == '\\' || (cpp && value == '"')) escaped += '\\';
    escaped += value;
  }
  return escaped;
}

using Substitution = std::pair<std::string_view, std::string_view>;

std::string render(std::string_view source, const std::array<Substitution, 4>& substitutions) {
  std::string result;
  while (!source.empty()) {
    const auto offset = source.find('@');
    result += source.substr(0, offset);
    if (offset == source.npos) break;
    source.remove_prefix(offset);
    const auto found = std::ranges::find_if(substitutions, [&](const auto& substitution) {
      return source.starts_with(substitution.first);
    });
    if (found == substitutions.end()) {
      result += '@';
      source.remove_prefix(1);
    } else {
      result += found->second;
      source.remove_prefix(found->first.size());
    }
  }
  return result;
}

}  // namespace

bool append_plainroot_app_files(const ProjectSpec& spec, ProjectFiles& files) {
  if (spec.language != Language::cpp || !valid_application_id(spec.application_id) ||
      !valid_display_name(spec.display_name)) return false;
  const auto cpp_name = escape_name(spec.display_name, true);
  const auto desktop_name = escape_name(spec.display_name, false);
  const std::array<Substitution, 4> substitutions{{
      {"@PROJECT_NAME@", spec.name}, {"@APP_ID@", spec.application_id},
      {"@DISPLAY_NAME_CPP@", cpp_name}, {"@DISPLAY_NAME_DESKTOP@", desktop_name},
  }};
  for (const auto& [path, source] : app_template_files)
    files.push_back({render(path, substitutions), render(source, substitutions)});
  return true;
}

}  // namespace plainroot::ide
