#include "github.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace plainroot::ide;
namespace fs = std::filesystem;

void check(bool condition, const char* issue) {
  if (!condition) throw std::runtime_error(issue);
}

ProcessResult git(const fs::path& path, std::initializer_list<std::string> args) {
  std::vector<std::string> command{"git", "--literal-pathspecs"};
  command.insert(command.end(), args.begin(), args.end());
  return run_process(path, command);
}

void expect(ProcessResult result) {
  if (!result.ok()) std::cerr << result.output;
  check(result.ok(), "fixture Git command failed");
}

void write(const fs::path& path, std::string_view content) {
  std::ofstream file(path);
  file << content;
  file.close();
  check(file.good(), "write fixture");
}

GitReview review(GitRequest request) {
  auto result = review_git(std::move(request));
  if (result.result != GitResult::ok) std::cerr << static_cast<int>(result.result) << '\n';
  check(result.result == GitResult::ok && result.review, "capture reviewed Git change");
  return std::move(*result.review);
}

void workflow(const fs::path& scratch) {
  const auto root = scratch / "work tree";
  const auto remote = scratch / "offline remote";
  fs::create_directory(root);
  fs::create_directory(remote);
  expect(git(root, {"init", "-q", "--initial-branch=main"}));
  expect(git(root, {"config", "user.name", "Fixture Human"}));
  expect(git(root, {"config", "user.email", "fixture@example.invalid"}));
  expect(git(remote, {"init", "-q", "--bare"}));
  const auto file = root / "-note.txt";
  write(file, "reviewed bytes\n");
  write(root / "independent", "separately staged\n");
  expect(git(root, {"add", "--", "independent"}));
  const GitRequest stage{GitOperation::stage, root, file, {}, {}, {}};
  auto draft = review(stage);
  check(draft.snapshot == "reviewed bytes\n", "preview exact staging bytes");
  check(apply_git(draft, std::nullopt, {}) == GitResult::refused &&
        apply_git(draft, GitOperation::commit, {}) == GitResult::refused,
        "refuse staging without staging-specific approval");
  check(!git(root, {"show", ":-note.txt"}).ok(), "no index mutation on refusal");
  write(file, "different\n");
  check(apply_git(draft, GitOperation::stage, {}) == GitResult::stale,
        "refuse staging after the file changes");
  write(file, "reviewed bytes\n");
  check(apply_git(draft, GitOperation::stage, {}) == GitResult::ok, "stage approved file");
  check(git(root, {"show", ":-note.txt"}).output == "reviewed bytes\n" &&
        git(root, {"show", ":independent"}).output == "separately staged\n",
        "stage exact bytes without replacing an unrelated index entry");

  const GitRequest commit{GitOperation::commit, root, {}, "Human-reviewed fixture commit\n\nBody", {}, {}};
  auto commit_plan = review(commit);
  check(commit_plan.evidence.find("+reviewed bytes") != std::string::npos &&
        commit_plan.evidence.find("+separately staged") != std::string::npos,
        "review every staged change");
  check(apply_git(commit_plan, GitOperation::stage, {}) == GitResult::refused,
        "local staging approval does not authorize a commit");
  write(root / "independent", "index changed\n");
  expect(git(root, {"add", "--", "independent"}));
  check(apply_git(commit_plan, GitOperation::commit, {}) == GitResult::stale,
        "refuse a commit when the index changed");
  auto approved = review(commit);
  check(apply_git(approved, GitOperation::commit, {}) == GitResult::ok, "make reviewed first commit");
  const auto record = git(root, {"log", "-1", "--format=%an <%ae>%n%B"});
  check(record.ok() && record.output.find("Fixture Human <fixture@example.invalid>") != std::string::npos &&
        record.output.find("Human-reviewed fixture commit\n\nBody") != std::string::npos,
        "preserve Git author and exact reviewed commit message");
  check(apply_git(approved, GitOperation::commit, {}) == GitResult::stale,
        "review cannot be replayed after the branch advances");

  const GitRequest push{GitOperation::push, root, {}, {}, "isolated", "owner/project"};
  auto outbound = review(push);
  int requests = 0;
  const GitPush fixture = [&](const GitReview& action, std::stop_token stop) {
    ++requests;
    check(action.request.repository == "owner/project" && action.request.profile == "isolated" &&
          action.branch == "refs/heads/main", "forward the reviewed destination only");
    const auto result = run_process(root, {"git", "push", remote.string(), action.head + ":" + action.branch}, stop);
    return result.ok() ? GitResult::ok : GitResult::remote_rejected;
  };
  check(apply_git(outbound, std::nullopt, fixture) == GitResult::refused &&
        apply_git(outbound, GitOperation::commit, fixture) == GitResult::refused && requests == 0,
        "refuse remote write before contacting the transport");
  std::stop_source cancel;
  cancel.request_stop();
  check(apply_git(outbound, GitOperation::push, fixture, cancel.get_token()) == GitResult::canceled &&
        requests == 0, "cancel an approved operation before transport");
  check(apply_git(outbound, GitOperation::push, fixture) == GitResult::ok && requests == 1 &&
        git(remote, {"rev-parse", "refs/heads/main"}).output == outbound.head + "\n",
        "push exact approved commit to a disposable bare repository");
  check(apply_git(outbound, GitOperation::push, [](const GitReview&, std::stop_token) {
    return GitResult::remote_rejected;
  }) == GitResult::remote_rejected, "report refusal at the approved remote");
  expect(git(root, {"switch", "-q", "-c", "other"}));
  check(apply_git(outbound, GitOperation::push, fixture) == GitResult::stale && requests == 1,
        "switching branches invalidates the push review");
  check(!valid_github_repository("owner/repo/else") &&
        !valid_github_repository("github.com@elsewhere/repo") &&
        !valid_github_repository("owner/.."),
        "restrict remote names to explicit GitHub repositories");
}

void account(std::string_view endpoint) {
  const auto lookup = [](std::string_view profile, std::stop_token) -> Credential {
    if (profile != "fixture") return {CredentialStatus::missing, {}};
    return {CredentialStatus::ok, Secret(secret_value_new("github-fixture-key", -1, "text/plain"))};
  };
  const std::string url(endpoint);
  const auto ok = inspect_github_account("fixture", {}, lookup, url + "/user");
  check(ok.status == GitResult::ok && ok.login == "synthetic-hub-user", "read authenticated account name");
  const auto denied = inspect_github_account("fixture", {}, lookup, url + "/denied");
  check(denied.status == GitResult::remote_rejected && denied.login.empty(), "report revoked token");
  check(inspect_github_account("missing", {}, lookup, url + "/never").status == GitResult::no_key,
        "stop an account request after removal of the local key");
}

void authenticated_push(const fs::path& root) {
  expect(git(root, {"init", "-q", "--initial-branch=main"}));
  expect(git(root, {"config", "user.name", "Fixture Human"}));
  expect(git(root, {"config", "user.email", "fixture@example.invalid"}));
  expect(git(root, {"config", "url.file:///disposable-misdirected.insteadOf", "https://github.com/"}));
  write(root / "note", "approved fixture bytes\n");
  expect(git(root, {"add", "--", "note"}));
  expect(git(root, {"commit", "-qm", "fixture"}));
  const auto request = review(GitRequest{GitOperation::push, root, {}, {}, "fixture", "owner/project"});
  check(apply_git(request, GitOperation::push, publish_github) == GitResult::no_key,
        "require the selected GitHub profile before starting transport");
  const Secret key(secret_value_new("github-fixture-key", -1, "text/plain"));
  check(save_credential(CredentialProvider::github, "fixture", key, {}) == CredentialStatus::ok,
        "store the synthetic GitHub token");
  check(apply_git(request, GitOperation::commit, publish_github) == GitResult::refused,
        "a configured account and commit approval grant no push");
  check(apply_git(request, GitOperation::push, publish_github) == GitResult::ok, "approved authenticated transport");
  check(remove_credential(CredentialProvider::github, "fixture", {}) == CredentialStatus::ok &&
        apply_git(request, GitOperation::push, publish_github) == GitResult::no_key,
        "remove token and prevent transport reuse");
}

}  // namespace

int main(int argc, char** argv) {
  fs::path scratch;
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--auth-migration") {
      const auto account = inspect_github_account("migration", {});
      check(account.status == GitResult::ok && account.login == "github-fixture",
            "the production IDE GitHub path uses the adopted PAT");
    } else if (argc == 2) account(argv[1]);
    else {
      auto name = (fs::temp_directory_path() / "plainroot-ide-git.XXXXXX").string();
      if (!mkdtemp(name.data())) return 1;
      scratch = fs::canonical(name);
      if (argc == 3 && std::string_view(argv[1]) == "--publish") authenticated_push(scratch);
      else workflow(scratch);
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    if (!scratch.empty()) fs::remove_all(scratch);
    return 1;
  }
  if (!scratch.empty()) fs::remove_all(scratch);
  return 0;
}
