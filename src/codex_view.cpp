#include "workbench.hpp"

#include "codex_runtime.hpp"

#include <glib.h>
#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <algorithm>
#include <cstdlib>

namespace plainroot::ide {
namespace {

void set_text(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

std::string_view text_of(plainroot_ui_widget* widget) {
  const char* text = nullptr;
  uint32_t length = 0;
  (void)plainroot_ui_text_field_get_text_v1(widget, &text, &length);
  return text ? std::string_view(text, length) : std::string_view{};
}

void focus(plainroot_ui_widget* widget) {
  (void)plainroot_ui_widget_accessibility_perform_action_v1(widget, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
}

const char* outcome(ChannelStatus result) {
  switch (result) {
    case ChannelStatus::ok: return _("Response complete.");
    case ChannelStatus::canceled: return _("Request canceled.");
    case ChannelStatus::ineligible: return _("Sign in with ChatGPT to send a Codex request.");
    case ChannelStatus::unavailable: return _("The isolated Codex profile or runtime is unavailable.");
    case ChannelStatus::timed_out: return _("The Codex request timed out.");
    case ChannelStatus::rejected: return _("Codex declined the operation.");
    default: return _("The Codex app-server could not complete the operation.");
  }
}

}  // namespace

void Workbench::make_codex(plainroot_ui_widget* navigation) {
  auto& view = codex_;
  const auto* executable = std::getenv("PLAINROOT_IDE_CODEX_BIN");
  if (!executable || !*executable) return;
  view.executable = executable;
  view.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(work_area_, view.panel);
  button(navigation, _("Codex"), [this] {
    show(Page::codex);
    focus(codex_.draft || codex_.busy ? codex_.cancel : codex_.showing_response ? codex_.edit : codex_.prompt);
  });
  auto* scroll = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
  append(view.panel, scroll);
  auto* body = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(scroll, body);
  view.form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.form);
  const std::string_view account_label = _("ChatGPT account");
  auto* account = plainroot_ui_toolbar_create_v1(context_, account_label.data(), account_label.size(), 0);
  append(view.form, account);
  view.check = button(account, _("Check Codex Sign-in"), [this] { codex_action(CodexAction::check); });
  view.sign_in = button(account, _("Sign In with ChatGPT"), [this] { codex_action(CodexAction::sign_in); });
  view.sign_out = button(account, _("Sign Out of Codex"), [this] { codex_action(CodexAction::sign_out); });
  const std::string_view prompt_label = _("Prompt to Codex");
  const std::string_view prompt_hint = _("Codex uses your ChatGPT account. Review the text before sending.");
  auto* labeled = plainroot_ui_form_field_create_v1(context_, prompt_label.data(), prompt_label.size(),
      prompt_hint.data(), prompt_hint.size(), 4, 0);
  append(view.form, labeled);
  view.prompt = plainroot_ui_text_area_create_v1(context_, "", 0, "", 0, CodexSession::prompt_limit,
      4, 0, nullptr, nullptr);
  (void)plainroot_ui_widget_set_accessible_name_v1(view.prompt, prompt_label.data(), prompt_label.size());
  append(labeled, view.prompt);
  view.selection = button(view.form, _("Insert Editor Selection"), [this] { insert_codex_selection(); });
  view.output = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.output);
  view.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(view.panel, view.message);
  const std::string_view title = _("Codex request");
  auto* actions = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(view.panel, actions);
  view.review = button(actions, _("Review Request"), [this] { review_codex_request(); });
  view.send = button(actions, _("Send to Codex"), [this] { codex_action(CodexAction::send); });
  view.edit = button(actions, _("Edit Request"), [this] {
    codex_.response.clear();
    codex_.showing_response = false;
    show_codex_text("");
    set_text(codex_.message, "");
    update_codex();
    focus(codex_.prompt);
  });
  view.cancel = button(actions, _("Cancel Request"), [this] {
    if (codex_.busy) {
      process_.request_stop();
      return;
    }
    codex_.draft.reset();
    show_codex_text("");
    set_text(codex_.message, _("Request canceled."));
    update_codex();
    focus(codex_.prompt);
  });
  (void)plainroot_ui_button_set_style_v1(view.send, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  update_codex();
}

void Workbench::update_codex() {
  auto& view = codex_;
  if (!view.panel) return;
  const auto visible = [](plainroot_ui_widget* widget, bool value) {
    (void)plainroot_ui_widget_set_visible_v1(widget, value);
  };
  const auto enabled = [](plainroot_ui_widget* widget, bool value) {
    (void)plainroot_ui_widget_set_enabled_v1(widget, value);
  };
  const bool composing = !view.draft && !view.showing_response;
  const bool idle = !process_active_ && !debug_.active && !review_.applying;
  visible(view.form, composing);
  visible(view.review, composing);
  visible(view.send, view.draft.has_value());
  visible(view.edit, view.showing_response && !view.busy);
  for (auto* widget : {view.check, view.sign_in, view.sign_out, view.prompt, view.review})
    enabled(widget, idle);
  enabled(view.selection, idle && document_ != nullptr && !opening_);
  enabled(view.cancel, view.busy || view.draft.has_value());
  enabled(view.send, idle && view.signed_in);
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::reset_codex() {
  if (!codex_.panel) return;
  codex_.draft.reset();
  codex_.response.clear();
  codex_.signed_in = codex_.showing_response = false;
  set_text(codex_.prompt, "");
  set_text(codex_.message, "");
  show_codex_text("");
  update_codex();
}

void Workbench::show_codex_text(std::string_view value) {
  auto& view = codex_;
  if (view.text) (void)plainroot_ui_widget_destroy_subtree_v1(view.text);
  view.text = nullptr;
  if (value.empty()) return;
  const auto visible = visible_review_bytes(value);
  view.text = plainroot_ui_code_block_create_v1(context_, visible.data(), visible.size(), 0, 10, 0);
  if (!view.showing_response)
    (void)plainroot_ui_widget_set_text_direction_v1(view.text, PLAINROOT_UI_TEXT_LTR);
  append(view.output, view.text);
}

void Workbench::insert_codex_selection() {
  if (!document_ || opening_ || process_active_) return;
  const auto source = text_of(editor_);
  size_t anchor = 0, cursor = 0;
  (void)plainroot_ui_text_area_get_selection_v1(editor_, &anchor, &cursor);
  const auto [begin, end] = std::minmax(anchor, cursor);
  std::string prompt(text_of(codex_.prompt));
  if (begin == end || end > source.size() ||
      prompt.size() + (prompt.empty() ? 0 : 2) + end - begin > CodexSession::prompt_limit) {
    set_text(codex_.message, _("Select up to 32 KiB of editor text that fits in the prompt."));
    return;
  }
  if (!prompt.empty()) prompt += "\n\n";
  prompt += source.substr(begin, end - begin);
  set_text(codex_.prompt, prompt);
  set_text(codex_.message, "");
  focus(codex_.prompt);
}

void Workbench::review_codex_request() {
  if (process_active_ || codex_.draft) return;
  const auto prompt = text_of(codex_.prompt);
  if (!CodexSession::valid_prompt(prompt)) {
    set_text(codex_.message, _("Enter up to 32 KiB of text for Codex."));
    return;
  }
  codex_.draft = std::string(prompt);
  show_codex_text(*codex_.draft);
  set_text(codex_.message, codex_.signed_in ? _("Send to Codex to approve this text.")
                                         : _("Check your Codex sign-in before sending."));
  update_codex();
  focus(codex_.cancel);
}

void Workbench::codex_action(CodexAction action) {
  auto& view = codex_;
  const bool sending = action == CodexAction::send;
  const bool signing_in = action == CodexAction::sign_in;
  if (process_active_ || debug_.active || review_.applying ||
      (sending && (!view.signed_in || !view.draft || *view.draft != text_of(view.prompt)))) return;
  const auto prompt = sending ? std::move(*view.draft) : std::string{};
  view.draft.reset();
  view.response.clear();
  view.showing_response = sending;
  show_codex_text("");
  set_text(view.message, sending ? _("Waiting for Codex…") : _("Opening the Codex profile…"));
  process_active_ = view.busy = true;
  update();
  focus(view.cancel);
  process_ = std::jthread([this, action, sending, signing_in, prompt, executable = view.executable,
                          generation = generation_](std::stop_token stop) {
    CodexRuntime runtime;
    const auto network = sending || signing_in ? CodexNetwork::provider : CodexNetwork::isolated;
    auto result = runtime.start(executable, g_get_user_state_dir(), network, stop);
    CodexAccount state = CodexAccount::signed_out;
    if (result == ChannelStatus::ok) {
      auto& session = runtime.session();
      switch (action) {
        case CodexAction::check:
          result = session.account(state, stop);
          break;
        case CodexAction::sign_out:
          result = session.logout(stop);
          break;
        case CodexAction::sign_in: {
          result = session.account(state, stop);
          if (result != ChannelStatus::ok || state == CodexAccount::chatgpt) break;
          CodexDeviceLogin login;
          result = session.start_login(login, stop);
          if (result != ChannelStatus::ok) break;
          post([this, generation, code = std::move(login.user_code)] {
            if (generation != generation_) return;
            show_codex_text(std::string(CodexDeviceLogin::verification_url) + "\n" + code);
            set_text(codex_.message, _("Enter this code at the displayed address."));
            (void)plainroot_toolkit_window_request_redraw(window_);
          });
          result = session.wait_for_login(stop);
          if (result == ChannelStatus::ok) result = session.account(state, stop);
          break;
        }
        case CodexAction::send: {
          std::string pending;
          auto last = ChannelClock::now();
          const auto flush = [&] {
            if (pending.empty()) return;
            post([this, generation, chunk = std::move(pending)] {
              if (generation != generation_) return;
              codex_.response += chunk;
              show_codex_text(codex_.response);
              (void)plainroot_toolkit_window_request_redraw(window_);
            });
            pending.clear();
            last = ChannelClock::now();
          };
          result = session.run(prompt, [&](std::string_view delta) {
            pending += delta;
            if (ChannelClock::now() - last >= std::chrono::milliseconds(70)) flush();
          }, stop);
          flush();
          state = result == ChannelStatus::ineligible || result == ChannelStatus::rejected
              ? CodexAccount::signed_out : CodexAccount::chatgpt;
          break;
        }
      }
    }
    post([this, generation, action, sending, result, state] {
      process_active_ = codex_.busy = false;
      if (generation == generation_) {
        codex_.signed_in = state == CodexAccount::chatgpt;
        if (!sending) show_codex_text("");
        const char* message = outcome(result);
        if (!sending && result == ChannelStatus::ok) {
          if (action == CodexAction::sign_out) message = _("Signed out of Codex.");
          else if (codex_.signed_in) message = _("Signed in to Codex.");
          else if (state == CodexAccount::unsupported) message = _("This Codex profile requires ChatGPT sign-in.");
          else message = _("Codex is signed out.");
        }
        set_text(codex_.message, message);
      }
      update();
      if (generation == generation_ && page_ == Page::codex)
        focus(sending ? codex_.edit : codex_.prompt);
    });
  });
}

}  // namespace plainroot::ide
