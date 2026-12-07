#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/style.h>

#include <expected>
#include <utility>

namespace plainroot::ide {
namespace {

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

int32_t selected_value(plainroot_ui_widget* menu) {
  int32_t value = 0;
  uint32_t selected = 0;
  (void)plainroot_ui_dropdown_get_value_v1(menu, &value, &selected);
  return selected ? value : 0;
}

struct MakeSetupError {
  MakeField field;
  const char* message;
};

std::expected<MakeProfile, MakeSetupError> make_candidate(const std::filesystem::path& root,
                                                        const MakeSetupFields& fields) {
  auto goals = parse_task_arguments(fields[targets]);
  if (!goals) return std::unexpected(MakeSetupError{targets, _("Check the quoting in the build targets.")});
  auto command = parse_task_arguments(fields[tests]);
  if (!command) return std::unexpected(MakeSetupError{tests, _("Check the quoting in the test command.")});
  MakeProfile candidate{fields[makefile], fields[directory], std::move(*goals),
                        std::move(*command), fields[compile_directory]};
  switch (validate_make_profile(root, candidate)) {
    case MakeIssue::makefile:
      return std::unexpected(MakeSetupError{makefile, _("Select a Makefile inside this workspace.")});
    case MakeIssue::directory:
      return std::unexpected(MakeSetupError{directory, _("Select a working directory inside this workspace.")});
    case MakeIssue::targets:
      return std::unexpected(MakeSetupError{targets, _("Enter one or more Make targets.")});
    case MakeIssue::test_command:
      return std::unexpected(MakeSetupError{tests, _("Enter a test executable followed by its arguments.")});
    case MakeIssue::compile_directory:
      return std::unexpected(MakeSetupError{compile_directory,
                                           _("Select a compilation database directory inside this workspace.")});
    case MakeIssue::none:
      return candidate;
  }
  std::unreachable();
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
  auto* exchange = plainroot_ui_wrap_create_v1(context_, 8, 8, 0);
  append(body, exchange);
  setup.import_profile = button(exchange, _("Import Build Profile…"), [this] { choose_build_profile(false); });
  setup.export_profile = button(exchange, _("Export Build Profile…"), [this] { choose_build_profile(true); });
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
  const auto option = [&](std::string_view label, BuildSystem value) {
    append(setup.backend, plainroot_ui_list_box_option_create_v1(
        context_, label.data(), label.size(), static_cast<int32_t>(value), 0));
  };
  option(_("Meson and Ninja"), BuildSystem::meson);
  option("Make", BuildSystem::make);
  option(_("CMake and Ninja"), BuildSystem::cmake);
  setup.make_form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, setup.make_form);
  const auto input_field = [&](plainroot_ui_widget* group, std::string_view label,
                               std::string_view example) {
    auto* input = plainroot_ui_text_field_create_v1(
        context_, "", 0, example.data(), example.size(), build_setup_field_limit, 0,
        [](void* data, plainroot_ui_widget*) { static_cast<Workbench*>(data)->update_build_setup(); }, this);
    (void)plainroot_ui_widget_set_accessible_name_v1(input, label.data(), label.size());
    (void)plainroot_ui_widget_set_text_direction_v1(input, PLAINROOT_UI_TEXT_LTR);
    append(group, input);
    return input;
  };
  const auto field = [&](MakeField index, std::string_view label, std::string_view example) {
    auto* group = field_group(setup.make_form, label);
    setup.groups[index] = group;
    setup.fields[index] = input_field(group, label, example);
  };
  field(makefile, _("Makefile path"), "Makefile");
  field(directory, _("Working directory"), ".");
  field(targets, _("Build targets"), "app docs");
  field(tests, _("Test command (optional)"), "make check");
  field(compile_directory, _("Compilation database directory (optional)"), "build");
  setup.database = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(setup.make_form, setup.database);
  setup.cmake_form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, setup.cmake_form);
  const std::string_view source_name = _("CMake source directory");
  setup.cmake_source_group = field_group(setup.cmake_form, source_name);
  setup.cmake_source = input_field(setup.cmake_source_group, source_name, ".");
  const std::string_view database_name = _("Export compilation database");
  setup.cmake_database = plainroot_ui_checkbox_create_v1(
      context_, database_name.data(), database_name.size(), 1, 0, nullptr, nullptr);
  append(setup.cmake_form, setup.cmake_database);
  setup.message = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(setup.panel, setup.message);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, name.data(), name.size(), 0);
  append(setup.panel, actions);
  setup.apply = button(actions, _("Use Build System"), [this] { apply_build_setup(); });
  (void)plainroot_ui_button_set_style_v1(setup.apply, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  button(actions, _("Back to Files"), [this] { show(Page::files); focus_tree(); });
  reset_build_setup();
}

void Workbench::reset_build_setup(std::optional<BuildSystem> generated) {
  auto preferences = generated ? BuildPreferences{} : load_build_preferences(root_).value_or(BuildPreferences{});
  if (generated == BuildSystem::make)
    preferences.setup = MakeSetupFields{"Makefile", ".", "all", "make check", ""};
  else if (generated == BuildSystem::cmake)
    preferences.setup = CMakeProfile{};
  set_build_preferences(std::move(preferences));
}

bool Workbench::valid_build_setup(const BuildPreferences& preferences) const {
  if (const auto* make = std::get_if<MakeSetupFields>(&preferences.setup))
    return make_candidate(root_, *make).has_value();
  if (const auto* cmake = std::get_if<CMakeProfile>(&preferences.setup))
    return !cmake_source_directory(root_, *cmake).empty();
  return true;
}

void Workbench::set_build_preferences(BuildPreferences preferences) {
  auto& setup = build_setup_;
  setup.preferences = std::move(preferences);
  setup.active = std::monostate{};
  auto system = BuildSystem::meson;
  const MakeSetupFields defaults{"Makefile", ".", "", "", ""};
  const auto* make = std::get_if<MakeSetupFields>(&setup.preferences.setup);
  const auto* cmake = std::get_if<CMakeProfile>(&setup.preferences.setup);
  if (make) {
    system = BuildSystem::make;
    if (auto candidate = make_candidate(root_, *make)) setup.active = std::move(*candidate);
  } else if (cmake) {
    system = BuildSystem::cmake;
    if (!cmake_source_directory(root_, *cmake).empty()) setup.active = *cmake;
  }

  const auto& fields = make ? *make : defaults;
  for (size_t i = 0; i < fields.size(); ++i) set_text(setup.fields[i], fields[i]);
  set_text(setup.cmake_source, cmake ? cmake->source_directory.native() : ".");
  (void)plainroot_ui_checkbox_set_checked_v1(setup.cmake_database,
                                            !cmake || cmake->export_compile_commands);
  (void)plainroot_ui_dropdown_set_value_v1(setup.backend, static_cast<int32_t>(system));
  setup.restoring = true;
  (void)plainroot_ui_dropdown_set_value_v1(profile_menu_, setup.preferences.release ? 1 : 0);
  (void)plainroot_ui_dropdown_set_value_v1(compiler_menu_, static_cast<int32_t>(setup.preferences.compiler));
  setup.restoring = false;
  update_build_setup();
}

bool Workbench::persist_build_setup() {
  auto& preferences = build_setup_.preferences;
  preferences.release = selected_value(profile_menu_) == 1;
  preferences.compiler = static_cast<Compiler>(selected_value(compiler_menu_));
  return save_build_preferences(root_, preferences);
}

void Workbench::change_build_variant() {
  if (root_.empty() || build_setup_.restoring) return;
  change_language_profile();
  if (!persist_build_setup()) status(_("Unable to save the workspace build profile."));
}

const char* Workbench::active_build_message() const {
  switch (build_system(build_setup_.active)) {
    case BuildSystem::make: return _("Make is active for this workspace.");
    case BuildSystem::cmake: return _("CMake is active for this workspace.");
    default: return _("Meson is active for this workspace.");
  }
}

void Workbench::update_build_setup() {
  const auto system = static_cast<BuildSystem>(selected_value(build_setup_.backend));
  (void)plainroot_ui_widget_set_visible_v1(build_setup_.make_form, system == BuildSystem::make);
  (void)plainroot_ui_widget_set_visible_v1(build_setup_.cmake_form, system == BuildSystem::cmake);
  for (auto* group : build_setup_.groups) (void)plainroot_ui_form_field_set_error_v1(group, "", 0);
  (void)plainroot_ui_form_field_set_error_v1(build_setup_.cmake_source_group, "", 0);
  set_text(build_setup_.message, active_build_message());
  inspect_make_profile();
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::inspect_make_profile() {
  const auto& setup = build_setup_;
  if (static_cast<BuildSystem>(selected_value(setup.backend)) != BuildSystem::make) return;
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
  const auto field_error = [&](plainroot_ui_widget* group, plainroot_ui_widget* input,
                                std::string_view message) {
      (void)plainroot_ui_form_field_set_error_v1(group, message.data(), message.size());
      (void)plainroot_ui_widget_accessibility_perform_action_v1(
          input, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
      (void)plainroot_toolkit_window_request_redraw(window_);
  };
  const auto system = static_cast<BuildSystem>(selected_value(setup.backend));
  if (system == BuildSystem::make) {
    MakeSetupFields fields;
    for (size_t i = 0; i < fields.size(); ++i) fields[i] = field_text(setup.fields[i]);
    auto candidate = make_candidate(root_, fields);
    if (!candidate) {
      const auto& [field, message] = candidate.error();
      return field_error(setup.groups[field], setup.fields[field], message);
    }
    setup.active = std::move(*candidate);
    setup.preferences.setup = std::move(fields);
  } else if (system == BuildSystem::cmake) {
    uint32_t export_database = 0;
    (void)plainroot_ui_checkbox_get_checked_v1(setup.cmake_database, &export_database);
    CMakeProfile candidate{field_text(setup.cmake_source), export_database != 0};
    if (cmake_source_directory(root_, candidate).empty())
      return field_error(setup.cmake_source_group, setup.cmake_source,
                         _("Select a folder with CMakeLists.txt inside this workspace."));
    setup.active = candidate;
    setup.preferences.setup = std::move(candidate);
  } else {
    setup.active = std::monostate{};
    setup.preferences.setup = std::monostate{};
  }
  update_build_setup();
  change_language_profile();
  show(Page::files);
  update();
  focus_tree();
  status(persist_build_setup() ? active_build_message() : _("Unable to save the workspace build profile."));
}

}  // namespace plainroot::ide
