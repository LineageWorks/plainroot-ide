#include "patch_review.hpp"
#include "document_owner.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace plainroot::ide;

namespace {

void check(bool condition, const char* why) {
  if (!condition) throw std::runtime_error(why);
}

void put(const fs::path& path, std::string_view text) {
  std::ofstream f(path, std::ios::binary);
  f << text;
  f.close();
  check(static_cast<bool>(f), "write fixture");
}

std::string get(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

struct Workspace {
  Workspace() {
    char name[] = "/tmp/plainroot-review.XXXXXX";
    auto* created = mkdtemp(name);
    check(created != nullptr, "create temporary workspace");
    path = created;
    root = open(created, O_PATH | O_DIRECTORY | O_CLOEXEC);
    check(root >= 0, "open directory lease");
    fs::create_directory(path / "src");
  }
  ~Workspace() {
    close(root);
    std::error_code error;
    fs::remove_all(path, error);
  }
  fs::path path;
  int root = -1;
};

}  // namespace

int main() {
  try {
    Workspace w;
    const auto one = w.path / "src/one.txt";
    const auto two = w.path / "-two.txt";
    const auto extra = w.path / "extra.txt";
    const std::string first = "café\nold\nkeep\n";
    const std::string second = "two\n";
    put(one, first);
    put(two, second);
    put(extra, "manual work\n");
    check(chmod(one.c_str(), 0750) == 0, "set executable permissions");
    const auto one_sum = patch_sha256(first);
    const auto two_sum = patch_sha256(second);
    const std::string json = R"({"version":1,"files":[{"path":"src/one.txt","sha256":")" + one_sum +
        R"(","hunks":[{"offset":6,"before":"old","after":"new"},{"offset":10,"before":"keep","after":"omit"}]},)" +
        R"({"path":"-two.txt","sha256":")" + two_sum +
        R"(","hunks":[{"offset":0,"before":"two","after":"second"}]}]})";
    check(document_owner("settings.json", R"({"version":1,"next_id":1,"nodes":[]})") == DocumentOwner::designer &&
          document_owner("diagram.json", R"({"schemaVersion":1,"documentId":"fixture","views":[]})") == DocumentOwner::modeler &&
          document_owner("generic.json", R"({"version":1})") == DocumentOwner::none,
          "recognize the document owner from suffix or saved format metadata");
    const auto proposal = parse_patch_proposal(json);
    check(proposal.has_value(), "parse a two-file proposal");
    check(inspect_patch(w.root, *proposal).status == PatchStatus::ready, "verify exact fixture bases");
    check(get(one) == first && get(two) == second, "inspection is read-only");
    auto escaped = json;
    escaped.replace(escaped.find("src/one.txt"), 11, "../one.txt");
    check(!parse_patch_proposal(escaped), "reject parent traversal");
    auto invalid_utf8 = *proposal;
    invalid_utf8.files[0].hunks[0].offset = 4;
    check(inspect_patch(w.root, invalid_utf8).status == PatchStatus::invalid, "reject a UTF-8 split");
    const std::string design = R"({"version":1,"next_id":1,"nodes":[]})";
    put(w.path / "settings.json", design);
    auto owned = *proposal;
    owned.files[0] = {"settings.json", patch_sha256(design), {{11, "1", "2"}}};
    check(inspect_patch(w.root, owned).status == PatchStatus::invalid,
          "ordinary patches leave owner-managed design documents to Designer");
    auto linked = *proposal;
    fs::create_symlink(one, w.path / "linked.txt");
    linked.files[0].relative = "linked.txt";
    check(inspect_patch(w.root, linked).status == PatchStatus::invalid, "refuse symbolic links");

    const auto selected = std::vector<bool>{true, false, true};
    put(two, "external edit\n");
    check(apply_patch_review(w.root, *proposal, selected).status == PatchStatus::stale &&
          get(one) == first && get(two) == "external edit\n", "stale bases leave both files intact");
    put(two, second);
    std::stop_source cancellation;
    auto canceled = apply_patch_review(w.root, *proposal, selected, cancellation.get_token(),
        [&](size_t index) { if (index == 1) cancellation.request_stop(); });
    check(canceled.status == PatchStatus::canceled && get(one) == first && get(two) == second,
          "cancel between swaps and restore the first edit");
    auto rollback = apply_patch_review(w.root, *proposal, selected, {},
        [&](size_t index) { if (index == 1) put(two, "newer edit\n"); });
    check(rollback.status == PatchStatus::stale && get(one) == first && get(two) == "newer edit\n",
          "restore the first edit and leave newly written second content alone");
    put(two, second);
    auto denied = apply_patch_review(w.root, *proposal, selected, {},
        [&](size_t index) {
          if (index != 1) return;
          for (const auto& entry : fs::directory_iterator(w.path))
            if (entry.path().filename().string().starts_with(".plainroot-review-"))
              fs::remove(entry.path());
        });
    check(denied.status == PatchStatus::failed && get(one) == first && get(two) == second,
          "restore the first file if the second replacement cannot be installed");
    auto recovery = apply_patch_review(w.root, *proposal, selected, {},
        [&](size_t index) {
          if (index == 1) {
            put(one, "a newer first edit\n");
            put(two, "a newer second edit\n");
          }
        });
    check(recovery.status == PatchStatus::recovery && recovery.backups.size() == 1 &&
          get(w.path / recovery.backups.front()) == first && get(one) == "a newer first edit\n" &&
          get(two) == "a newer second edit\n", "retain an original backup when rollback conflicts");
    put(one, first);
    put(two, second);
    const auto applied = apply_patch_review(w.root, *proposal, selected);
    check(applied.status == PatchStatus::applied && get(one) == "café\nnew\nkeep\n" &&
          get(two) == "second\n" && get(extra) == "manual work\n",
          "apply only the accepted hunks and leave unrelated files alone");
    struct stat info{};
    check(!stat(one.c_str(), &info) && (info.st_mode & 0777) == 0750, "keep source permissions");
    check(apply_patch_review(w.root, *proposal, {false, false, false}).status == PatchStatus::rejected &&
          get(one) == "café\nnew\nkeep\n", "rejecting every hunk leaves source unchanged");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
