#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

namespace plainroot::ide {
namespace {

void shown(plainroot_ui_widget* widget, bool value) {
  (void)plainroot_ui_widget_set_visible_v1(widget, value);
}

void enabled(plainroot_ui_widget* widget, bool value) {
  (void)plainroot_ui_widget_set_enabled_v1(widget, value);
}

void label(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

size_t cursor_at(plainroot_ui_widget* editor) {
  size_t anchor = 0, cursor = 0;
  (void)plainroot_ui_text_area_get_selection_v1(editor, &anchor, &cursor);
  return cursor;
}

}  // namespace

void Workbench::make_language_panel(plainroot_ui_widget* navigation) {
  const std::string_view title = _("Language Tools");
  language_.open = button(navigation, title.data(), [this] {
    show(Page::language);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        language_.toggle, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  language_.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, language_.panel);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  append(language_.panel, actions);
  language_.toggle = button(actions, _("Enable clangd"), [this] { toggle_language_service(); });
  language_.diagnostics = button(actions, _("Check Source"), [this] { request_language(LanguageAction::diagnostics); });
  language_.completion = button(actions, _("Complete"), [this] { request_language(LanguageAction::completion); });
  language_.definition = button(actions, _("Go to Definition"), [this] { request_language(LanguageAction::definition); });
  language_.jump = button(actions, _("Go to Diagnostic"), [this] { jump_to_diagnostic(); });
  const std::string_view choice = _("Select Completion");
  language_.choices = plainroot_ui_dropdown_create_v1(context_, choice.data(), choice.size(), 0, nullptr, nullptr);
  append(actions, language_.choices);
  language_.apply = button(actions, _("Apply Completion"), [this] { apply_completion(); });
  language_.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(language_.panel, language_.message);
  language_.details_viewport = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
  language_.details = plainroot_ui_rich_text_create_v1(context_, 0, 0);
  append(language_.details_viewport, language_.details);
  append(language_.panel, language_.details_viewport);
}

bool Workbench::language_document() const {
  if (!document_ || root_.empty() ||
      (source_mode_ != PLAINROOT_SOURCE_C && source_mode_ != PLAINROOT_SOURCE_CPP))
    return false;
  size_t size = 0;
  (void)plainroot_editor_document_text_v1(document_.get(), &size);
  return size <= ClangdClient::document_limit;
}

void Workbench::update_language_controls() {
  const bool eligible = language_document();
  const bool ready = eligible && !opening_ && !saving_;
  const bool active = ready && language_.enabled;
  const bool has_results = active && language_.result.has_value();
  shown(language_.open, eligible);
  enabled(language_.open, ready);
  enabled(language_.toggle, ready || language_.enabled);
  label(language_.toggle, language_.enabled ? _("Disable clangd") : _("Enable clangd"));
  enabled(language_.diagnostics, active);
  enabled(language_.completion, active);
  enabled(language_.definition, active);
  shown(language_.jump, has_results && !language_.result->diagnostics.empty());
  shown(language_.details_viewport, has_results && !language_.result->diagnostics.empty());
  shown(language_.choices, has_results && !language_.rows.empty());
  shown(language_.apply, has_results && !language_.rows.empty());
}

void Workbench::set_language_message(std::string_view message) {
  label(language_.message, message);
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::clear_language_result() {
  language_.result.reset();
  for (auto* row : language_.rows) (void)plainroot_ui_widget_destroy_subtree_v1(row);
  language_.rows.clear();
  (void)plainroot_ui_rich_text_clear_v1(language_.details);
}

void Workbench::change_language_profile() {
  if (!language_.enabled) return;
  language_worker_.reset();
  request_language(LanguageAction::diagnostics);
}

void Workbench::toggle_language_service() {
  if (language_.enabled) {
    language_.enabled = false;
    language_worker_.reset();
    clear_language_result();
    set_language_message("");
    update_language_controls();
  } else if (language_document() && !opening_ && !saving_) {
    language_.enabled = true;
    request_language(LanguageAction::diagnostics);
  }
}

void Workbench::request_language(LanguageAction action) {
  if (!language_.enabled) return;
  clear_language_result();
  if (!language_document() || opening_) {
    language_worker_.submit({});
    set_language_message("");
    update_language_controls();
    return;
  }
  const auto profile = active_profile();
  size_t size = 0;
  const auto* text = plainroot_editor_document_text_v1(document_.get(), &size);
  language_worker_.submit({root_, root_ / profile.build_directory,
      Path(plainroot_editor_document_path_v1(document_.get())), std::string(text, size),
      action, cursor_at(editor_)});
  set_language_message(_("Waiting for clangd…"));
  update_language_controls();
}

void Workbench::show_language_result(LanguageResult result) {
  if (!language_.enabled || !language_document() || opening_) return;
  if (result.status != LspStatus::ok) {
    set_language_message(result.status == LspStatus::ineligible
        ? _("Configure the selected build profile for clangd.")
        : result.status == LspStatus::unavailable ? _("clangd is unavailable.")
        : _("The clangd request failed."));
    return;
  }
  if (result.action == LanguageAction::definition) {
    if (cursor_at(editor_) != result.offset) {
      set_language_message(_("The source selection changed. Try again."));
    } else if (!result.definition) {
      set_language_message(_("No definition in this workspace."));
    } else {
      auto target = std::move(*result.definition);
      if (target.path == Path(plainroot_editor_document_path_v1(document_.get()))) {
        size_t size = 0;
        const char* text = plainroot_editor_document_text_v1(document_.get(), &size);
        if (const auto offset = from_lsp_position(std::string_view(text, size), target.position, target.encoding)) {
          place_cursor(*offset);
          show(Page::editor);
          (void)plainroot_ui_widget_accessibility_perform_action_v1(
              editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
        }
      } else if (can_leave()) {
        const auto path = target.path;
        open_file(path, 0, std::move(target));
      }
      set_language_message("");
    }
    return;
  }
  if (result.action == LanguageAction::completion) {
    for (size_t i = 0; i < result.completions.size(); ++i) {
      const auto text = display_text(result.completions[i].label);
      auto* row = plainroot_ui_list_box_option_create_v1(context_, text.data(), text.size(), i, 0);
      if (!row) continue;
      (void)plainroot_ui_widget_set_text_direction_v1(row, PLAINROOT_UI_TEXT_LTR);
      append(language_.choices, row);
      language_.rows.push_back(row);
      if (language_.rows.size() == 1)
        (void)plainroot_ui_dropdown_set_value_v1(language_.choices, i);
    }
    set_language_message(language_.rows.empty() ? _("No completions.") : "");
  } else {
    std::string messages;
    for (const auto& diagnostic : result.diagnostics) {
      if (!messages.empty()) messages += "\n\n";
      messages += display_text(diagnostic.message);
    }
    if (!messages.empty())
      (void)plainroot_ui_rich_text_append_v1(language_.details, messages.data(), messages.size(),
          PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0, nullptr, 0, nullptr, nullptr);
    set_language_message(messages.empty() ? _("No source diagnostics.") : "");
  }
  language_.result = std::move(result);
  update_language_controls();
}

void Workbench::jump_to_diagnostic() {
  if (!language_.result || language_.result->diagnostics.empty()) return;
  place_cursor(language_.result->diagnostics.front().from);
  show(Page::editor);
  (void)plainroot_ui_widget_accessibility_perform_action_v1(
      editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
}

void Workbench::apply_completion() {
  if (!language_.result || !document_ || saving_ || opening_) return;
  if (cursor_at(editor_) != language_.result->offset) {
    set_language_message(_("The source selection changed. Try again."));
    return;
  }
  int32_t index = 0;
  uint32_t selected = 0;
  if (plainroot_ui_dropdown_get_value_v1(language_.choices, &index, &selected) != PLAINROOT_UI_RESULT_OK ||
      !selected || index < 0 || static_cast<size_t>(index) >= language_.result->completions.size()) {
    set_language_message(_("Select Completion"));
    return;
  }
  const auto& edit = language_.result->completions[index].edit;
  if (!edit) {
    set_language_message(_("This completion has no plain-text replacement."));
    return;
  }
  size_t size = 0;
  const char* value = plainroot_editor_document_text_v1(document_.get(), &size);
  if (edit->to > size || edit->from > edit->to) return;
  std::string text(value, size);
  text.replace(edit->from, edit->to - edit->from, edit->text);
  const auto caret = edit->from + edit->text.size();
  if (text.size() > editor_byte_limit ||
      !plainroot_editor_document_edit_v1(document_.get(), text.data(), text.size(), caret, caret)) {
    set_language_message(_("The edit could not be applied."));
    return;
  }
  sync_editor();
  place_cursor(caret);
  show(Page::editor);
  (void)plainroot_ui_widget_accessibility_perform_action_v1(
      editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  update();
}

}  // namespace plainroot::ide
