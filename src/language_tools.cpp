#include "workbench.hpp"
#include "source_task.hpp"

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

const char* source_mode_name(plainroot_source_language_v1 mode) {
  switch (mode) {
    case PLAINROOT_SOURCE_C: return "C";
    case PLAINROOT_SOURCE_CPP: return "C++";
    case PLAINROOT_SOURCE_MESON: return "Meson";
    case PLAINROOT_SOURCE_BASH: return "Bash";
    case PLAINROOT_SOURCE_PYTHON: return "Python";
    case PLAINROOT_SOURCE_LUA: return "Lua";
    case PLAINROOT_SOURCE_JUST: return "Just";
    case PLAINROOT_SOURCE_CSS: return "CSS";
    case PLAINROOT_SOURCE_MARKDOWN: return "Markdown";
    case PLAINROOT_SOURCE_JSON: return "JSON";
    case PLAINROOT_SOURCE_GLSL: return "GLSL";
    case PLAINROOT_SOURCE_XML: return "XML";
    case PLAINROOT_SOURCE_YAML: return "YAML";
    case PLAINROOT_SOURCE_GETTEXT: return "gettext";
    case PLAINROOT_SOURCE_INI: return "INI";
    case PLAINROOT_SOURCE_MAKE: return "Make";
    case PLAINROOT_SOURCE_CMAKE: return "CMake";
    default: return _("Plain Text");
  }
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
        language_.mode, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  language_.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, language_.panel);
  const std::string_view mode = _("Document Language");
  auto* mode_row = plainroot_ui_toolbar_create_v1(context_, mode.data(), mode.size(), 0);
  language_.mode = button(mode_row, mode.data(), [this] { choose_source_mode(); });
  language_.mode_status = plainroot_ui_label_create_v1(
      context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(mode_row, language_.mode_status);
  append(language_.panel, mode_row);
  language_.mode_menu = plainroot_ui_menu_create_v1(context_, language_.mode, 0);
  (void)plainroot_ui_menu_set_max_height_v1(language_.mode_menu, 360);
  const auto option = [this](std::string_view name, int32_t value) {
    auto& binding = buttons_.emplace_back(Button{[this, value] { change_source_mode(value); }});
    binding.widget = plainroot_ui_menu_radio_item_create_v1(context_, name.data(), name.size(),
        value == -1, 0, [](void* data, plainroot_ui_widget*) { static_cast<Button*>(data)->action(); }, &binding);
    append(language_.mode_menu, binding.widget);
    language_.mode_items.push_back(binding.widget);
  };
  option(_("Automatic"), -1);
  for (int32_t index = PLAINROOT_SOURCE_TEXT; index <= PLAINROOT_SOURCE_CMAKE; ++index)
    option(source_mode_name(static_cast<plainroot_source_language_v1>(index)), index);
  const auto field = [this](std::string_view initial, std::string_view name, uint32_t limit) {
    auto* input = plainroot_ui_text_field_create_v1(
        context_, initial.data(), initial.size(), name.data(), name.size(), limit, 1, nullptr, nullptr);
    (void)plainroot_ui_widget_set_accessible_name_v1(input, name.data(), name.size());
    (void)plainroot_ui_widget_set_text_direction_v1(input, PLAINROOT_UI_TEXT_LTR);
    append(language_.panel, input);
    return input;
  };
  const std::string_view interpreter = _("Python Interpreter");
  language_.interpreter_label = plainroot_ui_label_create_v1(
      context_, interpreter.data(), interpreter.size(), PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(language_.panel, language_.interpreter_label);
  language_.interpreter = field("python3", interpreter, 4096);
  language_.recipe = field("", _("Just Recipe"), 128);
  language_.source_task = button(language_.panel, _("Check Saved File"), [this] { run_source_task(); });
  language_.format_json = button(language_.panel, _("Format JSON"),
      [this] { check_source_document(true); });
  language_.source_task_note = plainroot_ui_label_create_v1(
      context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(language_.panel, language_.source_task_note);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, title.data(), title.size(), 0);
  language_.server_actions = actions;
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
  const std::string_view path = plainroot_editor_document_path_v1(document_.get());
  const auto detected = plainroot_source_detect_language_v1(path.data(), path.size(), nullptr, 0);
  if (detected != PLAINROOT_SOURCE_C && detected != PLAINROOT_SOURCE_CPP) return false;
  size_t size = 0;
  (void)plainroot_editor_document_text_v1(document_.get(), &size);
  return size <= ClangdClient::document_limit;
}

void Workbench::update_language_controls() {
  const bool eligible = language_document();
  const bool ready = eligible && !opening_ && !saving_;
  const bool active = ready && language_.enabled;
  const bool has_results = active && language_.result.has_value();
  const bool file_ready = document_ && !opening_ && !saving_;
  shown(language_.open, static_cast<bool>(document_));
  enabled(language_.open, file_ready);
  enabled(language_.mode, file_ready);
  label(language_.mode_status, document_ ? source_mode_name(source_mode_) : "");
  const bool external = document_ && has_source_task(source_mode_);
  const bool css = document_ && source_mode_ == PLAINROOT_SOURCE_CSS;
  const bool json = document_ && source_mode_ == PLAINROOT_SOURCE_JSON;
  size_t size = 0;
  if (css || json) (void)plainroot_editor_document_text_v1(document_.get(), &size);
  const bool local = (css || json) && size <= PLAINROOT_SOURCE_MAX_HIGHLIGHT_BYTES;
  const bool task_visible = external || local;
  const bool python = task_visible && source_mode_ == PLAINROOT_SOURCE_PYTHON;
  const bool just = task_visible && source_mode_ == PLAINROOT_SOURCE_JUST;
  const bool dirty = document_ && plainroot_editor_document_dirty_v1(document_.get());
  shown(language_.source_task, task_visible);
  shown(language_.interpreter_label, python);
  shown(language_.interpreter, python);
  shown(language_.recipe, just);
  shown(language_.format_json, local && json);
  enabled(language_.format_json, local && json && file_ready);
  shown(language_.source_task_note, task_visible && external && (dirty || just));
  label(language_.source_task_note, dirty ? _("Save changes before running a source tool.")
      : just ? _("Running a recipe executes workspace code.") : "");
  label(language_.source_task, source_mode_ == PLAINROOT_SOURCE_JUST
      ? _("Run Just Recipe") : css ? _("Check Plainroot CSS") : json ? _("Check JSON")
      : source_mode_ == PLAINROOT_SOURCE_LUA ? _("Check Lua Syntax") : _("Check Saved File"));
  enabled(language_.source_task, task_visible && file_ready && (local || (!process_active_ && !debug_.active && !dirty)));
  shown(language_.server_actions, eligible);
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

void Workbench::choose_source_mode() {
  if (!document_ || opening_ || saving_) return;
  const auto path = Path(plainroot_editor_document_path_v1(document_.get()));
  const auto chosen = source_modes_.find(path);
  const auto selected = chosen == source_modes_.end() ? 0U : 1U + static_cast<unsigned>(chosen->second);
  (void)plainroot_ui_menu_radio_item_set_selected_v1(language_.mode_items[selected], 1);
  (void)plainroot_ui_menu_set_open_v1(language_.mode_menu, 1);
}

void Workbench::change_source_mode(int32_t mode) {
  if (!document_ || opening_ || saving_) return;
  const auto path = Path(plainroot_editor_document_path_v1(document_.get()));
  if (mode == -1) source_modes_.erase(path);
  else source_modes_.insert_or_assign(path, static_cast<plainroot_source_language_v1>(mode));
  size_t size = 0;
  const auto* text = plainroot_editor_document_text_v1(document_.get(), &size);
  refresh_source_analysis(std::string_view(text, size));
  update();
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
  language_worker_.submit({profile, Path(plainroot_editor_document_path_v1(document_.get())), std::string(text, size),
      action, cursor_at(editor_), source_mode_});
  set_language_message(_("Waiting for clangd…"));
  update_language_controls();
}

void Workbench::show_language_result(LanguageResult result) {
  if (!language_.enabled || !language_document() || opening_) return;
  if (result.status != LspStatus::ok) {
    const char* message = _("The clangd request failed.");
    if (result.status == LspStatus::unavailable) message = _("clangd is unavailable.");
    if (result.status == LspStatus::ineligible) {
      const auto system = build_system(build_setup_.active);
      message = _("Configure the selected build profile for clangd.");
      if (system == BuildSystem::make) message = _("Select an available compilation database in Build Setup.");
      if (system == BuildSystem::cmake) message = _("Export a compilation database when configuring CMake.");
    }
    set_language_message(message);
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
  if (!language_.result || !document_ || saving_ || opening_ || review_.applying) return;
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
