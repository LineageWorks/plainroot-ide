#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/mdviewer.h>

#include <cstring>

namespace plainroot::ide {

plainroot_ui_widget* Workbench::build_markdown_preview() {
  if (!document_ || source_mode_ != PLAINROOT_SOURCE_MARKDOWN)
    return document_view_message(_("Open a Markdown file to preview it."));
  uint32_t size = 0;
  const char* text = nullptr;
  if (plainroot_ui_text_field_get_text_v1(editor_, &text, &size) != PLAINROOT_UI_RESULT_OK)
    return document_view_message(_("Unable to render Markdown preview."));
  if (size > 64 * 1024)
    return document_view_message(_("Markdown preview is limited to 64 KiB."));
  plainroot_ui_mdviewer_options_v1 options{};
  options.struct_size = sizeof(options);
  options.extensions = PLAINROOT_UI_MDVIEWER_TABLES |
                       PLAINROOT_UI_MDVIEWER_STRIKETHROUGH |
                       PLAINROOT_UI_MDVIEWER_TASK_LISTS |
                       PLAINROOT_UI_MDVIEWER_AUTO_PARAGRAPH_DIRECTION;
  options.code_viewport_width = 320;
  options.code_visible_lines = 6;
  auto* scroll = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 0, 1);
  auto* padding = plainroot_ui_padding_create_v1(context_, 12, 8, 12, 8, 0);
  plainroot_ui_widget* document = nullptr;
  const bool rendered = scroll && padding &&
      plainroot_ui_mdviewer_create_v1(context_, text, size, &options, &document) == PLAINROOT_UI_RESULT_OK;
  const bool attached = rendered &&
      plainroot_ui_widget_add_child_v1(padding, document) == PLAINROOT_UI_RESULT_OK;
  if (!attached || plainroot_ui_widget_add_child_v1(scroll, padding) != PLAINROOT_UI_RESULT_OK) {
    if (document && !attached) (void)plainroot_ui_widget_destroy_subtree_v1(document);
    if (padding) (void)plainroot_ui_widget_destroy_subtree_v1(padding);
    if (scroll) (void)plainroot_ui_widget_destroy_subtree_v1(scroll);
    return document_view_message(_("Unable to render Markdown preview."));
  }
  const char* name = _("Markdown Preview");
  (void)plainroot_ui_widget_set_accessible_name_v1(scroll, name, std::strlen(name));
  return scroll;
}

}  // namespace plainroot::ide
