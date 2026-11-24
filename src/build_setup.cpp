#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/style.h>

namespace plainroot::ide {
namespace {

enum MakeField : size_t { file, directory, targets, tests, compile_directory };

void set_text(plainroot_ui_widget* widget, std::string_view text) {
  (void)plainroot_ui_widget_set_text_v1(widget, text.data(), text.size());
}

std::string field_text(plainroot_ui_widget* widget) {
  const char* value = nullptr;
  uint32_t size = 0;
  if (plainroot_ui_text_field_get_text_v1(widget, &value, &size) != PLAINROOT_UI_RESULT_OK || !size)
    return {};
  return {value, size};
}

bool selects_make(plainroot_ui_widget* menu) {
  int32_t value = 0;
  uint32_t selected = 0;
  return plainroot_ui_dropdown_get_value_v1(menu, &value, &selected) == PLAINROOT_UI_RESULT_OK &&
      selected && value == 1;
}

}  // namespace

void Workbench::make_build_setup(plainroot_ui_widget* tasks) {
  const std::string_view name = _("Build Setup");
  build_setup_.open = button(tasks, name.data(), [this] {
    inspect_make_profile();
    show(Page::build_setup);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        build_setup_.backend, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  auto& setup = build_setup_;
  setup.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(work_area_, setup.panel);
  auto* viewport = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
  append(setup.panel, viewport);
  auto* body = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(viewport, body);
  const auto field_group = [&](plainroot_ui_widget* container, std::string_view title) {
    auto* group = plainroot_ui_form_field_create_v1(context_, title.data(), title.size(), "", 0, 4, 0);
    append(container, group);
    return group;
  };
  const std::string_view backend_name = _("Build system");
  auto* backend_group = field_group(body, backend_name);
  setup.backend = plainroot_ui_dropdown_create_v1(context_, backend_name.data(), backend_name.size(), 0,
      [](void* data, plainroot_ui_widget*) { static_cast<Workbench*>(data)->update_build_setup(); },
      this);
  append(backend_group, setup.backend);
  const auto option = [&](std::string_view label, int32_t value) {
    append(setup.backend, plainroot_ui_list_box_option_create_v1(context_, label.data(), label.size(), value, 0));
  };
  option(_("Meson and Ninja"), 0);
  option("Make", 1);
  setup.make_form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, setup.make_form);
  const auto field = [&](MakeField index, std::string_view label, std::string_view example) {
    auto* group = field_group(setup.make_form, label);
    setup.groups[index] = group;
    auto* input = plainroot_ui_text_field_create_v1(
        context_, "", 0, example.data(), example.size(), 4096, 0,
        [](void* data, plainroot_ui_widget*) { static_cast<Workbench*>(data)->update_build_setup(); }, this);
    (void)plainroot_ui_widget_set_accessible_name_v1(input, label.data(), label.size());
    (void)plainroot_ui_widget_set_text_direction_v1(input, PLAINROOT_UI_TEXT_LTR);
    append(group, input);
    setup.fields[index] = input;
  };
  field(file, _("Makefile path"), "Makefile");
  field(directory, _("Working directory"), ".");
  field(targets, _("Build targets"), "app docs");
  field(tests, _("Test command (optional)"), "make check");
  field(compile_directory, _("Compilation database directory (optional)"), "build");
  setup.database = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(setup.make_form, setup.database);
  setup.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(setup.panel, setup.message);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, name.data(), name.size(), 0);
  append(setup.panel, actions);
  setup.apply = button(actions, _("Use Build System"), [this] { apply_build_setup(); });
  (void)plainroot_ui_button_set_style_v1(setup.apply, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  button(actions, _("Back to Files"), [this] { show(Page::files); focus_tree(); });
  reset_build_setup();
}

void Workbench::reset_build_setup() {
  build_setup_.make.reset();
  (void)plainroot_ui_dropdown_set_value_v1(build_setup_.backend, 0);
  const std::array<std::string_view, 5> initial{"Makefile", ".", "", "", ""};
  for (size_t i = 0; i < initial.size(); ++i) set_text(build_setup_.fields[i], initial[i]);
  update_build_setup();
}

void Workbench::update_build_setup() {
  (void)plainroot_ui_widget_set_visible_v1(build_setup_.make_form, selects_make(build_setup_.backend));
  for (auto* group : build_setup_.groups) (void)plainroot_ui_form_field_set_error_v1(group, "", 0);
  set_text(build_setup_.message, build_setup_.make ? _("Make is active for this workspace.")
                                                  : _("Meson is active for this workspace."));
  inspect_make_profile();
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::inspect_make_profile() {
  const auto& setup = build_setup_;
  if (!selects_make(setup.backend)) return;
  const auto config = field_text(setup.fields[compile_directory]);
  MakeProfile draft;
  draft.compile_directory = config;
  const char* message = config.empty() ? _("No compilation database selected.")
      : make_compile_database(root_, draft).empty() ? _("Compilation database unavailable.")
      : _("Compilation database available.");
  set_text(setup.database, message);
}

void Workbench::apply_build_setup() {
  if (root_.empty() || process_active_ || debug_.active) return;
  auto& setup = build_setup_;
  if (selects_make(setup.backend)) {
    const auto error = [&](MakeField index, std::string_view message) {
      (void)plainroot_ui_form_field_set_error_v1(setup.groups[index], message.data(), message.size());
      (void)plainroot_ui_widget_accessibility_perform_action_v1(
          setup.fields[index], PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      (void)plainroot_toolkit_window_request_redraw(window_);
    };
    auto goals = parse_task_arguments(field_text(setup.fields[targets]));
    if (!goals) return error(targets, _("Check the quoting in the build targets."));
    auto command = parse_task_arguments(field_text(setup.fields[tests]));
    if (!command) return error(tests, _("Check the quoting in the test command."));
    MakeProfile candidate{field_text(setup.fields[file]), field_text(setup.fields[directory]),
        std::move(*goals), std::move(*command), field_text(setup.fields[compile_directory])};
    switch (validate_make_profile(root_, candidate)) {
      case MakeIssue::makefile: return error(file, _("Select a Makefile inside this workspace."));
      case MakeIssue::directory: return error(directory, _("Select a working directory inside this workspace."));
      case MakeIssue::targets: return error(targets, _("Enter one or more Make targets."));
      case MakeIssue::test_command: return error(tests, _("Enter a test executable followed by its arguments."));
      case MakeIssue::compile_directory:
        return error(compile_directory, _("Select a compilation database directory inside this workspace."));
      case MakeIssue::none: break;
    }
    setup.make = std::move(candidate);
  } else {
    setup.make.reset();
  }
  update_build_setup();
  change_language_profile();
  show(Page::files);
  update();
  focus_tree();
  status(setup.make ? _("Make is active for this workspace.") : _("Meson is active for this workspace."));
}

}  // namespace plainroot::ide
