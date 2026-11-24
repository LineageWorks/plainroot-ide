#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace plainroot::ide {

struct PatchHunk {
  size_t offset;
  std::string before;
  std::string after;
};

struct PatchFile {
  std::filesystem::path relative;
  std::string sha256;
  std::vector<PatchHunk> hunks;
};

struct PatchProposal {
  std::vector<PatchFile> files;
};

enum class PatchStatus { ready, invalid, stale, failed, applied, rejected, canceled, recovery };

struct PatchResult {
  PatchStatus status;
  std::filesystem::path path{};
  std::vector<std::filesystem::path> backups{};
  bool changed() const { return status == PatchStatus::applied || status == PatchStatus::recovery; }
};

inline constexpr size_t patch_document_limit = 1024 * 1024;
inline constexpr size_t patch_proposal_limit = 512 * 1024;

std::optional<PatchProposal> parse_patch_proposal(std::string_view json);
std::string patch_sha256(std::string_view bytes);
PatchResult inspect_patch(int root, const PatchProposal& proposal, std::stop_token stop = {});

// The mask uses file order, then hunk order. A hook can observe each commit
// boundary after all replacements have been prepared.
PatchResult apply_patch_review(int root, const PatchProposal& proposal, const std::vector<bool>& approved,
                               std::stop_token stop = {}, const std::function<void(size_t)>& before_install = {});

}  // namespace plainroot::ide
