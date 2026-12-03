#pragma once

#include "credentials.hpp"
#include "git_review.hpp"

namespace plainroot::ide {

inline constexpr std::string_view github_account_url = "https://api.github.com/user";

struct GitHubAccount {
  GitResult status;
  std::string login;
};

GitHubAccount inspect_github_account(std::string_view profile, std::stop_token stop);
#ifdef PLAINROOT_IDE_PROVIDER_FIXTURE
GitHubAccount inspect_github_account(std::string_view profile, std::stop_token stop,
    const std::function<Credential(std::string_view, std::stop_token)>& lookup,
    std::string_view endpoint = github_account_url);
#endif
GitResult publish_github(const GitReview& review, std::stop_token stop);

}  // namespace plainroot::ide
