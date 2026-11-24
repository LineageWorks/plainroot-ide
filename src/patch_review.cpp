#include "patch_review.hpp"
#include "document_owner.hpp"

#include <glib.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace plainroot::ide {
namespace {

namespace fs = std::filesystem;

class Fd {
 public:
  explicit Fd(int fd = -1) : fd_(fd) {}
  ~Fd() { if (fd_ >= 0) close(fd_); }
  Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  Fd& operator=(Fd&& other) noexcept {
    std::swap(fd_, other.fd_);
    return *this;
  }
  explicit operator bool() const { return fd_ >= 0; }
  int get() const { return fd_; }

 private:
  int fd_;
};

bool same_inode(const struct stat& a, const struct stat& b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

Fd parent_at(int root, const fs::path& relative) {
  if (relative.empty() || relative.is_absolute()) return Fd();
  auto parent = Fd(openat(root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  for (const auto& part : relative.parent_path()) {
    if (part == "." || part == ".." || part == ".git") return Fd();
    parent = Fd(openat(parent.get(), part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!parent) return Fd();
  }
  return parent;
}

struct Image {
  struct stat metadata{};
  std::string bytes;
};

std::optional<Image> read_image(int parent, const fs::path& name) {
  if (name.empty() || name.has_parent_path() || name == "." || name == ".." || name == ".git")
    return {};
  Fd fd(openat(parent, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  Image image;
  auto& info = image.metadata;
  if (!fd || fstat(fd.get(), &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1 ||
      info.st_size < 0 || static_cast<uint64_t>(info.st_size) > patch_document_limit)
    return {};
  std::array<char, 8192> chunk;
  for (;;) {
    const auto got = read(fd.get(), chunk.data(), chunk.size());
    if (!got) break;
    if (got < 0) {
      if (errno == EINTR) continue;
      return {};
    }
    if (static_cast<size_t>(got) > patch_document_limit - image.bytes.size()) return {};
    image.bytes.append(chunk.data(), got);
  }
  struct stat after{};
  if (fstat(fd.get(), &after) || after.st_ctim.tv_sec != info.st_ctim.tv_sec ||
      after.st_ctim.tv_nsec != info.st_ctim.tv_nsec)
    return {};
  return image;
}

bool boundary(std::string_view text, size_t pos) {
  return pos <= text.size() &&
      (pos == text.size() || (static_cast<unsigned char>(text[pos]) & 0xc0) != 0x80);
}

PatchStatus validate(const Image& image, const PatchFile& file) {
  if (image.bytes.contains('\0') || !g_utf8_validate(image.bytes.data(), image.bytes.size(), nullptr) ||
      image.metadata.st_uid != geteuid() || (image.metadata.st_mode & 07000) || document_owner(file.relative.native(), image.bytes) != DocumentOwner::none)
    return PatchStatus::invalid;
  if (patch_sha256(image.bytes) != file.sha256) return PatchStatus::stale;
  size_t end = 0;
  for (const auto& hunk : file.hunks) {
    if (hunk.offset < end || !boundary(image.bytes, hunk.offset) ||
        hunk.before.size() > image.bytes.size() - hunk.offset)
      return PatchStatus::invalid;
    end = hunk.offset + hunk.before.size();
    if (!boundary(image.bytes, end) || image.bytes.compare(hunk.offset, hunk.before.size(), hunk.before) != 0 ||
        hunk.after.contains('\0') || !g_utf8_validate(hunk.after.data(), hunk.after.size(), nullptr))
      return PatchStatus::invalid;
  }
  return PatchStatus::ready;
}

struct Temporary {
  Temporary(int parent, std::string name) : parent(parent), name(std::move(name)) {}
  ~Temporary() { if (remove) unlinkat(parent, name.c_str(), 0); }
  int parent;
  std::string name;
  bool remove = false;
};

struct Prepared {
  Fd parent;
  fs::path relative;
  fs::path name;
  Image base;
  std::string replacement;
  struct stat replacement_info{};
  std::unique_ptr<Temporary> temporary;
  bool exchanged = false;
};

bool prepare(Prepared& entry) {
  const std::unique_ptr<gchar, decltype(&g_free)> id(g_uuid_string_random(), g_free);
  if (!id) return false;
  entry.temporary = std::make_unique<Temporary>(entry.parent.get(), std::string(".plainroot-review-") + id.get());
  auto& temp = *entry.temporary;
  Fd file(openat(temp.parent, temp.name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
  if (!file) return false;
  temp.remove = true;
  const auto mode = entry.base.metadata.st_mode & 0777;
  if (fchown(file.get(), static_cast<uid_t>(-1), entry.base.metadata.st_gid) ||
      fchmod(file.get(), mode) || fstat(file.get(), &entry.replacement_info))
    return false;
  std::string_view bytes = entry.replacement;
  while (!bytes.empty()) {
    const auto count = write(file.get(), bytes.data(), bytes.size());
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
    bytes.remove_prefix(static_cast<size_t>(count));
  }
  return fsync(file.get()) == 0;
}

bool exchange(Prepared& entry) {
  return renameat2(entry.parent.get(), entry.name.c_str(), entry.parent.get(),
                   entry.temporary->name.c_str(), RENAME_EXCHANGE) == 0;
}

bool matches(int parent, const fs::path& name, const struct stat& metadata, std::string_view bytes) {
  const auto actual = read_image(parent, name);
  return actual && same_inode(actual->metadata, metadata) && actual->bytes == bytes &&
      actual->metadata.st_mode == metadata.st_mode && actual->metadata.st_gid == metadata.st_gid &&
      actual->metadata.st_uid == metadata.st_uid;
}

bool same_parent(int root, const Prepared& entry) {
  const auto reopened = parent_at(root, entry.relative);
  struct stat saved{}, current{};
  return reopened && !fstat(entry.parent.get(), &saved) && !fstat(reopened.get(), &current) &&
      same_inode(saved, current);
}

fs::path backup_location(const Prepared& file) {
  const auto descriptor = "/proc/self/fd/" + std::to_string(file.parent.get());
  std::error_code error;
  const auto parent = fs::read_symlink(descriptor, error);
  return (error ? file.relative.parent_path() : parent) / file.temporary->name;
}

void rollback(std::vector<Prepared>& files, int root, PatchResult& result) {
  for (auto it = files.rbegin(); it != files.rend(); ++it) {
    auto& file = *it;
    if (!file.exchanged) continue;
    const auto& undo = file.temporary->name;
    if (same_parent(root, file) &&
        matches(file.parent.get(), file.name, file.replacement_info, file.replacement) && exchange(file)) {
      if (matches(file.parent.get(), undo, file.replacement_info, file.replacement)) {
        file.temporary->remove = true;
        file.exchanged = false;
        continue;
      }
      // A concurrent writer changed the destination during rollback.
      // Put its file back when the restored destination is still ours.
      const auto restored = read_image(file.parent.get(), file.name);
      if (restored && same_inode(restored->metadata, file.base.metadata)) (void)exchange(file);
    }
    result.status = PatchStatus::recovery;
    file.temporary->remove = false;
    result.backups.push_back(backup_location(file));
  }
}

}  // namespace

PatchResult inspect_patch(int root, const PatchProposal& proposal, std::stop_token stop) {
  for (const auto& file : proposal.files) {
    if (stop.stop_requested()) return {PatchStatus::canceled};
    const auto parent = parent_at(root, file.relative);
    const auto image = parent ? read_image(parent.get(), file.relative.filename()) : std::nullopt;
    if (!image) return {PatchStatus::invalid, file.relative};
    const auto valid = validate(*image, file);
    if (valid != PatchStatus::ready) return {valid, file.relative};
  }
  return {PatchStatus::ready};
}

PatchResult apply_patch_review(int root, const PatchProposal& proposal, const std::vector<bool>& approved,
                               std::stop_token stop, const std::function<void(size_t)>& before_install) {
  size_t count = 0;
  for (const auto& file : proposal.files) count += file.hunks.size();
  if (!count || count != approved.size()) return {PatchStatus::invalid};
  if (stop.stop_requested()) return {PatchStatus::canceled};
  if (std::ranges::none_of(approved, [](bool accept) { return accept; })) return {PatchStatus::rejected};
  std::vector<Prepared> prepared;
  prepared.reserve(proposal.files.size());
  size_t index = 0;
  for (const auto& file : proposal.files) {
    if (stop.stop_requested()) return {PatchStatus::canceled};
    const auto begin = index;
    index += file.hunks.size();
    if (std::none_of(approved.begin() + begin, approved.begin() + index, [](bool accept) { return accept; }))
      continue;
    auto parent = parent_at(root, file.relative);
    auto name = file.relative.filename();
    auto image = parent ? read_image(parent.get(), name) : std::nullopt;
    if (!image) return {PatchStatus::stale, file.relative};
    const auto valid = validate(*image, file);
    if (valid != PatchStatus::ready) return {valid, file.relative};
    auto& entry = prepared.emplace_back(Prepared{
        std::move(parent), file.relative, std::move(name), std::move(*image), {}, {}, {}, false});
    size_t consumed = 0;
    for (size_t h = 0; h < file.hunks.size(); ++h) {
      if (!approved[begin + h]) continue;
      const auto& hunk = file.hunks[h];
      entry.replacement.append(entry.base.bytes, consumed, hunk.offset - consumed);
      entry.replacement += hunk.after;
      consumed = hunk.offset + hunk.before.size();
    }
    entry.replacement.append(entry.base.bytes, consumed);
    if (entry.replacement.size() > patch_document_limit || document_owner(file.relative.native(), entry.replacement) != DocumentOwner::none)
      return {PatchStatus::invalid, file.relative};
    if (!prepare(entry)) return {PatchStatus::failed, file.relative};
  }
  PatchResult result{PatchStatus::applied};
  result.backups.reserve(prepared.size());
  for (size_t i = 0; i < prepared.size(); ++i) {
    auto& file = prepared[i];
    try {
      if (before_install) before_install(i);
    } catch (...) {
      result = {PatchStatus::failed, file.relative};
      rollback(prepared, root, result);
      return result;
    }
    if (stop.stop_requested()) result.status = PatchStatus::canceled;
    else if (!same_parent(root, file) ||
             !matches(file.parent.get(), file.name, file.base.metadata, file.base.bytes))
      result = {PatchStatus::stale, file.relative};
    else if (!exchange(file)) result = {PatchStatus::failed, file.relative};
    else {
      file.exchanged = true;
      file.temporary->remove = false;
      if (!matches(file.parent.get(), file.temporary->name, file.base.metadata, file.base.bytes))
        result = {PatchStatus::stale, file.relative};
    }
    if (result.status != PatchStatus::applied) {
      rollback(prepared, root, result);
      return result;
    }
  }
  for (auto& file : prepared) file.temporary->remove = true;
  return result;
}

}  // namespace plainroot::ide
