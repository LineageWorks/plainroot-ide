#pragma once

#include "process.hpp"

#include <functional>

namespace plainroot::ide {

enum class GitOperation { stage, commit, push };
enum class GitResult { ok, invalid, refused, stale, no_changes, unavailable, in_progress,
                       canceled, failed, no_key, store_unavailable, remote_rejected };

struct GitRequest {
  GitOperation operation;
  std::filesystem::path workspace;
  std::filesystem::path file;
  std::string message, profile, repository;
};

struct GitReview {
  GitRequest request;
  std::string branch, head, evidence, staged_entry;
  std::filesystem::path index_path, objects;
  std::string snapshot;
  bool executable = false;
  bool sha256 = false;
};

struct GitReviewResult {
  GitResult result;
  std::optional<GitReview> review;
};

using GitPush = std::function<GitResult(const GitReview&, std::stop_token)>;

bool valid_github_repository(std::string_view repository);
GitReviewResult review_git(GitRequest request, std::stop_token stop = {});
GitResult apply_git(const GitReview& review, std::optional<GitOperation> approval,
                    const GitPush& push, std::stop_token stop = {});

}  // namespace plainroot::ide
