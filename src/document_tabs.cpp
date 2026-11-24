#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>

#include <cstring>
#include <stdexcept>

namespace plainroot::ide {

void Workbench::make_document_tabs() {
  document_tabs_ = plainroot_ui_tabs_create_v1(context_, 1);
  const char* name = _("Document views");
  (void)plainroot_ui_widget_set_accessible_name_v1(document_tabs_, name, std::strlen(name));
  const auto make_tab = [this](const char* label) {
    auto* tab = plainroot_ui_tab_create_v1(context_, label, std::strlen(label));
    append(document_tabs_, tab);
    return tab;
  };
  append(make_tab(_("Editor")), editor_);
  markdown_tab_ = make_tab(_("Markdown"));
  canvas_tab_ = make_tab(_("Canvas"));
  const auto result = plainroot_ui_tabs_set_changed_v1(
      document_tabs_, [](void* data, plainroot_ui_widget* tabs) {
        auto& self = *static_cast<Workbench*>(data);
        uint32_t active = 0;
        if (plainroot_ui_tabs_get_active_v1(tabs, &active) != PLAINROOT_UI_RESULT_OK) return;
        self.document_tab_ = static_cast<DocumentTab>(active);
        self.refresh_document_view();
      }, this);
  if (result != PLAINROOT_UI_RESULT_OK)
    throw std::runtime_error("could not register document tab selection");
  append(document_panel_, document_tabs_);
}

void Workbench::show_editor_tab() {
  (void)plainroot_ui_tabs_set_active_v1(document_tabs_, static_cast<uint32_t>(DocumentTab::editor));
  show(Page::editor);
}

plainroot_ui_widget* Workbench::document_view_message(const char* message) {
  return plainroot_ui_label_create_v1(context_, message, std::strlen(message),
                                    PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
}

void Workbench::refresh_document_view() {
  ++document_view_generation_;
  if (document_view_) {
    (void)plainroot_ui_widget_remove_child_v1(document_view_parent_, document_view_);
    (void)plainroot_ui_widget_destroy_subtree_v1(document_view_);
    document_view_ = nullptr;
    document_view_parent_ = nullptr;
  }
  canvas_lines_.clear();
  if (!document_visible_) return;
  switch (document_tab_) {
    case DocumentTab::editor:
      break;
    case DocumentTab::markdown:
      document_view_ = build_markdown_preview();
      document_view_parent_ = markdown_tab_;
      break;
    case DocumentTab::canvas:
      document_view_ = build_document_canvas();
      document_view_parent_ = canvas_tab_;
      break;
  }
  if (document_view_parent_) append(document_view_parent_, document_view_);
}

}  // namespace plainroot::ide
