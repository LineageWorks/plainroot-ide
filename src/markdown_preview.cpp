#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/mdviewer.h>

namespace plainroot::ide {

void Workbench::clear_markdown_preview() {
  if (!preview_content_) return;
  (void)plainroot_ui_widget_destroy_subtree_v1(preview_content_);
  preview_content_ = nullptr;
}

bool Workbench::build_markdown_preview() {
  size_t size = 0;
  const char* text = plainroot_editor_document_text_v1(document_.get(), &size);
  if (size > 64 * 1024) {
    status(_("Markdown preview is limited to 64 KiB."));
    return false;
  }
  plainroot_ui_mdviewer_options_v1 options{};
  options.struct_size = sizeof(options);
  options.extensions = PLAINROOT_UI_MDVIEWER_TABLES |
                       PLAINROOT_UI_MDVIEWER_STRIKETHROUGH |
                       PLAINROOT_UI_MDVIEWER_TASK_LISTS;
  options.code_viewport_width = 320;
  options.code_visible_lines = 6;
  auto* padding = plainroot_ui_padding_create_v1(context_, 12, 8, 12, 8, 0);
  plainroot_ui_widget* document = nullptr;
  const bool attached = padding &&
      plainroot_ui_mdviewer_create_v1(context_, text, size, &options, &document) ==
          PLAINROOT_UI_RESULT_OK &&
      plainroot_ui_widget_add_child_v1(padding, document) == PLAINROOT_UI_RESULT_OK;
  if (!attached ||
      plainroot_ui_widget_add_child_v1(preview_scroll_, padding) != PLAINROOT_UI_RESULT_OK) {
    if (document && !attached)
      (void)plainroot_ui_widget_destroy_subtree_v1(document);
    if (padding) (void)plainroot_ui_widget_destroy_subtree_v1(padding);
    status(_("Unable to render Markdown preview."));
    return false;
  }
  preview_content_ = padding;
  (void)plainroot_ui_scroll_area_set_offset_v1(preview_scroll_, 0, 0);
  return true;
}

}  // namespace plainroot::ide
