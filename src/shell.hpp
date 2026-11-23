#pragma once

#include <plainroot/ui/widgets.h>

#include <array>
#include <string_view>

namespace plainroot::ide {

struct ShellRegion {
  std::string_view id;
  plainroot_ui_widget* widget;
};
using ShellRegions = std::array<ShellRegion, 6>;

inline bool mount_shell_region(plainroot_ui_widget* slot, const ShellRegion& region) {
  return slot && region.widget &&
      plainroot_ui_widget_set_flex_v1(slot, region.id == "work_area" ? 1.0F : 0.0F) ==
          PLAINROOT_UI_RESULT_OK &&
      plainroot_ui_widget_add_child_v1(slot, region.widget) == PLAINROOT_UI_RESULT_OK;
}

}  // namespace plainroot::ide
