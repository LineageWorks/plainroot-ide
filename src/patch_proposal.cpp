#include "patch_review.hpp"

#include <glib.h>
#include <jansson.h>

#include <memory>
#include <set>

namespace plainroot::ide {
namespace {

std::optional<std::string_view> text(const json_t* object, const char* key) {
  const auto* field = json_object_get(object, key);
  if (!json_is_string(field)) return {};
  const std::string_view value(json_string_value(field), json_string_length(field));
  if (value.contains('\0')) return {};
  return value;
}

bool safe_relative(std::string_view name) {
  if (name.empty() || name.size() > 1024 || name.starts_with('/') || name.ends_with('/') ||
      name.contains("//") || name.find_first_of("\r\n\t") != name.npos)
    return false;
  for (const auto& part : std::filesystem::path(name))
    if (part == "." || part == ".." || part == ".git") return false;
  return !name.ends_with(".model.json") && !name.ends_with(".design.json");
}

}  // namespace

std::optional<PatchProposal> parse_patch_proposal(std::string_view input) {
  if (input.empty() || input.size() > patch_proposal_limit) return {};
  const std::unique_ptr<json_t, decltype(&json_decref)> object(
      json_loadb(input.data(), input.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
  const auto* version = json_object_get(object.get(), "version");
  const auto* files = json_object_get(object.get(), "files");
  const auto count = json_array_size(files);
  if (!json_is_integer(version) || json_integer_value(version) != 1 || count == 0 || count > 16) return {};

  PatchProposal proposal;
  std::set<std::string_view> seen;
  size_t hunks_total = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto* file = json_array_get(files, i);
    const auto path = text(file, "path");
    const auto digest = text(file, "sha256");
    const auto* hunks = json_object_get(file, "hunks");
    const auto hunk_count = json_array_size(hunks);
    if (!path || !safe_relative(*path) || !seen.insert(*path).second || !digest ||
        digest->size() != 64 || digest->find_first_not_of("0123456789abcdef") != digest->npos ||
        !hunk_count || hunk_count > 64 - hunks_total)
      return {};
    hunks_total += hunk_count;
    PatchFile next{std::filesystem::path(*path), std::string(*digest), {}};
    size_t last_end = 0;
    for (size_t j = 0; j < hunk_count; ++j) {
      const auto* hunk = json_array_get(hunks, j);
      const auto* offset = json_object_get(hunk, "offset");
      const auto before = text(hunk, "before");
      const auto after = text(hunk, "after");
      const auto byte = json_integer_value(offset);
      if (!json_is_integer(offset) || byte < 0 || byte > static_cast<json_int_t>(patch_document_limit) || !before || !after ||
          *before == *after || before->size() + after->size() > 32 * 1024 || static_cast<size_t>(byte) < last_end ||
          (j && static_cast<size_t>(byte) == next.hunks.back().offset) ||
          before->size() > patch_document_limit - static_cast<size_t>(byte))
        return {};
      last_end = static_cast<size_t>(byte) + before->size();
      next.hunks.push_back({static_cast<size_t>(byte), std::string(*before), std::string(*after)});
    }
    proposal.files.push_back(std::move(next));
  }
  return proposal;
}

std::string patch_sha256(std::string_view bytes) {
  const std::unique_ptr<gchar, decltype(&g_free)> digest(
      g_compute_checksum_for_data(G_CHECKSUM_SHA256,
          reinterpret_cast<const guchar*>(bytes.empty() ? "" : bytes.data()), bytes.size()), g_free);
  return digest ? std::string(digest.get()) : std::string{};
}

}  // namespace plainroot::ide
