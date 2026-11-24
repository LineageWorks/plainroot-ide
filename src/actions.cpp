#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>

#include <cerrno>
#include <utility>

namespace plainroot::ide {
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
  if (root_.empty() || process_active_ || debug_.active) return;
  process_active_ = true;
  diagnostic_.reset();
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, false);
  status(_("Project task running…"));
  set_output(_("Waiting for project output…"));
  show(Page::output);
  update();
  const auto profile = active_profile();
  process_ = std::jthread([this, profile, current = generation_, action](std::stop_token stop) {
    auto result = build_project(profile, action, stop);
    post([this, profile, current, result = std::move(result), action] () mutable {
      process_active_ = false;
      if (generation_ == current) finish_process(std::move(result), action, profile);
      update();
    });
  });
}

BuildProfile Workbench::active_profile() const {
  int32_t choice = 0;
  uint32_t selected = 0;
  (void)plainroot_ui_dropdown_get_value_v1(profile_menu_, &choice, &selected);
  BuildProfile profile{root_};
  profile.make = build_setup_.make;
  if (profile.make) return profile;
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
  return profile;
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
