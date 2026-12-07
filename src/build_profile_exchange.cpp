#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

namespace plainroot::ide {
namespace {

constexpr std::string_view suggested_name = "project.plainroot-build.ini";

void summary_span(plainroot_ui_widget* widget, std::string_view text, uint32_t decorations = 0) {
  (void)plainroot_ui_rich_text_append_v1(widget, text.data(), text.size(),
      PLAINROOT_UI_COLOR_ON_SURFACE_V3, decorations, nullptr, 0, nullptr, nullptr);
}

void summary_line(plainroot_ui_widget* widget, const char* label, std::string_view value) {
  summary_span(widget, label, PLAINROOT_UI_RICH_TEXT_BOLD);
  summary_span(widget, "\n");
  summary_span(widget, value);
  summary_span(widget, "\n\n");
}

const char* export_result(BuildProfileExport result) {
  switch (result) {
    case BuildProfileExport::saved: return _("Build profile exported.");
    case BuildProfileExport::invalid: return _("Use project paths and a portable test executable before exporting.");
    case BuildProfileExport::exists: return _("A file with that name already exists. Choose a new name.");
    case BuildProfileExport::failed: return _("Unable to export the build profile.");
  }
  return _("Unable to export the build profile.");
}

}  // namespace

void Workbench::choose_build_profile(bool exporting) {
  if (!window_ || root_.empty() || process_active_ || debug_.active || choosing_) return;
  plainroot_toolkit_file_chooser_options_v1 options{};
  options.struct_size = sizeof(options);
  options.mode = exporting ? PLAINROOT_TOOLKIT_FILE_CHOOSER_SAVE_FILE : PLAINROOT_TOOLKIT_FILE_CHOOSER_OPEN_FILES;
  const std::string_view title = exporting ? _("Export Build Profile…") : _("Import Build Profile…");
  options.title_utf8 = title.data();
  options.title_length = title.size();
  options.initial_folder_bytes = root_.c_str();
  options.initial_folder_length = root_.native().size();
  if (exporting) {
    options.suggested_name_utf8 = suggested_name.data();
    options.suggested_name_length = suggested_name.size();
  }
  build_setup_.chooser_workspace = generation_;
  build_setup_.exporting = exporting;
  choosing_ = plainroot_toolkit_window_show_file_chooser_v1(window_, &options,
      [](void* data, plainroot_toolkit_window*, plainroot_toolkit_file_chooser_result_v1 result,
         const plainroot_toolkit_file_selection_v1* selection, uint32_t count, const char*) {
        auto& self = *static_cast<Workbench*>(data);
        self.choosing_ = false;
        if (self.build_setup_.chooser_workspace != self.generation_ ||
            result == PLAINROOT_TOOLKIT_FILE_CHOOSER_CANCELLED)
          return;
        if (result != PLAINROOT_TOOLKIT_FILE_CHOOSER_ACCEPTED || count != 1 ||
            !selection || !selection[0].local_path_bytes || !selection[0].local_path_length) {
          self.status(_("Choose a local build profile file."));
          return;
        }
        self.transfer_build_profile(Path(std::string(selection[0].local_path_bytes,
                                                    selection[0].local_path_length)),
                                    self.build_setup_.exporting);
      }, this) == PLAINROOT_TOOLKIT_RESULT_OK;
  if (choosing_) ++build_setup_.transfer_request;
  else status(_("Unable to open the file chooser."));
}

void Workbench::transfer_build_profile(Path path, bool exporting) {
  if (process_active_ || debug_.active) return;
  const auto workspace = root_;
  const auto generation = generation_;
  const auto request = build_setup_.transfer_request;
  if (exporting) {
    const auto preferences = build_setup_.preferences;
    if (files_.submit([this, path = std::move(path), workspace, generation, request, preferences] {
          const auto result = write_portable_build_profile(path, workspace, preferences);
          post([this, generation, request, result] {
            if (generation == generation_ && request == build_setup_.transfer_request)
              status(export_result(result));
          });
        })) return;
  } else if (files_.submit([this, path = std::move(path), workspace, generation, request] {
        auto settings = read_portable_build_profile(path, workspace);
        post([this, generation, request, settings = std::move(settings)]() mutable {
          if (generation != generation_ || request != build_setup_.transfer_request ||
              page_ != Page::build_setup || choosing_ || process_active_ || debug_.active) return;
          if (!settings) status(_("Unable to read a valid portable build profile."));
          else if (!valid_build_setup(*settings)) status(_("This build profile does not match the open workspace."));
          else show_build_profile_import(std::move(*settings));
        });
      })) return;
  status(_("The file queue is full. Try again."));
}

void Workbench::show_build_profile_import(BuildPreferences preferences) {
  auto& setup = build_setup_;
  if (!setup.import_dialog) {
    setup.import_dialog = plainroot_ui_padding_create_v1(context_, 20, 16, 20, 16, 1);
    auto* body = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
    append(setup.import_dialog, body);
    const std::string_view heading = _("Review Build Profile");
    append(body, plainroot_ui_label_create_v1(context_, heading.data(), heading.size(),
                                             PLAINROOT_UI_COLOR_PRIMARY_V3, 0));
    auto* scroll = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
    append(body, scroll);
    setup.import_summary = plainroot_ui_rich_text_create_v1(context_, 0, 0);
    append(scroll, setup.import_summary);
    auto* actions = plainroot_ui_wrap_create_v1(context_, 8, 8, 0);
    append(body, actions);
    setup.cancel_import = button(actions, _("Cancel"),
        [this] { (void)plainroot_ui_context_dismiss_modal_v1(context_); });
    auto* apply = button(actions, _("Apply Profile"), [this] { apply_build_profile_import(); });
    (void)plainroot_ui_button_set_style_v1(apply, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  }

  auto* summary = setup.import_summary;
  (void)plainroot_ui_rich_text_clear_v1(summary);
  const auto* make = std::get_if<MakeSetupFields>(&preferences.setup);
  const auto* cmake = std::get_if<CMakeProfile>(&preferences.setup);
  summary_line(summary, _("Build system"), make ? "Make" : cmake ? _("CMake and Ninja") : _("Meson and Ninja"));
  if (make) {
    summary_line(summary, _("Makefile path"), (*make)[makefile]);
    summary_line(summary, _("Working directory"), (*make)[directory]);
    summary_line(summary, _("Build targets"), (*make)[targets]);
    if (!(*make)[compile_directory].empty())
      summary_line(summary, _("Compilation database directory (optional)"), (*make)[compile_directory]);
    if (!(*make)[tests].empty()) summary_line(summary, _("Test command (optional)"), (*make)[tests]);
  } else {
    const auto compiler = preferences.compiler == Compiler::gcc ? "GCC" :
                          preferences.compiler == Compiler::clang ? "Clang" : _("System");
    summary_line(summary, _("Compiler"), compiler);
    summary_line(summary, _("Build profile"), preferences.release ? _("Release") : _("Debug"));
    if (cmake) {
      summary_line(summary, _("CMake source directory"), cmake->source_directory.native());
      summary_line(summary, _("Export compilation database"), cmake->export_compile_commands ? _("On") : _("Off"));
    }
  }

  plainroot_ui_modal_options_v1 options{};
  options.struct_size = sizeof(options);
  options.dismiss_on_escape = 1;
  options.width = 520;
  options.height = 440;
  setup.incoming = std::move(preferences);
  if (plainroot_ui_context_show_modal_v1(context_, setup.import_dialog, &options,
      [](void* data, uint32_t) { static_cast<Workbench*>(data)->build_setup_.incoming.reset(); },
      this) == PLAINROOT_UI_RESULT_OK) {
    (void)plainroot_ui_widget_accessibility_perform_action_v1(setup.cancel_import,
                                                            PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  } else {
    setup.incoming.reset();
  }
}

void Workbench::apply_build_profile_import() {
  if (!build_setup_.incoming || root_.empty() || process_active_ || debug_.active) return;
  auto settings = *build_setup_.incoming;
  if (plainroot_ui_context_dismiss_modal_immediately_v1(context_) != PLAINROOT_UI_RESULT_OK) return;
  if (build_setup_.chooser_workspace != generation_) return;
  if (!valid_build_setup(settings)) {
    status(_("This build profile does not match the open workspace."));
    return;
  }
  if (!save_build_preferences(root_, settings)) {
    status(_("Unable to save the workspace build profile."));
    return;
  }
  set_build_preferences(std::move(settings));
  change_language_profile();
  update();
  status(_("Build profile imported."));
}

}  // namespace plainroot::ide
