#include "git_review.hpp"

#include <glib.h>

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;
constexpr size_t file_limit = 128 * 1024;
constexpr size_t index_limit = 16 * 1024 * 1024;

struct TemporaryIndex {
  fs::path directory;
  TemporaryIndex() {
    auto pattern = (fs::temp_directory_path() / "plainroot-ide-index.XXXXXX").string();
    if (mkdtemp(pattern.data())) directory = std::move(pattern);
  }
  ~TemporaryIndex() {
    if (directory.empty()) return;
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
  fs::path seed(std::string_view bytes) const {
    if (directory.empty()) return {};
    const auto path = directory / "index";
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return {};
    while (!bytes.empty()) {
      const auto count = write(fd, bytes.data(), bytes.size());
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) { close(fd); return {}; }
      bytes.remove_prefix(count);
    }
    return close(fd) == 0 ? path : fs::path{};
  }
};

struct FileBytes {
  std::string bytes;
  bool executable;
};

std::optional<FileBytes> read_file(const fs::path& path, size_t limit) {
  struct File {
    int fd;
    ~File() { if (fd >= 0) close(fd); }
  } file{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
  struct stat before{}, after{};
  if (file.fd < 0 || fstat(file.fd, &before) || !S_ISREG(before.st_mode) ||
      before.st_size < 0 || static_cast<uint64_t>(before.st_size) > limit) return {};
  std::string bytes(before.st_size, '\0');
  size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count = read(file.fd, bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return {};
    offset += count;
  }
  if (fstat(file.fd, &after) || before.st_size != after.st_size ||
      before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
      before.st_ctim.tv_sec != after.st_ctim.tv_sec || before.st_ctim.tv_nsec != after.st_ctim.tv_nsec)
    return {};
  return FileBytes{std::move(bytes), (after.st_mode & S_IXUSR) != 0};
}

ProcessResult git(const fs::path& root, std::initializer_list<std::string> command,
                  std::stop_token stop, const fs::path& index = {},
                  std::optional<std::string_view> input = {}) {
  std::vector<std::string> args{"env", "-u", "GIT_DIR", "-u", "GIT_WORK_TREE", "-u",
      "GIT_COMMON_DIR", "-u", "GIT_INDEX_FILE", "-u", "GIT_OBJECT_DIRECTORY", "-u",
      "GIT_ALTERNATE_OBJECT_DIRECTORIES", "-u", "GIT_CONFIG_COUNT", "-u", "GIT_CONFIG_PARAMETERS",
      "-u", "GIT_LITERAL_PATHSPECS", "-u", "GIT_GLOB_PATHSPECS", "-u", "GIT_NOGLOB_PATHSPECS",
      "-u", "GIT_ICASE_PATHSPECS",
      "LC_ALL=C", "GIT_OPTIONAL_LOCKS=0", "GIT_NO_REPLACE_OBJECTS=1", "GIT_NO_LAZY_FETCH=1"};
  if (!index.empty()) args.push_back("GIT_INDEX_FILE=" + index.string());
  args.push_back("git");
  if (*command.begin() != "check-ignore") args.push_back("--literal-pathspecs");
  args.insert(args.end(), {"-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false"});
  args.insert(args.end(), command.begin(), command.end());
  return run_process(root, args, stop, input);
}

std::string line(ProcessResult result) {
  if (!result.ok() || result.truncated || !result.output.ends_with('\n')) return {};
  result.output.pop_back();
  return result.output.find_first_of("\r\n") == result.output.npos ? std::move(result.output) : "";
}

bool valid_oid(std::string_view oid) {
  return (oid.size() == 40 || oid.size() == 64) &&
      oid.find_first_not_of("abcdef0123456789") == oid.npos;
}

std::optional<std::string> head(const fs::path& root, std::stop_token stop) {
  auto result = git(root, {"rev-parse", "--verify", "--quiet", "HEAD^{commit}"}, stop);
  if (!result.canceled && result.exit_code == 1 && result.output.empty()) return std::string{};
  auto oid = line(std::move(result));
  return valid_oid(oid) ? std::optional{std::move(oid)} : std::nullopt;
}

bool valid_workspace(const fs::path& workspace, std::stop_token stop) {
  if (workspace.empty()) return false;
  std::error_code error;
  const auto canonical = fs::canonical(workspace, error);
  if (error || canonical != workspace) return false;
  return line(git(workspace, {"rev-parse", "--show-toplevel"}, stop)) == workspace.string();
}

fs::path git_path(const fs::path& root, const char* name, std::stop_token stop) {
  return line(git(root, {"rev-parse", "--path-format=absolute", "--git-path", name}, stop));
}

bool operation_in_progress(const fs::path& root, std::stop_token stop) {
  for (const auto* marker : {"MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "sequencer",
                             "rebase-apply", "rebase-merge"}) {
    const auto path = git_path(root, marker, stop);
    std::error_code error;
    if (path.empty() || fs::exists(path, error) || error) return true;
  }
  return false;
}

fs::path selected_file(const fs::path& workspace, const fs::path& candidate) {
  if (candidate.empty()) return {};
  std::error_code error;
  const auto path = fs::canonical(workspace / candidate, error);
  if (error || path != workspace / candidate) return {};
  auto relative = path.lexically_relative(workspace);
  if (relative.empty() || relative == "." || *relative.begin() == ".." ||
      relative.string().find_first_of("\r\n") != std::string::npos) return {};
  for (const auto& part : relative) if (part == ".git") return {};
  return relative;
}

bool readable_utf8(std::string_view bytes) {
  return bytes.find('\0') == bytes.npos && g_utf8_validate(bytes.data(), bytes.size(), nullptr);
}

GitResult process_status(const ProcessResult& result) {
  if (result.canceled) return GitResult::canceled;
  return result.ok() ? GitResult::ok : GitResult::failed;
}

GitReviewResult failed(std::stop_token stop, GitResult reason) {
  return {stop.stop_requested() ? GitResult::canceled : reason, {}};
}

}  // namespace

bool valid_github_repository(std::string_view repository) {
  const auto slash = repository.find('/');
  if (slash == 0 || slash == repository.npos || slash + 1 == repository.size() ||
      repository.size() > 150 || repository.find('/', slash + 1) != repository.npos) return false;
  const auto owner = repository.substr(0, slash), name = repository.substr(slash + 1);
  return owner.front() != '-' && owner.back() != '-' && name != "." && name != ".." &&
      !name.ends_with(".git") &&
      owner.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") == owner.npos &&
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == name.npos;
}

GitReviewResult review_git(GitRequest request, std::stop_token stop) {
  const auto root = request.workspace;
  if (!valid_workspace(root, stop)) return failed(stop, GitResult::unavailable);
  GitReview review{.request = std::move(request), .branch = {}, .head = {}, .evidence = {},
                   .staged_entry = {}, .index_path = {}, .objects = {}, .snapshot = {}};
  review.branch = line(git(root, {"symbolic-ref", "-q", "HEAD"}, stop));
  auto expected = head(root, stop);
  if (!expected || !review.branch.starts_with("refs/heads/")) return failed(stop, GitResult::unavailable);
  review.head = std::move(*expected);
  if (review.request.operation == GitOperation::stage) {
    const auto relative = selected_file(root, review.request.file);
    if (relative.empty()) return failed(stop, GitResult::invalid);
    const auto ignored = git(root, {"check-ignore", "--quiet", "--", "./" + relative.string()}, stop);
    if (ignored.exit_code != 1) return failed(stop, GitResult::invalid);
    const auto entry = git(root, {"ls-files", "--stage", "-z", "--", relative.string()}, stop);
    auto source = read_file(root / relative, file_limit);
    if (!source || !readable_utf8(source->bytes) || !entry.ok() || entry.truncated)
      return failed(stop, GitResult::invalid);
    review.request.file = relative;
    review.snapshot = std::move(source->bytes);
    review.executable = source->executable;
    review.staged_entry = entry.output;
  } else if (review.request.operation == GitOperation::commit) {
    if (review.request.message.empty() || review.request.message.size() > 4096 ||
        !readable_utf8(review.request.message)) return failed(stop, GitResult::invalid);
    if (operation_in_progress(root, stop)) return failed(stop, GitResult::in_progress);
    review.index_path = git_path(root, "index", stop);
    auto current = read_file(review.index_path, index_limit);
    if (!current) return failed(stop, GitResult::no_changes);
    TemporaryIndex temporary;
    const auto private_index = temporary.seed(current->bytes);
    if (private_index.empty()) return failed(stop, GitResult::failed);
    auto diff = review.head.empty()
        ? git(root, {"diff", "--cached", "--binary", "--no-renames", "--no-ext-diff",
                     "--no-textconv", "--no-color", "--no-relative"}, stop, private_index)
        : git(root, {"diff", "--cached", "--binary", "--no-renames", "--no-ext-diff",
                     "--no-textconv", "--no-color", "--no-relative", review.head, "--"}, stop, private_index);
    if (!diff.ok() || diff.truncated) return failed(stop, GitResult::invalid);
    if (diff.output.empty()) return failed(stop, GitResult::no_changes);
    review.snapshot = std::move(current->bytes);
    review.evidence = std::move(diff.output);
  } else {
    if (review.head.empty() || !valid_github_repository(review.request.repository))
      return failed(stop, GitResult::invalid);
    review.objects = git_path(root, "objects", stop);
    const auto format = line(git(root, {"rev-parse", "--show-object-format"}, stop));
    if (review.objects.empty() || (format != "sha1" && format != "sha256"))
      return failed(stop, GitResult::unavailable);
    review.sha256 = format == "sha256";
    review.evidence = line(git(root, {"show", "--no-patch", "--format=%s", review.head}, stop));
  }
  return {GitResult::ok, std::move(review)};
}

GitResult apply_git(const GitReview& review, std::optional<GitOperation> approval,
                    const GitPush& push, std::stop_token stop) {
  const auto action = review.request.operation;
  if (!approval || *approval != action) return GitResult::refused;
  if (stop.stop_requested()) return GitResult::canceled;
  const auto& root = review.request.workspace;
  if (!valid_workspace(root, stop) || head(root, stop) != std::optional{review.head} ||
      line(git(root, {"symbolic-ref", "-q", "HEAD"}, stop)) != review.branch)
    return stop.stop_requested() ? GitResult::canceled : GitResult::stale;
  if (action == GitOperation::push) {
    if (git_path(root, "objects", stop) != review.objects)
      return stop.stop_requested() ? GitResult::canceled : GitResult::stale;
    return push ? push(review, stop) : GitResult::unavailable;
  }
  if (action == GitOperation::stage) {
    const auto relative = selected_file(root, review.request.file);
    if (relative.empty()) return GitResult::stale;
    const auto ignored = git(root, {"check-ignore", "--quiet", "--", "./" + relative.string()}, stop);
    if (ignored.exit_code != 1) return failed(stop, GitResult::stale).result;
    auto current = read_file(root / relative, file_limit);
    const auto entry = git(root, {"ls-files", "--stage", "-z", "--", relative.string()}, stop);
    if (!current || current->bytes != review.snapshot ||
        current->executable != review.executable || !entry.ok() || entry.output != review.staged_entry)
      return stop.stop_requested() ? GitResult::canceled : GitResult::stale;
    auto hash = git(root, {"hash-object", "-w", "--no-filters", "--stdin"}, stop, {}, review.snapshot);
    if (!hash.ok()) return process_status(hash);
    const auto oid = line(std::move(hash));
    if (!valid_oid(oid)) return GitResult::failed;
    const std::string mode = review.executable ? "100755" : "100644";
    auto update = git(root, {"update-index", "--add", "--cacheinfo",
        mode + "," + oid + "," + relative.string()}, stop);
    if (update.canceled) {
      const auto saved = git(root, {"ls-files", "--stage", "-z", "--", relative.string()}, {});
      if (saved.ok() && saved.output.starts_with(mode + " " + oid + " 0\t"))
        return GitResult::ok;
    }
    return process_status(update);
  }
  if (operation_in_progress(root, stop)) return failed(stop, GitResult::in_progress).result;
  auto current = read_file(git_path(root, "index", stop), index_limit);
  if (!current || current->bytes != review.snapshot) return failed(stop, GitResult::stale).result;
  TemporaryIndex temporary;
  const auto private_index = temporary.seed(review.snapshot);
  if (private_index.empty()) return GitResult::failed;
  auto written = git(root, {"write-tree"}, stop, private_index);
  if (!written.ok()) return process_status(written);
  const auto tree = line(std::move(written));
  if (!valid_oid(tree)) return GitResult::failed;
  auto commit = review.head.empty()
      ? git(root, {"commit-tree", tree, "-F", "-"}, stop, {}, review.request.message)
      : git(root, {"commit-tree", tree, "-p", review.head, "-F", "-"}, stop, {}, review.request.message);
  if (!commit.ok()) return process_status(commit);
  const auto oid = line(std::move(commit));
  if (!valid_oid(oid)) return GitResult::failed;
  const auto advanced = git(root, {"update-ref", "-m", "Plainroot IDE commit", review.branch, oid, review.head}, stop);
  if (advanced.canceled && line(git(root, {"rev-parse", "--verify", review.branch}, {})) == oid)
    return GitResult::ok;
  return process_status(advanced);
}

}  // namespace plainroot::ide
