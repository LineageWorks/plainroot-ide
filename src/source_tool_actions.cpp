#include "source_task.hpp"
#include "source_document.hpp"
#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/style.h>

#include <algorithm>
#include <cerrno>

namespace plainroot::ide {
namespace {

std::string field_value(plainroot_ui_widget* field) {
  const char* value = nullptr;
  uint32_t size = 0;
  if (plainroot_ui_text_field_get_text_v1(field, &value, &size) != PLAINROOT_UI_RESULT_OK || !value)
    return {};
  return std::string(value, size);
}

}  // namespace

void Workbench::run_source_task() {
  if (source_mode_ == PLAINROOT_SOURCE_JSON || source_mode_ == PLAINROOT_SOURCE_CSS) {
    check_source_document(false);
    return;
  }
  if (!document_ || opening_ || saving_ || process_active_ || debug_.active ||
      plainroot_editor_document_dirty_v1(document_.get()) || !has_source_task(source_mode_))
    return;
  const auto mode = source_mode_;
  const auto path = Path(plainroot_editor_document_path_v1(document_.get()));
  const auto selection = mode == PLAINROOT_SOURCE_PYTHON ? field_value(language_.interpreter)
      : mode == PLAINROOT_SOURCE_JUST ? field_value(language_.recipe) : std::string{};
  if ((mode == PLAINROOT_SOURCE_PYTHON || mode == PLAINROOT_SOURCE_JUST) && selection.empty()) {
    set_language_message(mode == PLAINROOT_SOURCE_PYTHON
        ? _("Enter a Python interpreter.") : _("Enter a Just recipe name."));
    return;
  }

  process_active_ = true;
  diagnostic_.reset();
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, false);
  status(_("Project task running…"));
  set_output(_("Waiting for project output…"));
  show(Page::output);
  update();
  process_ = std::jthread([this, root = root_, path, mode, selection, current = generation_](std::stop_token stop) {
    auto result = run_saved_source_task(root, path, mode, selection, stop);
    post([this, path, current, mode, result = std::move(result)] () mutable {
      process_active_ = false;
      if (current == generation_) {
        std::string output = path.string() + "\n\n" + result.output;
        if (result.truncated) output += "\n" + std::string(_("Output was truncated."));
        if (result.canceled) status(_("Task canceled."));
        else if (result.spawn_error) {
          status(_("Unable to start the source tool."));
          if (result.spawn_error == EINVAL && mode == PLAINROOT_SOURCE_PYTHON)
            output += _("Use a command name or an absolute path for the Python interpreter.");
          else if (result.spawn_error == EINVAL && mode == PLAINROOT_SOURCE_JUST)
            output += _("Enter a single Just recipe name.");
          else output += std::error_code(result.spawn_error, std::generic_category()).message();
        } else if (result.ok()) status(mode == PLAINROOT_SOURCE_JUST
            ? _("Task completed.") : _("Source check passed."));
        else status(_("Task failed. See output."));
        set_output(output);
      }
      update();
    });
  });
}

void Workbench::check_source_document(bool format) {
  if (!document_ || opening_ || saving_ || review_.applying) return;
  size_t size = 0;
  const auto* value = plainroot_editor_document_text_v1(document_.get(), &size);
  if (size > PLAINROOT_SOURCE_MAX_HIGHLIGHT_BYTES) return;
  const std::string_view text(value, size);
  if (source_mode_ == PLAINROOT_SOURCE_CSS) {
    switch (inspect_plainroot_css(text)) {
      case CssSourceResult::accepted: set_language_message(_("The Plainroot stylesheet is valid.")); break;
      case CssSourceResult::rejected: set_language_message(_("The Plainroot stylesheet loader rejected this CSS.")); break;
      case CssSourceResult::unavailable: set_language_message(_("The Plainroot stylesheet loader is unavailable.")); break;
    }
    return;
  }
  if (source_mode_ != PLAINROOT_SOURCE_JSON) return;
  const auto result = inspect_json_source(text, format);
  if (result.error) {
    const auto& error = *result.error;
    set_language_message(std::to_string(error.line) + ":" + std::to_string(error.column) + " " + error.message);
    return;
  }
  if (!format) {
    set_language_message(_("Source check passed."));
    return;
  }
  if (!result.formatted) {
    set_language_message(_("The formatted JSON exceeds the editor limit."));
    return;
  }
  if (*result.formatted != text) {
    size_t anchor = 0, cursor = 0;
    (void)plainroot_ui_text_area_get_selection_v1(editor_, &anchor, &cursor);
    const auto& formatted = *result.formatted;
    cursor = std::min(cursor, formatted.size());
    while (cursor < formatted.size() && (static_cast<unsigned char>(formatted[cursor]) & 0xc0) == 0x80)
      --cursor;
    if (!plainroot_editor_document_edit_v1(document_.get(), formatted.data(), formatted.size(), cursor, cursor)) {
      set_language_message(_("The edit could not be applied."));
      return;
    }
    sync_editor();
    place_cursor(cursor);
    show(Page::editor);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
    update();
  }
  status(_("JSON formatted."));
}

}  // namespace plainroot::ide
