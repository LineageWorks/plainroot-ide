#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <cstring>

namespace plainroot::ide {
namespace {

bool set_preview(plainroot_ui_widget* text, std::string_view value) {
  return plainroot_ui_rich_text_clear_v1(text) == PLAINROOT_UI_RESULT_OK &&
      (value.empty() || plainroot_ui_rich_text_append_v1(text, value.data(), value.size(),
          PLAINROOT_UI_COLOR_ON_SURFACE_V3, PLAINROOT_UI_RICH_TEXT_CODE, nullptr, 0,
          nullptr, nullptr) == PLAINROOT_UI_RESULT_OK);
}

std::string field_text(plainroot_ui_widget* widget) {
  const char* value = nullptr;
  uint32_t size = 0;
  if (plainroot_ui_text_field_get_text_v1(widget, &value, &size) != PLAINROOT_UI_RESULT_OK || !size)
    return {};
  return {value, size};
}

int32_t selected_value(plainroot_ui_widget* widget) {
  int32_t value = 0;
  uint32_t selected = 0;
  (void)plainroot_ui_dropdown_get_value_v1(widget, &value, &selected);
  return selected ? value : 0;
}

}  // namespace

void Workbench::new_project() {
  if (choosing_ || !can_leave()) return;
  if (!wizard_) {
    wizard_ = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
    auto* form = plainroot_ui_padding_create_v1(context_, 20, 16, 20, 16, 1);
    auto* body = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
    append(wizard_, form);
    append(form, body);

    const auto label = [&](plainroot_ui_widget* parent, const char* value) {
      auto* widget = plainroot_ui_label_create_v1(
          context_, value, std::strlen(value), PLAINROOT_UI_COLOR_PRIMARY_V3, 0);
      append(parent, widget);
      return widget;
    };
    const auto invalidate = [](void* data, plainroot_ui_widget*) {
      static_cast<Workbench*>(data)->update_project_form();
    };
    const auto field = [&](plainroot_ui_widget* parent, const char* name, const char* initial,
                           const char* placeholder, uint32_t maximum) {
      label(parent, name);
      auto* widget = plainroot_ui_text_field_create_v1(context_, initial, std::strlen(initial),
          placeholder, std::strlen(placeholder), maximum, 0, invalidate, this);
      (void)plainroot_ui_widget_set_accessible_name_v1(widget, name, std::strlen(name));
      append(parent, widget);
      return widget;
    };
    const auto dropdown = [&](plainroot_ui_widget* parent, const char* name,
                               std::initializer_list<const char*> items) {
      label(parent, name);
      auto* widget = plainroot_ui_dropdown_create_v1(context_, name, std::strlen(name), 0, invalidate, this);
      (void)plainroot_ui_widget_set_accessible_name_v1(widget, name, std::strlen(name));
      int32_t value = 0;
      for (auto* item : items)
        append(widget, plainroot_ui_list_box_option_create_v1(context_, item, std::strlen(item), value++, 0));
      (void)plainroot_ui_dropdown_set_value_v1(widget, 0);
      append(parent, widget);
      return widget;
    };

    label(body, _("New Project"));
    project_name_ = field(body, _("Project name"), "sample-project", "", 48);
    project_kind_ = dropdown(body, _("Target"),
        {_("Executable"), _("Shared library"), _("Static library"), _("Plainroot application (C++)"),
         _("Plainroot clock widget (Lua)")});
    project_language_group_ = box(PLAINROOT_UI_AXIS_VERTICAL);
    append(body, project_language_group_);
    project_language_ = dropdown(project_language_group_, _("Language"), {"C", "C++"});
    (void)plainroot_ui_widget_set_text_direction_v1(project_language_, PLAINROOT_UI_TEXT_LTR);
    project_build_system_ = dropdown(project_language_group_, _("Build system"),
        {_("Meson and Ninja"), "Make", _("CMake and Ninja")});

    project_app_fields_ = box(PLAINROOT_UI_AXIS_VERTICAL);
    append(body, project_app_fields_);
    project_display_name_ = field(project_app_fields_, _("Application display name"), "", "", 120);
    project_app_id_ = field(project_app_fields_, _("Application ID"), "", "com.example.app", 127);
    project_widget_fields_ = box(PLAINROOT_UI_AXIS_VERTICAL);
    append(body, project_widget_fields_);
    project_package_id_ = field(project_widget_fields_, _("Package ID"), "", "com.example.clock", 127);
    sdk_build_label_ = label(body, _("Meson and Ninja"));
    auto* preview = plainroot_ui_code_block_create_v1(context_, "", 0, 260, 7, 1);
    (void)plainroot_ui_widget_set_text_direction_v1(preview, PLAINROOT_UI_TEXT_LTR);
    append(body, preview);
    (void)plainroot_ui_code_block_get_text_widget_v1(preview, &wizard_preview_);
    (void)plainroot_ui_widget_set_accessible_name_v1(preview, _("Preview Files"),
                                                    std::strlen(_("Preview Files")));

    auto* actions = plainroot_ui_toolbar_create_v1(context_, _("Project creation"),
                                                  std::strlen(_("Project creation")), 0);
    append(body, actions);
    button(actions, _("Preview Files"), [this] { preview_project(); });
    wizard_create_ = button(actions, _("Choose Location"), [this] { create_project(); });
    button(actions, _("Cancel"), [this] { (void)plainroot_ui_context_dismiss_modal_v1(context_); });
  }
  update_project_form();
  plainroot_ui_modal_options_v1 options{};
  options.struct_size = sizeof(options);
  options.dismiss_on_escape = true;
  options.width = 560;
  options.height = 640;
  (void)plainroot_ui_context_show_modal_v1(context_, wizard_, &options, nullptr, nullptr);
}

void Workbench::update_project_form() {
  reviewed_files_.clear();
  if (!wizard_create_) return;
  const auto kind = static_cast<TargetKind>(selected_value(project_kind_));
  const bool app = kind == TargetKind::plainroot_app;
  const bool widget = kind == TargetKind::plainroot_widget;
  (void)plainroot_ui_widget_set_visible_v1(project_app_fields_, app);
  (void)plainroot_ui_widget_set_visible_v1(project_widget_fields_, widget);
  (void)plainroot_ui_widget_set_visible_v1(project_language_group_, !app && !widget);
  (void)plainroot_ui_widget_set_visible_v1(sdk_build_label_, app || widget);
  (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, false);
  (void)set_preview(wizard_preview_, "");
}

void Workbench::preview_project() {
  reviewed_files_.clear();
  (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, false);
  const auto kind = static_cast<TargetKind>(selected_value(project_kind_));
  const bool app = kind == TargetKind::plainroot_app;
  const bool widget = kind == TargetKind::plainroot_widget;
  auto language = static_cast<Language>(selected_value(project_language_));
  if (app) language = Language::cpp;
  if (widget) language = Language::lua;
  reviewed_ = {field_text(project_name_), language, kind};
  if (!app && !widget)
    reviewed_.build_system = static_cast<BuildSystem>(selected_value(project_build_system_));
  if (app) {
    reviewed_.display_name = field_text(project_display_name_);
    reviewed_.identity = field_text(project_app_id_);
  }
  if (widget) reviewed_.identity = field_text(project_package_id_);
  auto plan = plan_project(reviewed_);
  if (!plan) {
    const char* message = _("Use a project name with lowercase letters, digits, and hyphens.");
    if (app) message = _("Check the project name, display name, and reverse-DNS ID.");
    if (widget) message = _("Check the project name and reverse-DNS package ID.");
    (void)set_preview(wizard_preview_, message);
    return;
  }
  std::string preview;
  if (app) {
    preview = _("Required SDK packages and tools");
    preview += "\n  plainroot-toolkit, plainroot-ui\n  plainroot-i18n, gettext\n\n";
  }
  if (widget) {
    preview = _("Required SDK packages and tools");
    preview += "\n  plainroot-pluginsd\n\n";
  }
  preview += reviewed_.name + "/";
  for (const auto& file : *plan) preview += "\n  " + file.path;
  if (!set_preview(wizard_preview_, preview)) return;
  reviewed_files_ = std::move(*plan);
  (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, true);
}

void Workbench::create_project() {
  if (reviewed_files_.empty() || choosing_) return;
  (void)plainroot_ui_context_dismiss_modal_immediately_v1(context_);
  choose_folder(true);
}

}  // namespace plainroot::ide
