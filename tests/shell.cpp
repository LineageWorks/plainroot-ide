#include "design/generated/application.hpp"
#include "shell.hpp"

#include <plainroot/toolkit/toolkit.h>
#include <plainroot/toolkit_lua/toolkit_lua.h>

#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
namespace generated = plainroot_generated_view;
using namespace plainroot::ide;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

struct Fixture {
  std::unique_ptr<plainroot_ui_context, decltype(&plainroot_ui_context_destroy)>
      context{nullptr, plainroot_ui_context_destroy};
  ShellRegions regions{};
  plainroot_ui_widget* open = nullptr;
  plainroot_ui_widget* create = nullptr;
  int actions = 0;
  std::size_t mounted = 0;

  Fixture(const char* language, uint32_t direction) {
    plainroot_toolkit_font_resolver_options_v1 fonts_options{};
    fonts_options.struct_size = sizeof(fonts_options);
    fonts_options.language = language;
    const std::unique_ptr<plainroot_toolkit_font_set, decltype(&plainroot_toolkit_font_set_destroy)>
        fonts(plainroot_toolkit_font_set_create_v1(&fonts_options), plainroot_toolkit_font_set_destroy);
    plainroot_ui_context_options_v5 options{};
    options.struct_size = sizeof(options);
    options.base.struct_size = sizeof(options.base);
    options.base.base.struct_size = sizeof(options.base.base);
    options.base.base.base.struct_size = sizeof(options.base.base.base);
    auto& base = options.base.base.base.base;
    base.struct_size = sizeof(base);
    base.language = language;
    base.text_direction = direction;
    context.reset(plainroot_toolkit_ui_context_create_with_fonts_v1(fonts.get(), &options));
    check(context != nullptr, "create shell test context");

    auto* controls = plainroot_ui_box_create_v1(context.get(), PLAINROOT_UI_AXIS_HORIZONTAL, 8, 0);
    open = plainroot_ui_button_create_v1(context.get(), "Open Folder", 11, 0,
        [](void* data, plainroot_ui_widget*) { ++static_cast<Fixture*>(data)->actions; }, this);
    create = plainroot_ui_button_create_v1(context.get(), "New Project", 11, 0,
        [](void* data, plainroot_ui_widget*) { static_cast<Fixture*>(data)->actions += 10; }, this);
    check(plainroot_ui_widget_add_child_v1(controls, open) == PLAINROOT_UI_RESULT_OK &&
          plainroot_ui_widget_add_child_v1(controls, create) == PLAINROOT_UI_RESULT_OK,
          "attach native shell actions");
    const auto region = [this](std::string_view id) {
      return ShellRegion{id, plainroot_ui_box_create_v1(context.get(), PLAINROOT_UI_AXIS_VERTICAL, 0,
          id == "work_area" ? 1.0F : 0.0F)};
    };
    regions = {{{"workspace_actions", controls}, region("workspace_title"), region("navigation"),
                region("work_area"), region("project_tasks"), region("status")}};
  }

  void mount(std::string_view id, plainroot_ui_widget* slot) {
    const auto found = std::ranges::find(regions, id, &ShellRegion::id);
    check(found != regions.end() && mount_shell_region(slot, *found), "bind a native shell region");
    ++mounted;
  }

  void press(uint32_t key) {
    plainroot_ui_event_v1 event{};
    event.struct_size = sizeof(event);
    event.type = PLAINROOT_UI_EVENT_KEY_DOWN;
    event.key = key;
    check(plainroot_ui_context_handle_event_v1(context.get(), &event) == PLAINROOT_UI_RESULT_OK,
          "dispatch workbench key");
    event.type = PLAINROOT_UI_EVENT_KEY_UP;
    check(plainroot_ui_context_handle_event_v1(context.get(), &event) == PLAINROOT_UI_RESULT_OK,
          "release workbench key");
  }

  void exercise(plainroot_ui_widget* root) {
    check(root && mounted == regions.size() &&
          plainroot_ui_context_set_root_v1(context.get(), root) == PLAINROOT_UI_RESULT_OK,
          "install the generated shell and all native regions");
    for (const auto& [width, height] : {std::pair{390.0F, 844.0F}, {768.0F, 1024.0F}, {1366.0F, 768.0F}}) {
      const plainroot_ui_rect_v1 bounds{sizeof(bounds), 0, 0, width, height};
      check(plainroot_ui_context_layout_v1(context.get(), &bounds) == PLAINROOT_UI_RESULT_OK, "lay out the shell");
    }
    check(plainroot_ui_widget_accessibility_perform_action_v1(open, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS) ==
          PLAINROOT_UI_RESULT_OK, "focus the native Open Folder action");
    press(PLAINROOT_UI_KEY_ENTER);
    check(actions == 1, "dispatch the first action exactly once");
    press(PLAINROOT_UI_KEY_TAB);
    plainroot_ui_accessibility_info_v1 info{};
    info.struct_size = sizeof(info);
    check(plainroot_ui_widget_accessibility_v1(create, &info) == PLAINROOT_UI_RESULT_OK &&
          (info.state & PLAINROOT_UI_WIDGET_STATE_FOCUSED), "Tab moves to the next native action");
    press(PLAINROOT_UI_KEY_ENTER);
    check(actions == 11, "dispatch the next action exactly once");
  }
};

void compare_shells(const char* language, uint32_t direction, const char* lua_path) {
  Fixture cpp(language, direction);
  generated::Host host{};
  host.data = &cpp;
  host.slot = [](void* data, std::string_view id, plainroot_ui_widget* slot) {
    static_cast<Fixture*>(data)->mount(id, slot);
  };
  cpp.exercise(generated::create_workspace(cpp.context.get(), host));

  Fixture lua(language, direction);
  auto* parent = plainroot_ui_box_create_v1(lua.context.get(), PLAINROOT_UI_AXIS_VERTICAL, 0, 1);
  plainroot_toolkit_lua_view_options_v1 options{};
  options.struct_size = sizeof(options);
  plainroot_toolkit_lua_view* loaded = nullptr;
  std::array<char, 512> error{};
  check(plainroot_toolkit_lua_view_create_v1(lua.context.get(), parent, lua_path, &options,
      &loaded, error.data(), error.size()) == PLAINROOT_TOOLKIT_LUA_RESULT_OK, error.data());
  const auto cleanup = [](plainroot_toolkit_lua_view* view) {
    (void)plainroot_toolkit_lua_view_destroy_v1(view, nullptr, 0);
  };
  const std::unique_ptr<plainroot_toolkit_lua_view, decltype(cleanup)> view(loaded, cleanup);
  for (const auto& region : lua.regions)
    lua.mount(region.id, plainroot_toolkit_lua_view_get_slot_v1(loaded, region.id.data(), region.id.size()));
  lua.exercise(parent);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  try {
    compare_shells("en", PLAINROOT_UI_TEXT_LTR, argv[1]);
    compare_shells("ar", PLAINROOT_UI_TEXT_RTL, argv[1]);
    compare_shells("he", PLAINROOT_UI_TEXT_RTL, argv[1]);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
