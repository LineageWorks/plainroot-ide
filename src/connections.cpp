#include "workbench.hpp"

#ifdef PLAINROOT_IDE_CONNECTIONS
#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

namespace plainroot::ide {
namespace {

std::string field(plainroot_ui_widget* widget) {
  const char* value = nullptr;
  uint32_t size = 0;
  (void)plainroot_ui_text_field_get_text_v1(widget, &value, &size);
  return value ? std::string(value, size) : std::string{};
}

void set_text(plainroot_ui_widget* widget, std::string_view text) {
  (void)plainroot_ui_widget_set_text_v1(widget, text.data(), text.size());
}

const char* credential_message(CredentialStatus status, bool remove) {
  switch (status) {
    case CredentialStatus::ok: return remove ? _("API key removed.") : _("API key saved.");
    case CredentialStatus::missing: return _("This profile has no API key.");
    case CredentialStatus::unavailable: return _("The desktop secret store is unavailable or locked.");
    case CredentialStatus::canceled: return _("Request canceled.");
    default: return _("Enter a valid profile name and API key.");
  }
}

const char* response_message(OpenAIStatus status) {
  switch (status) {
    case OpenAIStatus::ok: return _("Response complete.");
    case OpenAIStatus::key_missing: return _("This profile has no API key.");
    case OpenAIStatus::store_unavailable: return _("The desktop secret store is unavailable or locked.");
    case OpenAIStatus::credential_rejected: return _("OpenAI rejected this API key.");
    case OpenAIStatus::canceled: return _("Request canceled.");
    case OpenAIStatus::invalid: return _("Check the profile name, model, and prompt.");
    case OpenAIStatus::invalid_stream: return _("OpenAI returned an incomplete or invalid stream.");
    case OpenAIStatus::output_limit: return _("The response exceeded the display limit.");
    case OpenAIStatus::provider_error: return _("OpenAI could not complete the request.");
    case OpenAIStatus::network_error: return _("The connection to OpenAI failed.");
  }
  return "";
}

}  // namespace

void Workbench::make_connections(plainroot_ui_widget* navigation) {
  auto& view = connections_;
  view.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(work_area_, view.panel);
  button(navigation, _("OpenAI"), [this] {
    show(Page::connections);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        connections_.profile, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  auto* scroll = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
  append(view.panel, scroll);
  auto* body = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(scroll, body);
  view.form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.form);
  const auto group = [&](std::string_view name, std::string_view description = "") {
    auto* labeled = plainroot_ui_form_field_create_v1(
        context_, name.data(), name.size(), description.data(), description.size(), 4, 0);
    append(view.form, labeled);
    return labeled;
  };
  const auto changed = [](void* data, plainroot_ui_widget*) {
    auto& self = *static_cast<Workbench*>(data);
    if (self.connections_.draft) {
      self.connections_.draft.reset();
      self.show_connection_text("");
      set_text(self.connections_.message, _("Review the edited request before sending."));
    }
    self.update_connections();
  };
  const auto input = [&](std::string_view name, std::string_view initial, uint32_t max) {
    auto* widget = plainroot_ui_text_field_create_v1(context_, initial.data(), initial.size(),
        "", 0, max, 0, changed, this);
    (void)plainroot_ui_widget_set_text_direction_v1(widget, PLAINROOT_UI_TEXT_LTR);
    append(group(name), widget);
    return widget;
  };
  view.profile = input(_("Profile name"), "default", 64);
  view.key = plainroot_ui_password_field_create_v1(context_, "", 0, "", 0, 1024, 0, nullptr, nullptr);
  (void)plainroot_ui_widget_set_text_direction_v1(view.key, PLAINROOT_UI_TEXT_LTR);
  append(group(_("OpenAI API key")), view.key);
  const std::string_view account_label = _("API key");
  auto* account = plainroot_ui_toolbar_create_v1(context_, account_label.data(), account_label.size(), 0);
  append(view.form, account);
  view.save = button(account, _("Save API Key"), [this] { change_openai_key(false); });
  view.forget = button(account, _("Remove API Key"), [this] { change_openai_key(true); });
  view.model = input(_("OpenAI model ID"), "", openai_model_limit);
  const std::string_view prompt_label = _("Prompt to OpenAI");
  view.prompt = plainroot_ui_text_area_create_v1(context_, "", 0, "", 0, openai_prompt_limit,
      4, 0, changed, this);
  (void)plainroot_ui_widget_set_accessible_name_v1(view.prompt, prompt_label.data(), prompt_label.size());
  append(group(prompt_label, _("Review the prompt and model before sending them to OpenAI.")), view.prompt);
  view.output = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.output);
  view.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(view.panel, view.message);
  const std::string_view actions_label = _("OpenAI request");
  auto* actions = plainroot_ui_toolbar_create_v1(context_, actions_label.data(), actions_label.size(), 0);
  append(view.panel, actions);
  view.review = button(actions, _("Review Request"), [this] { review_openai_request(); });
  view.send = button(actions, _("Send to OpenAI"), [this] { send_openai_request(); });
  view.edit = button(actions, _("Edit Request"), [this] {
    connections_.showing_response = false;
    connections_.response.clear();
    show_connection_text("");
    set_text(connections_.message, "");
    update_connections();
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        connections_.prompt, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  view.cancel = button(actions, _("Cancel Request"), [this] {
    if (connections_.busy) process_.request_stop();
    else {
      connections_.draft.reset();
      show_connection_text("");
      set_text(connections_.message, _("Request canceled."));
      update_connections();
      (void)plainroot_ui_widget_accessibility_perform_action_v1(
          connections_.prompt, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
    }
  });
  (void)plainroot_ui_button_set_style_v1(view.send, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  update_connections();
}

void Workbench::update_connections() {
  auto& view = connections_;
  if (!view.cancel) return;
  for (auto* item : {view.profile, view.key, view.model, view.prompt, view.review, view.save, view.forget})
    (void)plainroot_ui_widget_set_enabled_v1(item, !process_active_);
  (void)plainroot_ui_widget_set_visible_v1(view.form, !view.draft && !view.showing_response);
  (void)plainroot_ui_widget_set_visible_v1(view.review, !view.draft && !view.showing_response);
  (void)plainroot_ui_widget_set_visible_v1(view.send, view.draft.has_value());
  (void)plainroot_ui_widget_set_visible_v1(view.edit, view.showing_response && !view.busy);
  (void)plainroot_ui_widget_set_enabled_v1(view.send, !process_active_ && view.draft.has_value());
  (void)plainroot_ui_widget_set_enabled_v1(view.cancel, view.busy || view.draft.has_value());
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::show_connection_text(std::string_view message) {
  if (connections_.text) (void)plainroot_ui_widget_destroy_subtree_v1(connections_.text);
  connections_.text = nullptr;
  if (message.empty()) return;
  const auto visible = visible_review_bytes(message);
  connections_.text = plainroot_ui_code_block_create_v1(context_, visible.data(), visible.size(), 0, 8, 0);
  if (connections_.draft)
    (void)plainroot_ui_widget_set_text_direction_v1(connections_.text, PLAINROOT_UI_TEXT_LTR);
  append(connections_.output, connections_.text);
}

void Workbench::reset_connections() {
  connections_.draft.reset();
  connections_.response.clear();
  connections_.showing_response = false;
  set_text(connections_.key, "");
  set_text(connections_.prompt, "");
  set_text(connections_.message, "");
  show_connection_text("");
  update_connections();
}

OpenAIRequest Workbench::current_openai_request() const {
  return {field(connections_.profile), field(connections_.model), field(connections_.prompt)};
}

void Workbench::review_openai_request() {
  if (process_active_) return;
  auto request = current_openai_request();
  auto& view = connections_;
  if (!valid_openai_request(request)) {
    set_text(view.message, _("Check the profile name, model, and prompt."));
    return;
  }
  view.draft = std::move(request);
  show_connection_text(std::string(openai_responses_url) + "\n" + view.draft->profile + " / " +
                       view.draft->model + "\n\n" + view.draft->prompt);
  set_text(view.message, _("Send to OpenAI to approve this request."));
  update_connections();
  (void)plainroot_ui_widget_accessibility_perform_action_v1(
      view.cancel, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
}

void Workbench::send_openai_request() {
  auto& view = connections_;
  if (process_active_ || !view.draft || current_openai_request() != *view.draft) return;
  auto request = std::move(*view.draft);
  view.draft.reset();
  view.response.clear();
  view.showing_response = true;
  show_connection_text("");
  set_text(view.message, _("Waiting for OpenAI…"));
  process_active_ = view.busy = true;
  update();
  process_ = std::jthread([this, request = std::move(request), generation = generation_](std::stop_token stop) {
    const auto result = request_openai(request, [](std::string_view profile, std::stop_token read_stop) {
      return read_credential(CredentialProvider::openai, profile, read_stop);
    }, [&](std::string_view delta) {
      post([this, generation, delta = std::string(delta)] {
        if (generation != generation_) return;
        connections_.response += delta;
        show_connection_text(connections_.response);
        (void)plainroot_toolkit_window_request_redraw(window_);
      });
    }, stop);
    post([this, generation, result] {
      process_active_ = connections_.busy = false;
      if (generation == generation_) set_text(connections_.message, response_message(result));
      update();
    });
  });
}

void Workbench::change_openai_key(bool remove) {
  auto& view = connections_;
  if (process_active_) return;
  auto profile = field(view.profile);
  const char* value = nullptr;
  uint32_t size = 0;
  (void)plainroot_ui_text_field_get_text_v1(view.key, &value, &size);
  Secret key;
  if (!remove && value && valid_api_key(std::string_view(value, size)))
    key.reset(secret_value_new(value, size, "text/plain"));
  set_text(view.key, "");
  if (!valid_credential_profile(profile) || (!remove && !key)) {
    set_text(view.message, _("Enter a valid profile name and API key."));
    return;
  }
  view.draft.reset();
  show_connection_text("");
  set_text(view.message, _("Contacting the desktop secret store…"));
  process_active_ = view.busy = true;
  update();
  process_ = std::jthread([this, profile = std::move(profile), key = std::move(key), remove,
                          generation = generation_](std::stop_token stop) {
    const auto result = remove ? remove_credential(CredentialProvider::openai, profile, stop)
                               : save_credential(CredentialProvider::openai, profile, key, stop);
    post([this, generation, result, remove] {
      process_active_ = connections_.busy = false;
      if (generation == generation_) set_text(connections_.message, credential_message(result, remove));
      update();
    });
  });
}

}  // namespace plainroot::ide
#endif
