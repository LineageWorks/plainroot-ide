#include "workbench.hpp"

#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

#include <algorithm>

namespace plainroot::ide {
namespace {

void label(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

bool active(DebugPhase phase) {
  return phase == DebugPhase::starting || phase == DebugPhase::running || phase == DebugPhase::stopped;
}

std::string describe(const DebugLocation& location, const std::filesystem::path& root) {
  if (!location.line || location.file.empty()) return {};
  const auto relative = location.file.lexically_relative(root);
  return display_text(relative.string()) + ":" + std::to_string(location.line);
}

const char* issue_text(DebugIssue issue) {
  switch (issue) {
    case DebugIssue::unavailable: return _("GDB is unavailable.");
    case DebugIssue::invalid_selection: return _("Select a saved source file in this workspace.");
    case DebugIssue::breakpoint_unavailable: return _("GDB could not set the breakpoint. Check the line and build with debug symbols.");
    case DebugIssue::missing_build: return _("Build the selected Debug profile before launching.");
    case DebugIssue::ambiguous_build: return _("The selected build has multiple executables.");
    default: return _("The debugger session failed.");
  }
}

}  // namespace

void Workbench::make_debug_panel(plainroot_ui_widget* navigation) {
  const std::string_view name = _("Debugger");
  debug_.open = button(navigation, name.data(), [this] {
    show(Page::debugger);
    auto* focus = debug_.active ? debug_.terminate :
        debug_.breakpoint.line ? debug_.launch : debug_.set_breakpoint;
    (void)plainroot_ui_widget_accessibility_perform_action_v1(focus, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  debug_.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, debug_.panel);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, name.data(), name.size(), 0);
  append(debug_.panel, actions);
  debug_.set_breakpoint = button(actions, _("Set Breakpoint at Cursor"), [this] { set_debug_breakpoint(); });
  debug_.launch = button(actions, _("Start Debugging"), [this] { start_debugging(); });
  debug_.next = button(actions, _("Step Over"), [this] { advance_debugger(DebugAction::next); });
  debug_.step = button(actions, _("Step Into"), [this] { advance_debugger(DebugAction::step); });
  debug_.resume = button(actions, _("Continue"), [this] { advance_debugger(DebugAction::resume); });
  debug_.terminate = button(actions, _("Terminate Debugging"), [this] {
    if (!debug_.active) return;
    debug_worker_.terminate();
    debug_.waiting = true;
    update();
  });
  debug_.location = button(actions, _("Open Debug Location"), [this] {
    const auto& frame = debug_.snapshot.location;
    if (frame.line && can_leave()) open_file(frame.file, frame.line, {}, true);
  });
  debug_.point = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_V3, 0);
  (void)plainroot_ui_widget_set_text_direction_v1(debug_.point, PLAINROOT_UI_TEXT_LTR);
  append(debug_.panel, debug_.point);
  debug_.status = plainroot_ui_label_create_v1(context_, "", 0, PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0);
  append(debug_.panel, debug_.status);
  debug_.output = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(debug_.panel, debug_.output);
}

void Workbench::set_debug_breakpoint() {
  if (!document_ || opening_ || saving_ || debug_.active ||
      (source_mode_ != PLAINROOT_SOURCE_C && source_mode_ != PLAINROOT_SOURCE_CPP) ||
      plainroot_editor_document_dirty_v1(document_.get()))
    return;
  size_t anchor = 0, cursor = 0, size = 0;
  if (plainroot_ui_text_area_get_selection_v1(editor_, &anchor, &cursor) != PLAINROOT_UI_RESULT_OK) return;
  const auto* value = plainroot_editor_document_text_v1(document_.get(), &size);
  auto prefix = std::string_view(value ? value : "", size).substr(0, cursor);
  size_t line = 1;
  while (!prefix.empty()) {
    const auto end = prefix.find_first_of("\r\n");
    if (end == prefix.npos) break;
    prefix.remove_prefix(end + (prefix.substr(end).starts_with("\r\n") ? 2 : 1));
    ++line;
  }
  debug_.breakpoint = {Path(plainroot_editor_document_path_v1(document_.get())), line};
  debug_.snapshot = {};
  refresh_debug_panel();
  update();
}

void Workbench::start_debugging() {
  if (root_.empty() || build_system(build_setup_.active) != BuildSystem::meson ||
      process_active_ || debug_.active ||
      !debug_.breakpoint.line || !can_leave()) return;
  if (!debug_worker_.start(generation_, active_profile(), debug_.breakpoint)) return;
  debug_.active = true;
  debug_.waiting = false;
  debug_.snapshot = {};
  debug_.snapshot.phase = DebugPhase::starting;
  refresh_debug_panel();
  update();
}

void Workbench::advance_debugger(DebugAction action) {
  if (!debug_.active || debug_.waiting || debug_.snapshot.phase != DebugPhase::stopped) return;
  debug_.waiting = true;
  debug_worker_.advance(action);
  update();
}

void Workbench::show_debug_result(uint64_t generation, DebugSnapshot snapshot) {
  debug_.active = active(snapshot.phase);
  debug_.waiting = false;
  if (generation == generation_) {
    debug_.snapshot = std::move(snapshot);
    refresh_debug_panel();
  }
  update();
}

void Workbench::clear_debug_workspace() {
  debug_worker_.terminate();
  debug_.waiting = debug_.active;
  debug_.breakpoint = {};
  debug_.snapshot = {};
  refresh_debug_panel();
}

void Workbench::update_debug_controls() {
  const bool ready = !root_.empty();
  const bool saved = document_ && !opening_ && !saving_ &&
      !plainroot_editor_document_dirty_v1(document_.get());
  const bool source = source_mode_ == PLAINROOT_SOURCE_C || source_mode_ == PLAINROOT_SOURCE_CPP;
  const bool stopped = debug_.active && !debug_.waiting && debug_.snapshot.phase == DebugPhase::stopped;
  const bool locate = stopped && debug_.snapshot.location.line && saved;
  const auto enable = [](plainroot_ui_widget* widget, bool value) {
    (void)plainroot_ui_widget_set_enabled_v1(widget, value);
  };
  enable(debug_.open, ready);
  enable(debug_.set_breakpoint, ready && saved && source && !debug_.active);
  enable(debug_.launch, ready && build_system(build_setup_.active) == BuildSystem::meson &&
      debug_.breakpoint.line && !debug_.active && !process_active_ && (!document_ || saved));
  enable(debug_.next, stopped);
  enable(debug_.step, stopped);
  enable(debug_.resume, stopped);
  enable(debug_.terminate, debug_.active);
  enable(debug_.location, locate);
}

void Workbench::refresh_debug_panel() {
  const auto& result = debug_.snapshot;
  const auto& location = result.location.line ? result.location : debug_.breakpoint;
  label(debug_.point, describe(location, root_));
  switch (result.phase) {
    case DebugPhase::starting: label(debug_.status, _("Starting GDB…")); break;
    case DebugPhase::running: label(debug_.status, _("Debuggee running.")); break;
    case DebugPhase::stopped: label(debug_.status, _("Debuggee paused.")); break;
    case DebugPhase::exited: label(debug_.status, _("Debuggee exited.")); break;
    case DebugPhase::terminated: label(debug_.status, _("Debug session terminated.")); break;
    case DebugPhase::failed:
      label(debug_.status, result.issue != DebugIssue::none ? issue_text(result.issue)
          : debug_.breakpoint.line ? _("Breakpoint set.") : _("Set a breakpoint in a saved C or C++ file."));
      break;
  }
  std::string output = result.detail;
  if (result.phase == DebugPhase::stopped) {
    if (result.locals.empty() && output.empty()) output = _("No local variables.");
    for (const auto& local : result.locals) {
      if (!output.empty()) output += '\n';
      output += local.name;
      if (!local.type.empty()) output += " (" + local.type + ")";
      if (!local.value.empty()) output += " = " + local.value;
    }
  }
  if (debug_.text) {
    (void)plainroot_ui_widget_destroy_subtree_v1(debug_.text);
    debug_.text = nullptr;
  }
  if (!output.empty()) {
    const auto clean = display_text(output);
    debug_.text = plainroot_ui_code_block_create_v1(context_, clean.data(), clean.size(), 0, 10, 1);
    append(debug_.output, debug_.text);
  }
}

}  // namespace plainroot::ide
