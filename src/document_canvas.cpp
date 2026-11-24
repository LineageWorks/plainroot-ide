#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/render/canvas.hpp>

#include <algorithm>
#include <cstring>

namespace plainroot::ide {
namespace {

constexpr std::size_t max_lines = 80;
constexpr uint32_t max_bytes = 64 * 1024;
constexpr double margin = 12.0;

plainroot::render::Color color(const plainroot_ui_theme_v1& theme, uint32_t role) {
  const auto& value = theme.colors[role];
  return {value[0], value[1], value[2], value[3]};
}

}  // namespace

plainroot_ui_widget* Workbench::build_document_canvas() {
  const char* bytes = nullptr;
  uint32_t size = 0;
  if (!document_ ||
      plainroot_ui_text_field_get_text_v1(editor_, &bytes, &size) != PLAINROOT_UI_RESULT_OK)
    return document_view_message(_("Open a file to see its overview."));

  std::size_t anchor = 0;
  std::size_t cursor = 0;
  (void)plainroot_ui_text_area_get_selection_v1(editor_, &anchor, &cursor);
  const std::string_view text(bytes, std::min(size, max_bytes));
  std::size_t offset = 0;
  canvas_line_ = 0;
  while (canvas_lines_.size() < max_lines && offset <= text.size()) {
    const auto end = std::min(text.find('\n', offset), text.size());
    const auto line = text.substr(offset, end - offset);
    const auto width = std::count_if(line.begin(), line.end(), [](unsigned char byte) {
      return byte != '\r' && (byte & 0xc0) != 0x80;
    });
    if (offset <= cursor) canvas_line_ = canvas_lines_.size();
    canvas_lines_.push_back({offset, static_cast<std::size_t>(width)});
    offset = end + 1;
  }

  auto* page = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(page, document_view_message(_("Use Up and Down to select a line. Press Enter to edit it.")));
  if (offset <= text.size() || size > max_bytes)
    append(page, document_view_message(_("Overview shows up to 80 lines and 64 KiB.")));
  auto* canvas = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(page, canvas);
  const char* name = _("Document overview");
  (void)plainroot_ui_widget_set_accessible_name_v1(canvas, name, std::strlen(name));
  (void)plainroot_ui_widget_set_input_callbacks_v1(canvas,
      [](void* data, plainroot_ui_widget*, const plainroot_ui_event_v1* event, uint8_t* handled) {
        auto& self = *static_cast<Workbench*>(data);
        if (self.canvas_lines_.empty() || event->type != PLAINROOT_UI_EVENT_KEY_DOWN ||
            event->modifiers != 0)
          return PLAINROOT_UI_RESULT_OK;
        if (event->key == PLAINROOT_UI_KEY_UP) {
          if (self.canvas_line_ > 0) --self.canvas_line_;
        } else if (event->key == PLAINROOT_UI_KEY_DOWN) {
          self.canvas_line_ = std::min(self.canvas_line_ + 1, self.canvas_lines_.size() - 1);
        } else if (event->key == PLAINROOT_UI_KEY_ENTER) {
          const auto generation = self.document_view_generation_;
          const auto offset = self.canvas_lines_[self.canvas_line_].offset;
          self.post([&self, generation, offset] {
            if (generation != self.document_view_generation_ || self.opening_) return;
            self.show_editor_tab();
            (void)plainroot_ui_widget_accessibility_perform_action_v1(
                self.editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
            self.place_cursor(offset);
          });
        } else {
          return PLAINROOT_UI_RESULT_OK;
        }
        if (self.window_) (void)plainroot_toolkit_window_request_redraw(self.window_);
        *handled = PLAINROOT_UI_EVENT_HANDLED;
        return PLAINROOT_UI_RESULT_OK;
      }, nullptr, nullptr, this);
  (void)plainroot_ui_widget_set_render_callback_v1(canvas,
      [](void* data, const plainroot_ui_rect_v1* bounds, const plainroot_ui_theme_v1* theme,
         plainroot_render_command_list_v2* commands) -> int {
        const auto& self = *static_cast<const Workbench*>(data);
        if (bounds->width <= 2.0 * margin || bounds->height <= 2.0 * margin ||
            self.canvas_lines_.empty())
          return 1;
        const plainroot::render::Rect area{bounds->x, bounds->y, bounds->width, bounds->height};
        plainroot::render::Canvas2D drawing(commands, area);
        if (!drawing.fill_rect(area, color(*theme, PLAINROOT_UI_COLOR_SURFACE_VARIANT), 8.0F))
          return 0;
        const double pitch = std::min(14.0, (area.height - 2.0 * margin) / self.canvas_lines_.size());
        const double width = area.width - 2.0 * margin;
        for (std::size_t row = 0; row < self.canvas_lines_.size(); ++row) {
          const double bar = std::min(width, std::max(3.0, 4.0 * self.canvas_lines_[row].width));
          const auto ink = row == self.canvas_line_
              ? PLAINROOT_UI_COLOR_ACCENT : PLAINROOT_UI_COLOR_TEXT_SECONDARY;
          if (!drawing.fill_rect({area.x + margin, area.y + margin + row * pitch, bar, pitch * 0.55},
                                 color(*theme, ink)))
            return 0;
        }
        return drawing.finish() ? 1 : 0;
      }, this);
  return page;
}

}  // namespace plainroot::ide
