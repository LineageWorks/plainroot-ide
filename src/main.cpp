#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>

#include <array>
#include <cstdio>
#include <exception>
#include <string_view>

int main(int argc, char** argv) {
  std::array<char, 512> error{};
  plainroot_i18n_options_v1 locale{};
  locale.struct_size = sizeof(locale);
  if (plainroot_i18n_initialize_v1(&locale, error.data(), error.size()) != PLAINROOT_I18N_RESULT_OK ||
      plainroot_i18n_bind_domain_v1("plainroot-ide", nullptr, error.data(), error.size()) != PLAINROOT_I18N_RESULT_OK) {
    std::fprintf(stderr, "%s\n", error.data());
    return 1;
  }
  if (argc > 2 || (argc == 2 && std::string_view(argv[1]) == "--help")) {
    std::puts(_("Usage: plainroot-ide [FOLDER]"));
    return argc > 2 ? 2 : 0;
  }

  plainroot_toolkit_application_options_v1 app_options{};
  app_options.struct_size = sizeof(app_options);
  auto* app = plainroot_toolkit_application_create_v1(&app_options, error.data(), error.size());
  if (!app) {
    std::fprintf(stderr, "%s\n", error.data());
    return 1;
  }
  int exit_code = 1;
  {
    plainroot::ide::Workbench workbench(app);
    plainroot_toolkit_window* window = nullptr;
    try {
      if (workbench.initialize(plainroot_i18n_language_tag_v1())) {
        plainroot_toolkit_window_options_v1 options{};
        options.struct_size = sizeof(options);
        options.title = plainroot_generated_view::application_name.data();
        options.app_id = plainroot_generated_view::application_id.data();
        options.initial_width = 1080;
        options.initial_height = 700;
        options.minimum_width = 360;
        options.minimum_height = 420;
        options.ui_context = workbench.context();
        if (plainroot_toolkit_window_create_v1(app, &options, plainroot::ide::Workbench::close_requested,
                &workbench, &window, error.data(), error.size()) == PLAINROOT_TOOLKIT_RESULT_OK) {
          workbench.attach(window);
          if (argc == 2) workbench.open_workspace(argv[1]);
          exit_code = plainroot_toolkit_application_run_v1(app, error.data(), error.size()) ==
              PLAINROOT_TOOLKIT_RESULT_OK ? 0 : 1;
        }
      }
    } catch (const std::exception& failure) {
      std::fprintf(stderr, "%s\n", failure.what());
    }
    if (window) (void)plainroot_toolkit_window_destroy(window);
  }
  if (exit_code != 0)
    std::fprintf(stderr, "%s %s\n", _("Unable to start Plainroot IDE."), error.data());
  plainroot_toolkit_application_destroy(app);
  return exit_code;
}
