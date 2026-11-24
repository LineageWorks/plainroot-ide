#include "workbench.hpp"

#include <plainroot/core/filesystem.hpp>
#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <glib.h>

#include <algorithm>
#include <fcntl.h>
#include <unistd.h>

namespace plainroot::ide {
namespace {

void label(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

std::shared_ptr<int> copy_lease(int lease) {
  return {new int(fcntl(lease, F_DUPFD_CLOEXEC, 0)), [](int* opened) {
    if (*opened >= 0) close(*opened);
    delete opened;
  }};
}

std::string visible_bytes(std::string_view text) {
  std::string output;
  for (size_t p = 0; p < text.size();) {
    const char* start = text.data() + p;
    const auto character = g_utf8_get_char(start);
    const auto count = static_cast<size_t>(g_utf8_next_char(start) - start);
    if ((g_unichar_iscntrl(character) && character != '\n' && character != '\t') ||
        g_unichar_type(character) == G_UNICODE_FORMAT) {
      char escaped[16];
      g_snprintf(escaped, sizeof(escaped), "\\u{%04X}", character);
      output += escaped;
    } else output.append(start, count);
    p += count;
  }
  return output;
}

const char* result_text(PatchStatus result) {
  switch (result) {
    case PatchStatus::ready: return _("Review each proposed change.");
    case PatchStatus::invalid: return _("This proposal contains an unsupported edit.");
    case PatchStatus::stale: return _("A source file changed. Request a new proposal.");
    case PatchStatus::failed: return _("The proposal could not be applied.");
    case PatchStatus::applied: return _("Approved edits were applied.");
    case PatchStatus::rejected: return _("All hunks were rejected.");
    case PatchStatus::canceled: return _("Proposal canceled.");
    case PatchStatus::recovery: return _("Some edits need manual recovery. Original backups were kept.");
  }
  return "";
}

}  // namespace

void Workbench::make_review_panel(plainroot_ui_widget* navigation) {
  const std::string_view title = _("Review Edits");
  review_.open = button(navigation, title.data(), [this] {
    show(Page::review);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        review_.import, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  review_.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, review_.panel);
  auto* toolbar = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(review_.panel, toolbar);
  review_.owner = button(toolbar, _("Open in Designer"), [this] { open_in_document_owner(); });
  review_.import = button(toolbar, _("Import Proposal"), [this] { choose_patch_proposal(); });
  review_.previous = button(toolbar, _("Previous Hunk"), [this] {
    if (review_.current > 0) {
      --review_.current;
      refresh_review();
    }
  });
  review_.next = button(toolbar, _("Next Hunk"), [this] {
    if (review_.current + 1 < review_.decisions.size()) {
      ++review_.current;
      refresh_review();
    }
  });
  review_.accept = button(toolbar, _("Accept Hunk"), [this] { decide_patch_hunk(1); });
  review_.reject = button(toolbar, _("Reject Hunk"), [this] { decide_patch_hunk(-1); });
  review_.apply = button(toolbar, _("Apply Approved Edits"), [this] { apply_review(); });
  review_.cancel = button(toolbar, _("Cancel Proposal"), [this] {
    if (review_.busy) process_.request_stop();
    else {
      review_.proposal.reset();
      review_.decisions.clear();
      review_.result = PatchResult{PatchStatus::canceled};
      refresh_review();
    }
  });
  review_.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  review_.path = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
  (void)plainroot_ui_widget_set_text_direction_v1(review_.path, PLAINROOT_UI_TEXT_LTR);
  review_.decision = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
  append(review_.panel, review_.message);
  append(review_.panel, review_.path);
  append(review_.panel, review_.decision);
  review_.content = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(review_.panel, review_.content);
}

void Workbench::open_in_document_owner() {
  const auto* executable = owner_program(document_owner_);
  if (!executable || !document_ || root_.empty() || !can_leave()) return;
  const auto* path = plainroot_editor_document_path_v1(document_.get());
  char* argv[] = {const_cast<char*>(executable), const_cast<char*>(path), nullptr};
  GError* error = nullptr;
  const auto flags = static_cast<GSpawnFlags>(
      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
  if (g_spawn_async(root_.c_str(), argv, nullptr, flags, nullptr, nullptr, nullptr, &error))
    status(_("Opened in the document's application."));
  else {
    status(document_owner_ == DocumentOwner::designer
        ? _("Plainroot Designer is unavailable.") : _("Plainroot Modeler is unavailable."));
    g_clear_error(&error);
  }
}

void Workbench::choose_patch_proposal() {
  if (!window_ || root_.empty() || review_.busy || process_active_ || choosing_ || debug_.active) return;
  plainroot_toolkit_file_chooser_options_v1 options{};
  options.struct_size = sizeof(options);
  options.mode = PLAINROOT_TOOLKIT_FILE_CHOOSER_OPEN_FILES;
  options.title_utf8 = _("Import Proposal");
  options.title_length = std::char_traits<char>::length(options.title_utf8);
  options.initial_folder_bytes = root_.c_str();
  options.initial_folder_length = root_.native().size();
  review_.chooser_workspace = generation_;
  choosing_ = plainroot_toolkit_window_show_file_chooser_v1(window_, &options,
      [](void* data, plainroot_toolkit_window*, plainroot_toolkit_file_chooser_result_v1 result,
         const plainroot_toolkit_file_selection_v1* selection, uint32_t count, const char*) {
        auto& self = *static_cast<Workbench*>(data);
        self.choosing_ = false;
        if (self.review_.chooser_workspace != self.generation_) return;
        if (result == PLAINROOT_TOOLKIT_FILE_CHOOSER_ACCEPTED && count == 1 &&
            selection && selection[0].local_path_bytes && selection[0].local_path_length)
          self.load_patch_proposal(Path(std::string(selection[0].local_path_bytes, selection[0].local_path_length)));
        else if (result != PLAINROOT_TOOLKIT_FILE_CHOOSER_CANCELLED)
          self.status(_("Choose an accessible local proposal file."));
      }, this) == PLAINROOT_TOOLKIT_RESULT_OK;
  if (!choosing_) status(_("Unable to open the file chooser."));
}

void Workbench::load_patch_proposal(Path path) {
  if (root_.empty() || review_.busy || process_active_ || debug_.active) return;
  const auto lease = copy_lease(root_lease_);
  review_.proposal.reset();
  review_.decisions.clear();
  review_.result.reset();
  review_.busy = process_active_ = true;
  refresh_review();
  process_ = std::jthread([this, path = std::move(path), lease, generation = generation_](std::stop_token stop) {
    PatchResult result{PatchStatus::invalid};
    std::optional<PatchProposal> proposal;
    try {
      plainroot::core::filesystem::Metadata metadata;
      plainroot::core::filesystem::Buffer buffer;
      if (*lease >= 0 &&
          plainroot::core::filesystem::stat(path.string(), metadata) == PLAINROOT_CORE_FS_OK &&
          metadata.kind == PLAINROOT_CORE_FS_ENTRY_REGULAR_FILE &&
          plainroot::core::filesystem::read_utf8(path.string(), buffer, {.maximum_bytes = patch_proposal_limit}) ==
              PLAINROOT_CORE_FS_OK) {
        proposal = parse_patch_proposal(buffer.text());
        if (proposal) result = inspect_patch(*lease, *proposal, stop);
      }
    } catch (...) { result = {PatchStatus::failed}; }
    if (stop.stop_requested()) result = {PatchStatus::canceled};
    post([this, generation, result = std::move(result), proposal = std::move(proposal)] () mutable {
      review_.busy = process_active_ = false;
      if (generation != generation_) {
        refresh_review();
        return;
      }
      review_.result = result;
      if (result.status == PatchStatus::ready && proposal) {
        review_.current = 0;
        for (const auto& file : proposal->files)
          review_.decisions.insert(review_.decisions.end(), file.hunks.size(), 0);
        review_.proposal = std::move(proposal);
      }
      refresh_review();
    });
  });
}

void Workbench::decide_patch_hunk(int decision) {
  if (review_.busy || !review_.proposal || review_.current >= review_.decisions.size()) return;
  review_.decisions[review_.current] = decision;
  refresh_review();
}

void Workbench::apply_review() {
  if (!review_.proposal || review_.busy || process_active_ || debug_.active || !can_leave() ||
      std::ranges::any_of(review_.decisions, [](int decision) { return decision == 0; })) return;
  std::vector<bool> mask;
  for (const auto decision : review_.decisions) mask.push_back(decision > 0);
  if (std::ranges::none_of(mask, [](bool accepted) { return accepted; })) {
    review_.result = PatchResult{PatchStatus::rejected};
    review_.proposal.reset();
    review_.decisions.clear();
    refresh_review();
    return;
  }
  const auto lease = copy_lease(root_lease_);
  auto proposal = std::move(*review_.proposal);
  const Path selected = document_ ? Path(plainroot_editor_document_path_v1(document_.get())) : Path{};
  const auto relative = selected.lexically_relative(root_);
  const bool reload = std::ranges::any_of(proposal.files,
      [&](const auto& file) { return file.relative == relative; });
  review_.busy = review_.applying = process_active_ = true;
  refresh_review();
  process_ = std::jthread(
      [this, lease, generation = generation_, proposal = std::move(proposal), mask = std::move(mask),
       selected, reload](std::stop_token stop) {
        PatchResult result{PatchStatus::failed};
        try {
          if (*lease >= 0) result = apply_patch_review(*lease, proposal, mask, stop);
        } catch (...) {}
        post([this, generation, result = std::move(result), selected, reload] {
          review_.busy = review_.applying = process_active_ = false;
          if (generation != generation_) {
            refresh_review();
            return;
          }
          review_.result = result;
          review_.proposal.reset();
          review_.decisions.clear();
          refresh_review();
          if (reload && result.status == PatchStatus::applied) open_file(selected, 0, {}, true);
        });
      });
}

void Workbench::update_review_controls() {
  const auto enabled = [](plainroot_ui_widget* widget, bool value) {
    (void)plainroot_ui_widget_set_enabled_v1(widget, value);
  };
  const bool ready = !root_.empty();
  const bool editing = review_.proposal && !review_.busy;
  const bool owner = ready && document_owner_ != DocumentOwner::none;
  (void)plainroot_ui_widget_set_visible_v1(review_.owner, owner);
  enabled(review_.owner, owner && !opening_ && !saving_ && !review_.applying &&
      !plainroot_editor_document_dirty_v1(document_.get()));
  label(review_.owner, document_owner_ == DocumentOwner::modeler ? _("Open in Modeler") : _("Open in Designer"));
  enabled(review_.open, ready);
  enabled(review_.import, ready && !review_.busy && !process_active_ && !debug_.active);
  enabled(review_.previous, editing && review_.current != 0);
  enabled(review_.next, editing && review_.current + 1 < review_.decisions.size());
  enabled(review_.accept, editing);
  enabled(review_.reject, editing);
  enabled(review_.apply, editing && !process_active_ && !debug_.active && !opening_ && !saving_ &&
      (!document_ || !plainroot_editor_document_dirty_v1(document_.get())) &&
      std::ranges::all_of(review_.decisions, [](int decision) { return decision != 0; }));
  enabled(review_.cancel, review_.busy || editing);
}

void Workbench::refresh_review() {
  std::string message;
  if (review_.busy) message = review_.applying ? _("Applying approved edits…") : _("Checking proposal…");
  else if (review_.result) message = result_text(review_.result->status);
  else message = _("Import a local edit proposal to review changes.");
  label(review_.message, message);
  label(review_.path, "");
  label(review_.decision, "");
  std::string preview;
  if (review_.proposal && !review_.busy) {
    size_t index = review_.current;
    for (const auto& file : review_.proposal->files) {
      if (index >= file.hunks.size()) {
        index -= file.hunks.size();
        continue;
      }
      const auto& hunk = file.hunks[index];
      label(review_.path, display_text(file.relative.string()) + " · " +
          std::to_string(review_.current + 1) + "/" + std::to_string(review_.decisions.size()) +
          " @ " + std::to_string(hunk.offset));
      const auto decision = review_.decisions[review_.current];
      label(review_.decision, decision > 0 ? _("Hunk accepted.") :
          decision < 0 ? _("Hunk rejected.") : _("Hunk awaiting review."));
      preview = std::string(_("Before")) + "\n" + visible_bytes(hunk.before) + "\n\n" + _("After") + "\n" + visible_bytes(hunk.after);
      break;
    }
  } else if (review_.result) {
    label(review_.path, display_text(review_.result->path.string()));
    for (const auto& backup : review_.result->backups) preview += backup.string() + "\n";
  }
  if (review_.text) {
    (void)plainroot_ui_widget_destroy_subtree_v1(review_.text);
    review_.text = nullptr;
  }
  if (!preview.empty()) {
    const auto text = display_text(preview);
    review_.text = plainroot_ui_code_block_create_v1(context_, text.data(), text.size(), 0, 12, 1);
    append(review_.content, review_.text);
  }
  update();
}

}  // namespace plainroot::ide
