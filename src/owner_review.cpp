#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <glib.h>

#include <unistd.h>

namespace plainroot::ide {
namespace {

void label(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

void shown(plainroot_ui_widget* widget, bool value) {
  (void)plainroot_ui_widget_set_visible_v1(widget, value);
}

void enabled(plainroot_ui_widget* widget, bool value) {
  (void)plainroot_ui_widget_set_enabled_v1(widget, value);
}

const char* decision_text(OwnerDecision result) {
  switch (result) {
    case OwnerDecision::pending: return _("Review the proposal in its owning application.");
    case OwnerDecision::accepted: return _("The owner accepted the proposal.");
    case OwnerDecision::rejected: return _("The owner rejected the proposal.");
    case OwnerDecision::stale: return _("The owner document changed. Read a new selection.");
    case OwnerDecision::invalid: return _("The owner found an invalid edit.");
  }
  return "";
}

const char* error_text(ChannelStatus status) {
  switch (status) {
    case ChannelStatus::closed: return _("The owner session is closed or still opening.");
    case ChannelStatus::unavailable: return _("The owner connection is unavailable.");
    case ChannelStatus::ineligible: return _("The owner does not expose the required document tools.");
    case ChannelStatus::rejected: return _("The owner declined this request.");
    case ChannelStatus::canceled: return _("The document request was canceled.");
    case ChannelStatus::timed_out: return _("The owner did not respond in time.");
    default: return _("The owner returned an unsupported response.");
  }
}

std::string document_id(const OwnerDocumentId& id) {
  if (const auto* number = std::get_if<json_int_t>(&id)) return std::to_string(*number);
  return display_text(std::get<std::string>(id));
}

}  // namespace

Workbench::OwnerEndpoint::~OwnerEndpoint() {
  if (socket.empty()) return;
  (void)unlink(socket.c_str());
  (void)rmdir(socket.parent_path().c_str());
}

void Workbench::make_owner_panel() {
  const std::string_view title = _("Document Review");
  owner_review_.panel = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 0.72F);
  append(work_area_, owner_review_.panel);
  auto* panel = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(owner_review_.panel, panel);
  auto* toolbar = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(panel, toolbar);
  owner_review_.read = button(toolbar, _("Read Owner Selection"), [this] { request_owner(OwnerAction::read); });
  owner_review_.next_page = button(toolbar, _("Next Page"), [this] {
    if (owner_review_.selection && owner_review_.selection->next)
      request_owner(OwnerAction::read, *owner_review_.selection->next);
  });
  owner_review_.check = button(toolbar, _("Check Owner Decision"), [this] { request_owner(OwnerAction::status); });
  owner_review_.cancel = button(toolbar, _("Cancel Draft"), [this] {
    if (!owner_review_.draft || owner_review_.attempted || owner_review_.busy) return;
    owner_review_.draft.reset();
    owner_review_.message = _("Document draft canceled.");
    refresh_owner_review();
  });
  owner_review_.disconnect = button(toolbar, _("Disconnect"), [this] {
    if (owner_review_.busy) return;
    clear_owner_review();
    show(Page::review);
    update();
  });
  owner_review_.source = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
  (void)plainroot_ui_widget_set_text_direction_v1(owner_review_.source, PLAINROOT_UI_TEXT_LTR);
  owner_review_.status = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(panel, owner_review_.source);
  append(panel, owner_review_.status);
  auto* choices = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(panel, choices);
  owner_review_.previous = button(choices, _("Previous Item"), [this] {
    if (!owner_review_.index) return;
    --owner_review_.index;
    refresh_owner_review();
  });
  owner_review_.next = button(choices, _("Next Item"), [this] {
    if (!owner_review_.selection || owner_review_.index + 1 >= owner_review_.selection->items.size()) return;
    ++owner_review_.index;
    refresh_owner_review();
  });
  const std::string_view name = _("Proposed Name");
  owner_review_.name = plainroot_ui_text_field_create_v1(context_, "", 0, name.data(), name.size(), 160, 0, nullptr, nullptr);
  (void)plainroot_ui_widget_set_accessible_name_v1(owner_review_.name, name.data(), name.size());
  append(panel, owner_review_.name);
  auto* draft = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(panel, draft);
  owner_review_.prepare = button(draft, _("Prepare Rename"), [this] { prepare_owner_rename(); });
  owner_review_.submit = button(draft, _("Send to Owner"), [this] { request_owner(OwnerAction::submit); });
  owner_review_.content = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(panel, owner_review_.content);
}

void Workbench::open_document_review() {
  if (root_.empty() || process_active_ || debug_.active) return;
  const auto* executable = owner_program(document_owner_);
  const Path file = document_ ? Path(plainroot_editor_document_path_v1(document_.get())) : Path{};
  if (owner_review_.endpoint) {
    show(Page::owner);
    return;
  }
  if (!executable || file.empty() || !can_leave()) return;
  auto endpoint = std::make_shared<OwnerEndpoint>();
  std::string pattern = "/tmp/plainroot-owner.XXXXXX";
  const auto* directory = mkdtemp(pattern.data());
  if (!directory) {
    status(_("Unable to start a private owner session."));
    return;
  }
  endpoint->kind = document_owner_;
  endpoint->file = file;
  endpoint->socket = Path(directory) / "agent.sock";
  char* argv[] = {const_cast<char*>(executable), const_cast<char*>("--agent-socket"),
                  const_cast<char*>(endpoint->socket.c_str()), const_cast<char*>(file.c_str()), nullptr};
  GError* error = nullptr;
  const auto flags = static_cast<GSpawnFlags>(
      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
  if (!g_spawn_async(root_.c_str(), argv, nullptr, flags, nullptr, nullptr, nullptr, &error)) {
    status(document_owner_ == DocumentOwner::designer
        ? _("Plainroot Designer is unavailable.") : _("Plainroot Modeler is unavailable."));
    g_clear_error(&error);
    return;
  }
  owner_review_.endpoint = std::move(endpoint);
  owner_review_.message = _("Read a selection from the owner window.");
  refresh_owner_review();
  show(Page::owner);
}

void Workbench::clear_owner_review() {
  owner_review_.endpoint.reset();
  owner_review_.selection.reset();
  owner_review_.draft.reset();
  owner_review_.decision.reset();
  owner_review_.attempted = false;
  owner_review_.index = 0;
  owner_review_.message.clear();
  label(owner_review_.name, "");
  refresh_owner_review();
}

void Workbench::prepare_owner_rename() {
  if (owner_review_.busy || owner_review_.draft || !owner_review_.selection) return;
  const char* text = nullptr;
  uint32_t size = 0;
  if (plainroot_ui_text_field_get_text_v1(owner_review_.name, &text, &size) != PLAINROOT_UI_RESULT_OK || !text) return;
  owner_review_.draft = draft_owner_rename(*owner_review_.selection, owner_review_.index, std::string_view(text, size));
  owner_review_.decision.reset();
  owner_review_.attempted = false;
  owner_review_.message = owner_review_.draft ? _("Review the draft before sending it.")
                                             : _("Enter a different name.");
  refresh_owner_review();
}

void Workbench::request_owner(OwnerAction action, size_t offset) {
  if (!owner_review_.endpoint || owner_review_.busy || process_active_ || debug_.active) return;
  if (action != OwnerAction::read && !owner_review_.draft) return;
  if (action == OwnerAction::read && owner_review_.draft &&
      (!owner_review_.decision || *owner_review_.decision == OwnerDecision::pending)) return;
  if (action == OwnerAction::submit && owner_review_.decision) return;
  if (action == OwnerAction::status && !owner_review_.attempted) return;
  const auto draft = owner_review_.draft;
  owner_review_.busy = process_active_ = true;
  owner_review_.message = _("Contacting the owner…");
  refresh_owner_review();
  process_ = std::jthread(
      [this, action, offset, draft, endpoint = owner_review_.endpoint, root = root_,
       generation = generation_](std::stop_token stop) {
        ChannelStatus result = ChannelStatus::protocol_error;
        OwnerSelection selection{};
        OwnerDecision decision{};
        bool attempted = false;
        try {
          OwnerMcp client;
          result = client.connect(endpoint->kind, root, endpoint->socket, stop);
          if (result == ChannelStatus::ok) {
            switch (action) {
              case OwnerAction::read: result = client.read_selection(offset, selection, stop); break;
              case OwnerAction::submit:
                attempted = !stop.stop_requested();
                result = client.propose(*draft, decision, stop);
                break;
              case OwnerAction::status: result = client.decision(draft->request, decision, stop); break;
            }
          }
        } catch (...) {}
        post([this, action, offset, result, generation, endpoint,
              selection = std::move(selection), decision, attempted]() mutable {
          owner_review_.busy = process_active_ = false;
          if (generation != generation_ || endpoint != owner_review_.endpoint) {
            refresh_owner_review();
            return;
          }
          if (attempted) owner_review_.attempted = true;
          if (result != ChannelStatus::ok) owner_review_.message = error_text(result);
          else if (action == OwnerAction::read) {
            if (offset && owner_review_.selection &&
                (selection.document != owner_review_.selection->document ||
                 selection.revision != owner_review_.selection->revision)) {
              owner_review_.selection.reset();
              owner_review_.draft.reset();
              owner_review_.decision.reset();
              owner_review_.attempted = false;
              owner_review_.message = decision_text(OwnerDecision::stale);
              refresh_owner_review();
              return;
            }
            owner_review_.selection = std::move(selection);
            owner_review_.index = 0;
            owner_review_.draft.reset();
            owner_review_.decision.reset();
            owner_review_.attempted = false;
            label(owner_review_.name, "");
            owner_review_.message = owner_review_.selection->items.empty()
                ? _("The owner returned an empty selection.") : _("Choose an item to rename.");
          } else {
            owner_review_.decision = decision;
            owner_review_.message = decision_text(decision);
          }
          refresh_owner_review();
        });
      });
}

void Workbench::update_owner_controls() {
  const bool offline = !owner_review_.endpoint;
  const bool idle = !offline && !owner_review_.busy && !process_active_ && !debug_.active;
  const bool can_read = !owner_review_.draft ||
      (owner_review_.decision && *owner_review_.decision != OwnerDecision::pending);
  const bool item = owner_review_.selection && !owner_review_.selection->items.empty();
  const bool editing = item && !owner_review_.draft;
  const bool open = owner_review_.endpoint || document_owner_ != DocumentOwner::none;
  shown(review_.live, open);
  enabled(review_.live, open && !process_active_ && !debug_.active && !opening_ && !saving_);
  enabled(owner_review_.read, idle && can_read);
  shown(owner_review_.next_page, owner_review_.selection && owner_review_.selection->next && can_read);
  enabled(owner_review_.next_page, idle && can_read);
  shown(owner_review_.check, owner_review_.attempted && (!owner_review_.decision ||
      *owner_review_.decision == OwnerDecision::pending));
  enabled(owner_review_.check, idle);
  shown(owner_review_.cancel, owner_review_.draft && !owner_review_.attempted);
  enabled(owner_review_.cancel, idle);
  enabled(owner_review_.disconnect, idle);
  shown(owner_review_.previous, editing && owner_review_.selection->items.size() > 1);
  shown(owner_review_.next, editing && owner_review_.selection->items.size() > 1);
  enabled(owner_review_.previous, idle && editing && owner_review_.index > 0);
  enabled(owner_review_.next, idle && editing && owner_review_.index + 1 < owner_review_.selection->items.size());
  shown(owner_review_.name, editing);
  enabled(owner_review_.name, idle && editing);
  shown(owner_review_.prepare, editing);
  enabled(owner_review_.prepare, idle && editing);
  shown(owner_review_.submit, owner_review_.draft && !owner_review_.decision);
  enabled(owner_review_.submit, idle && owner_review_.draft && !owner_review_.decision);
}

void Workbench::refresh_owner_review() {
  label(owner_review_.status, owner_review_.message);
  std::string source;
  if (owner_review_.endpoint) {
    source = display_text(owner_review_.endpoint->file.filename().string());
    if (owner_review_.selection)
      source += " · " + document_id(owner_review_.selection->document) + " @ " +
          std::to_string(owner_review_.selection->revision);
  }
  label(owner_review_.source, source);
  std::string preview;
  if (owner_review_.draft) {
    const auto& draft = *owner_review_.draft;
    preview = std::string(_("Before")) + "\n" + visible_review_bytes(draft.item.name) +
        "\n\n" + _("After") + "\n" + visible_review_bytes(draft.name);
  } else if (owner_review_.selection && owner_review_.index < owner_review_.selection->items.size()) {
    const auto& item = owner_review_.selection->items[owner_review_.index];
    preview = visible_review_bytes(item.name) + "\n" + visible_review_bytes(item.kind) + " · #" + std::to_string(item.id);
  }
  if (owner_review_.text) {
    (void)plainroot_ui_widget_destroy_subtree_v1(owner_review_.text);
    owner_review_.text = nullptr;
  }
  if (!preview.empty()) {
    const auto clean = display_text(preview);
    owner_review_.text = plainroot_ui_code_block_create_v1(context_, clean.data(), clean.size(), 0, 6, 1);
    append(owner_review_.content, owner_review_.text);
  }
  update();
}

}  // namespace plainroot::ide
