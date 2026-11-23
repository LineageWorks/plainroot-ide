#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <cerrno>
#include <cstring>
#include <utility>

namespace plainroot::ide {
namespace {

void set_text(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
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
    const auto label = [&](const char* value) {
      append(body, plainroot_ui_label_create_v1(context_, value, std::strlen(value),
                                                PLAINROOT_UI_COLOR_PRIMARY_V3, 0));
    };
    label(_("New C or C++ Project"));
    label(_("Project name"));
    auto invalidate = [](void* data, plainroot_ui_widget*) {
      auto& self = *static_cast<Workbench*>(data);
      self.reviewed_files_.clear();
      if (self.wizard_create_)
        (void)plainroot_ui_widget_set_enabled_v1(self.wizard_create_, false);
      if (self.wizard_preview_) set_text(self.wizard_preview_, "");
    };
    project_name_ = plainroot_ui_text_field_create_v1(context_, "sample-project", 14, "", 0, 48, 0,
                                                     invalidate, this);
    (void)plainroot_ui_widget_set_accessible_name_v1(project_name_, _("Project name"),
                                                    std::strlen(_("Project name")));
    append(body, project_name_);
    const auto dropdown = [&](const char* name, std::initializer_list<const char*> items) {
      label(name);
      auto* field = plainroot_ui_dropdown_create_v1(context_, name, std::strlen(name), 0, invalidate, this);
      int32_t value = 0;
      for (auto* item : items)
        append(field, plainroot_ui_list_box_option_create_v1(context_, item, std::strlen(item), value++, 0));
      (void)plainroot_ui_dropdown_set_value_v1(field, 0);
      append(body, field);
      return field;
    };
    project_language_ = dropdown(_("Language"), {"C", "C++"});
    project_kind_ = dropdown(_("Target"), {_("Executable"), _("Shared library"), _("Static library")});
    label(_("Meson and Ninja"));
    wizard_preview_ = plainroot_ui_code_block_create_v1(context_, "", 0, 0, 7, 1);
    append(body, wizard_preview_);
    auto* actions = plainroot_ui_toolbar_create_v1(context_, _("Project creation"),
                                                  std::strlen(_("Project creation")), 0);
    append(body, actions);
    button(actions, _("Preview Files"), [this] { preview_project(); });
    wizard_create_ = button(actions, _("Choose Location"), [this] { create_project(); });
    button(actions, _("Cancel"), [this] { (void)plainroot_ui_context_dismiss_modal_v1(context_); });
  }
  reviewed_files_.clear();
  set_text(wizard_preview_, "");
  (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, false);
  plainroot_ui_modal_options_v1 options{};
  options.struct_size = sizeof(options);
  options.dismiss_on_escape = true;
  options.width = 520;
  options.height = 530;
  (void)plainroot_ui_context_show_modal_v1(context_, wizard_, &options, nullptr, nullptr);
}

void Workbench::preview_project() {
  const char* name = nullptr;
  uint32_t length = 0, selected = 0;
  int32_t language = 0, kind = 0;
  if (plainroot_ui_text_field_get_text_v1(project_name_, &name, &length) != PLAINROOT_UI_RESULT_OK)
    return;
  (void)plainroot_ui_dropdown_get_value_v1(project_language_, &language, &selected);
  (void)plainroot_ui_dropdown_get_value_v1(project_kind_, &kind, &selected);
  reviewed_ = {std::string(name, length), static_cast<Language>(language), static_cast<TargetKind>(kind)};
  auto plan = plan_project(reviewed_);
  if (!plan) {
    reviewed_files_.clear();
    set_text(wizard_preview_, _("Use a project name with lowercase letters, digits, and hyphens."));
    (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, false);
    return;
  }
  reviewed_files_ = std::move(*plan);
  std::string preview = reviewed_.name + "/";
  for (const auto& file : reviewed_files_) preview += "\n  " + file.path;
  set_text(wizard_preview_, preview);
  (void)plainroot_ui_widget_set_enabled_v1(wizard_create_, true);
}

void Workbench::create_project() {
  if (reviewed_files_.empty() || choosing_) return;
  (void)plainroot_ui_context_dismiss_modal_immediately_v1(context_);
  choose_folder(true);
}

void Workbench::git_diff() {
  if (!document_ || saving_ || opening_ || process_active_) return;
  process_active_ = true;
  const auto root = root_;
  const auto path = Path(plainroot_editor_document_path_v1(document_.get()));
  const auto current = generation_;
  diagnostic_.reset();
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, false);
  update();
  process_ = std::jthread([this, root, path, current](std::stop_token stop) {
    auto diff = inspect_diff(root, path, stop);
    post([this, current, diff = std::move(diff), canceled = stop.stop_requested()] {
      process_active_ = false;
      update();
      if (current != generation_) return;
      if (canceled) {
        status(_("Task canceled."));
        return;
      }
      if (!diff.available) set_output(_("Git diff is unavailable for this workspace."));
      else {
        std::string output = std::string(_("Git status")) + "\n" +
            (diff.status.empty() ? _("No changes.") : diff.status) + "\n\n" +
            _("Unstaged changes") + "\n" + diff.unstaged + "\n" +
            _("Staged changes") + "\n" + diff.staged;
        if (diff.truncated) output += "\n" + std::string(_("Output was truncated."));
        set_output(output);
      }
      status(_("Git diff ready."));
      show(Page::output);
    });
  });
}

void Workbench::build(BuildAction action) {
  if (root_.empty() || process_active_) return;
  process_active_ = true;
  diagnostic_.reset();
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, false);
  status(_("Project task running…"));
  set_output(_("Waiting for project output…"));
  show(Page::output);
  update();
  int32_t choice = 0;
  uint32_t selected = 0;
  (void)plainroot_ui_dropdown_get_value_v1(profile_menu_, &choice, &selected);
  BuildProfile profile{root_};
  if (selected && choice == 1) {
    profile.build_directory = "build-release";
    profile.build_type = "release";
  }
  (void)plainroot_ui_dropdown_get_value_v1(compiler_menu_, &choice, &selected);
  if (selected && choice == 1) {
    profile.compiler = Compiler::gcc;
    profile.build_directory += "-gcc";
  } else if (selected && choice == 2) {
    profile.compiler = Compiler::clang;
    profile.build_directory += "-clang";
  }
  process_ = std::jthread([this, profile, current = generation_, action](std::stop_token stop) {
    auto result = build_project(profile, action, stop);
    post([this, profile, current, result = std::move(result), action] () mutable {
      process_active_ = false;
      if (generation_ == current) finish_process(std::move(result), action, profile);
      update();
    });
  });
}

void Workbench::finish_process(ProcessResult result, BuildAction action, const BuildProfile& profile) {
  if (action == BuildAction::build && !result.ok() && !result.canceled)
    diagnostic_ = first_diagnostic(result.output, profile);
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, diagnostic_.has_value());
  if (result.truncated) result.output += "\n" + std::string(_("Output was truncated."));
  if (result.canceled) status(_("Task canceled."));
  else if (action == BuildAction::run && result.spawn_error == ENOTUNIQ)
    status(_("This build has multiple executables."));
  else if (result.spawn_error) {
    status(_("Unable to start the project task."));
    result.output += "\n" + std::error_code(result.spawn_error, std::generic_category()).message();
  } else if (result.ok()) status(_("Task completed."));
  else status(_("Task failed. See output."));
  set_output(result.output);
}

}  // namespace plainroot::ide
