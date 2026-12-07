#include "workbench.hpp"

#include "shell.hpp"

#include <plainroot/core/filesystem.hpp>
#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/style.h>
#include <plainroot/ui/content.h>

#include <glib.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <unistd.h>

namespace plainroot::ide {
namespace {

uint32_t length(std::string_view value) { return static_cast<uint32_t>(value.size()); }

void enabled(plainroot_ui_widget* widget, bool state) {
  if (widget) (void)plainroot_ui_widget_set_enabled_v1(widget, state);
}

void visible(plainroot_ui_widget* widget, bool state) {
  (void)plainroot_ui_widget_set_visible_v1(widget, state);
}

void text(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), length(value));
}

std::filesystem::path wrap_column_path() {
  return std::filesystem::path(g_get_user_config_dir()) / "plainroot" / "ide" / "wrap-column";
}

std::optional<uint32_t> wrap_column_value(std::string_view value) {
  if (value.empty() || value.size() > 4) return std::nullopt;
  uint32_t column = 0;
  const auto end = value.data() + value.size();
  const auto [parsed, error] = std::from_chars(value.data(), end, column);
  if (error != std::errc{} || parsed != end || column > 1000) return std::nullopt;
  return column;
}

}  // namespace

std::string display_text(std::string_view bytes) {
  std::string cleaned;
  for (unsigned char c : bytes) {
    if (c >= 32 || c == '\n' || c == '\t') cleaned.push_back(static_cast<char>(c));
  }
  auto* valid = g_utf8_make_valid(cleaned.data(), cleaned.size());
  std::string result(valid);
  g_free(valid);
  return result;
}

std::string visible_review_bytes(std::string_view text) {
  std::string output;
  for (size_t p = 0; p < text.size();) {
    const char* start = text.data() + p;
    const auto character = g_utf8_get_char(start);
    const auto count = static_cast<size_t>(g_utf8_next_char(start) - start);
    if ((g_unichar_iscntrl(character) && character != '\n' && character != '\t') ||
        g_unichar_type(character) == G_UNICODE_FORMAT) {
      char escaped[16];
      g_snprintf(escaped, sizeof(escaped), "\\u{%04X}", character);
      output += escaped;
    } else output.append(start, count);
    p += count;
  }
  return output;
}

FileWorker::FileWorker() : thread_([this](std::stop_token stop) {
  while (true) {
    std::function<void()> task;
    {
      std::unique_lock lock(mutex_);
      wake_.wait(lock, stop, [this] { return !tasks_.empty(); });
      if (stop.stop_requested()) return;
      task = std::move(tasks_.front());
      tasks_.pop_front();
    }
    task();
  }
}) {}

FileWorker::~FileWorker() {
  stop();
}

void FileWorker::stop() {
  if (!thread_.joinable()) return;
  thread_.request_stop();
  wake_.notify_all();
  thread_.join();
}

bool FileWorker::submit(std::function<void()> task) {
  std::lock_guard lock(mutex_);
  if (tasks_.size() >= 32) return false;
  tasks_.push_back(std::move(task));
  wake_.notify_one();
  return true;
}

Workbench::Workbench(plainroot_toolkit_application* application)
    : application_(application), source_analysis_([this](uint64_t revision, SourceAnalysis::Ranges ranges) {
        post([this, revision, ranges = std::move(ranges)] {
          if (!source_analysis_.current(revision)) return;
          if (plainroot_ui_text_area_set_color_ranges_v1(editor_, ranges.data(), ranges.size()) ==
                  PLAINROOT_UI_RESULT_OK && window_)
            (void)plainroot_toolkit_window_request_redraw(window_);
        });
      }), language_worker_([this](uint64_t revision, LanguageResult result) {
        post([this, revision, result = std::move(result)]() mutable {
          if (language_worker_.current(revision)) show_language_result(std::move(result));
        });
      }), debug_worker_([this](uint64_t generation, DebugSnapshot snapshot) {
        post([this, generation, snapshot = std::move(snapshot)]() mutable {
          show_debug_result(generation, std::move(snapshot));
        });
      }) {}

Workbench::~Workbench() {
  debug_worker_.stop();
  language_worker_.stop();
  source_analysis_.stop();
  folders_.stop();
  files_.stop();
  if (process_.joinable()) {
    process_.request_stop();
    process_.join();
  }
  if (root_lease_ != -1) close(root_lease_);
  if (context_) plainroot_ui_context_destroy(context_);
}

plainroot_ui_widget* Workbench::box(uint32_t axis, float weight) {
  return plainroot_ui_box_create_v1(context_, axis, 8, weight);
}

void Workbench::append(plainroot_ui_widget* parent, plainroot_ui_widget* child) {
  if (!parent || !child || plainroot_ui_widget_add_child_v1(parent, child) != PLAINROOT_UI_RESULT_OK)
    throw std::runtime_error("could not compose workbench");
}

plainroot_ui_widget* Workbench::button(plainroot_ui_widget* parent, const char* label,
                                      std::function<void()> action) {
  auto& binding = buttons_.emplace_back(Button{std::move(action)});
  binding.widget = plainroot_ui_button_create_v1(context_, label, length(label), 0,
      [](void* data, plainroot_ui_widget*) { static_cast<Button*>(data)->action(); }, &binding);
  (void)plainroot_ui_button_set_style_v1(binding.widget, PLAINROOT_UI_BUTTON_STYLE_TEXT);
  append(parent, binding.widget);
  return binding.widget;
}

void Workbench::post(std::function<void()> task) {
  auto* callback = new std::function<void()>(std::move(task));
  if (plainroot_toolkit_application_post_v1(application_,
      [](void* data) { (*static_cast<std::function<void()>*>(data))(); },
      callback, [](void* data) { delete static_cast<std::function<void()>*>(data); }) != PLAINROOT_TOOLKIT_RESULT_OK)
    delete callback;
}

void Workbench::show_wrap_column() {
  uint32_t column = 0;
  (void)plainroot_ui_text_area_get_wrap_column_v1(editor_, &column);
  text(wrap_field_, std::to_string(column));
  set_wrap_column_error("");
  plainroot_ui_modal_options_v1 options{};
  options.struct_size = sizeof(options);
  options.dismiss_on_escape = 1;
  options.dismiss_on_backdrop = 1;
  options.width = 420.0F;
  if (plainroot_ui_context_show_modal_v1(context_, wrap_dialog_, &options, nullptr, nullptr) ==
      PLAINROOT_UI_RESULT_OK)
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        wrap_field_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
}

void Workbench::set_wrap_column_error(std::string_view message) {
  (void)plainroot_ui_form_field_set_error_v1(wrap_group_, message.data(), length(message));
  (void)plainroot_ui_widget_set_accessible_description_v1(wrap_field_, message.data(), length(message));
}

void Workbench::apply_wrap_column() {
  const char* value = nullptr;
  uint32_t bytes = 0;
  if (plainroot_ui_text_field_get_text_v1(wrap_field_, &value, &bytes) != PLAINROOT_UI_RESULT_OK)
    return;
  const auto column = wrap_column_value(std::string_view(value, bytes));
  if (!column) {
    set_wrap_column_error(_("Enter a wrap column from 0 to 1000."));
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        wrap_field_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
    return;
  }
  (void)plainroot_ui_context_dismiss_modal_v1(context_);
  (void)plainroot_ui_text_area_set_wrap_column_v1(editor_, *column);
  const auto path = wrap_column_path();
  plainroot::core::filesystem::WriteOptions options;
  options.flags = PLAINROOT_CORE_FS_WRITE_DURABLE;
  options.file_mode = 0600;
  if (plainroot::core::filesystem::create_directories(path.parent_path().native()) != PLAINROOT_CORE_FS_OK ||
      plainroot::core::filesystem::write_utf8(path.native(), std::to_string(*column), options) != PLAINROOT_CORE_FS_OK)
    status(_("Unable to save the wrap column."));
}

plainroot_ui_widget* Workbench::make_tree() {
  return plainroot_ui_tree_create_v1(context_, _("Project files"), length(_("Project files")), 1,
      [](void* data, plainroot_ui_widget*, const plainroot_ui_tree_event_v1* event) {
        auto& self = *static_cast<Workbench*>(data);
        const auto found = self.nodes_.find(event->node_id);
        if (found == self.nodes_.end()) return;
        if (event->kind == PLAINROOT_UI_TREE_EVENT_CHILDREN_REQUESTED)
          self.list_children(event->node_id, event->request_token);
        if (event->kind == PLAINROOT_UI_TREE_EVENT_NODE_ACTIVATED) {
          if (found->second.directory)
            (void)plainroot_ui_tree_set_expanded_v1(self.tree_, event->node_id, 1);
          else if (self.can_leave()) self.open_file(found->second.path);
        }
      }, this);
}

bool Workbench::initialize(const char* language) {
  plainroot_toolkit_font_resolver_options_v1 font_options{};
  font_options.struct_size = sizeof(font_options);
  font_options.language = language;
  auto* fonts = plainroot_toolkit_font_set_create_v1(&font_options);
  if (!fonts) return false;
  plainroot_ui_context_options_v5 options{};
  options.struct_size = sizeof(options);
  options.base.struct_size = sizeof(options.base);
  options.base.base.struct_size = sizeof(options.base.base);
  options.base.base.base.struct_size = sizeof(options.base.base.base);
  auto& base = options.base.base.base.base;
  base.struct_size = sizeof(base);
  base.language = language;
  base.text_direction = plainroot_i18n_get_layout_direction_for_tag_v1(language) ==
      PLAINROOT_I18N_LAYOUT_DIRECTION_RTL ? PLAINROOT_UI_TEXT_RTL : PLAINROOT_UI_TEXT_LTR;
  context_ = plainroot_toolkit_ui_context_create_with_fonts_v1(fonts, &options);
  plainroot_toolkit_font_set_destroy(fonts);
  if (!context_) return false;

  auto* heading = plainroot_ui_toolbar_create_v1(context_, _("Workspace actions"), length(_("Workspace actions")), 0);
  const auto label = [&](std::string_view value, uint32_t color) {
    return plainroot_ui_label_create_v1(context_, value.data(), length(value), color, 0);
  };
  auto* padding = plainroot_ui_padding_create_v1(context_, 12, 8, 12, 8, 1);
  button(heading, _("Open Folder"), [this] { choose_folder(false); });
  button(heading, _("New Project"), [this] { new_project(); });
  save_button_ = button(heading, _("Save"), [this] { save(); });
  undo_button_ = button(heading, _("Undo"), [this] { history(false); });
  redo_button_ = button(heading, _("Redo"), [this] { history(true); });
  discard_button_ = button(heading, _("Revert Edits"), [this] {
    if (document_ && !saving_) {
      syncing_ = true;
      (void)plainroot_ui_widget_set_enabled_v1(editor_, false);
      syncing_ = false;
      open_file(plainroot_editor_document_path_v1(document_.get()), 0);
    }
  });
  diff_button_ = button(heading, _("Git Diff"), [this] { git_diff(); });

  workspace_title_ = label(_("No workspace open"), PLAINROOT_UI_COLOR_PRIMARY_V3);
  auto* navigation = plainroot_ui_toolbar_create_v1(context_, _("Workbench panes"), length(_("Workbench panes")), 0);
  button(navigation, _("Files"), [this] { show(Page::files); focus_tree(); });
  button(navigation, _("Editor"), [this] {
    show_editor_tab();
    (void)plainroot_ui_widget_accessibility_perform_action_v1(editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  button(navigation, _("Output"), [this] { show(Page::output); });
  button(navigation, _("Wrap column"), [this] { show_wrap_column(); });

  work_area_ = box(PLAINROOT_UI_AXIS_HORIZONTAL, 1);
  tree_panel_ = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 0.28F);
  append(work_area_, tree_panel_);
  tree_content_ = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(tree_panel_, tree_content_);
  tree_ = make_tree();
  append(tree_content_, tree_);
  document_panel_ = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, document_panel_);
  filename_ = label(_("Select a file to edit"), PLAINROOT_UI_COLOR_ON_SURFACE_V3);
  append(document_panel_, filename_);
  editor_ = plainroot_ui_text_area_create_v1(context_, "", 0, "", 0, editor_byte_limit, 14, 1,
      [](void* data, plainroot_ui_widget* widget) {
        auto& self = *static_cast<Workbench*>(data);
        if (self.syncing_ || !self.document_ || self.opening_ || self.saving_ || self.review_.applying) return;
        const char* value = nullptr;
        uint32_t size = 0;
        size_t anchor = 0, cursor = 0;
        (void)plainroot_ui_text_field_get_text_v1(widget, &value, &size);
        (void)plainroot_ui_text_area_get_selection_v1(widget, &anchor, &cursor);
        if (plainroot_editor_document_edit_v1(self.document_.get(), value, size, anchor, cursor)) {
          self.refresh_source_analysis(std::string_view(value, size));
        } else {
          self.status(_("The edit could not be applied."));
          self.sync_editor();
        }
        self.update();
      }, this);
  (void)plainroot_ui_widget_set_accessible_name_v1(editor_, _("Source editor"), length(_("Source editor")));
  (void)plainroot_ui_text_area_set_line_numbers_v1(editor_, 1);
  plainroot::core::filesystem::Buffer wrap_setting;
  plainroot::core::filesystem::ReadOptions wrap_read;
  wrap_read.maximum_bytes = 16;
  if (plainroot::core::filesystem::read_utf8(wrap_column_path().native(), wrap_setting,
                                            wrap_read) == PLAINROOT_CORE_FS_OK)
    (void)plainroot_ui_text_area_set_wrap_column_v1(editor_,
        wrap_column_value(wrap_setting.text()).value_or(0));
  (void)plainroot_ui_widget_set_text_direction_v1(editor_, PLAINROOT_UI_TEXT_LTR);
  (void)plainroot_ui_widget_set_input_callbacks_v1(editor_,
      [](void* data, plainroot_ui_widget*, const plainroot_ui_event_v1* event, uint8_t* handled) {
        auto& self = *static_cast<Workbench*>(data);
        if (!self.document_ || self.opening_ || self.saving_ ||
            event->type != PLAINROOT_UI_EVENT_KEY_DOWN || event->key != PLAINROOT_UI_KEY_ENTER ||
            (event->modifiers & (PLAINROOT_UI_MODIFIER_CONTROL | PLAINROOT_UI_MODIFIER_ALT |
                                 PLAINROOT_UI_MODIFIER_SUPER | PLAINROOT_UI_MODIFIER_SHIFT)))
          return PLAINROOT_UI_RESULT_OK;
        return self.insert_indented_newline(handled);
      }, nullptr, nullptr, this);
  make_document_tabs();

  wrap_dialog_ = box(PLAINROOT_UI_AXIS_VERTICAL);
  const std::string_view wrap_label = _("Wrap column (0 uses the editor width)");
  wrap_group_ = plainroot_ui_form_field_create_v1(context_, wrap_label.data(), length(wrap_label), "", 0, 4, 0);
  append(wrap_dialog_, wrap_group_);
  wrap_field_ = plainroot_ui_text_field_create_v1(context_, "", 0, nullptr, 0, 32, 0,
      [](void* data, plainroot_ui_widget*) { static_cast<Workbench*>(data)->set_wrap_column_error(""); },
      this);
  append(wrap_group_, wrap_field_);
  (void)plainroot_ui_widget_set_text_direction_v1(wrap_field_, PLAINROOT_UI_TEXT_LTR);
  (void)plainroot_ui_widget_set_accessible_name_v1(wrap_field_,
      _("Wrap column"), length(_("Wrap column")));
  (void)plainroot_ui_text_field_set_submit_callback_v1(wrap_field_,
      [](void* data, plainroot_ui_widget*) { static_cast<Workbench*>(data)->apply_wrap_column(); },
      this);
  auto* wrap_actions = plainroot_ui_wrap_create_v1(context_, 8, 8, 0);
  append(wrap_dialog_, wrap_actions);
  button(wrap_actions, _("Apply"), [this] { apply_wrap_column(); });
  button(wrap_actions, _("Cancel"), [this] { (void)plainroot_ui_context_dismiss_modal_v1(context_); });

  output_panel_ = box(PLAINROOT_UI_AXIS_VERTICAL, 0.72F);
  append(work_area_, output_panel_);
  diagnostic_button_ = button(output_panel_, _("Open Diagnostic"), [this] {
    if (diagnostic_ && can_leave()) open_file(diagnostic_->path, diagnostic_->line);
  });
  visible(diagnostic_button_, false);
  output_scroll_ = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(output_panel_, output_scroll_);
  set_output(_("Build output and Git changes appear here."));
  make_language_panel(navigation);
  make_debug_panel(navigation);
  refresh_debug_panel();
  make_review_panel(navigation);
  make_owner_panel();
#ifdef PLAINROOT_IDE_CONNECTIONS
  make_connections(navigation);
  make_github(navigation);
#endif
  make_codex(navigation);

  auto* tasks = plainroot_ui_toolbar_create_v1(context_, _("Project tasks"), length(_("Project tasks")), 0);
  project_tasks_ = tasks;
  const auto dropdown = [&](const char* label, std::initializer_list<const char*> items) {
    auto* menu = plainroot_ui_dropdown_create_v1(context_, label, length(label), 0,
        [](void* data, plainroot_ui_widget*) {
          static_cast<Workbench*>(data)->change_build_variant();
        }, this);
    int32_t index = 0;
    for (const auto* name : items)
      append(menu, plainroot_ui_list_box_option_create_v1(context_, name, length(name), index++, 0));
    (void)plainroot_ui_dropdown_set_value_v1(menu, 0);
    append(tasks, menu);
    return menu;
  };
  profile_menu_ = dropdown(_("Build profile"), {_("Debug"), _("Release")});
  compiler_menu_ = dropdown(_("Compiler"), {_("System"), "GCC", "Clang"});
  auto task = [&](const char* title, BuildAction action) {
    build_buttons_.emplace_back(action, button(tasks, title, [this, action] { build(action); }));
  };
  task(_("Configure"), BuildAction::configure);
  task(_("Build"), BuildAction::build);
  task(_("Test"), BuildAction::test);
  task(_("Discover CTest Tests"), BuildAction::discover);
  task(_("Run"), BuildAction::run);
  task(_("Stage Install"), BuildAction::stage);
  cancel_button_ = button(tasks, _("Cancel Task"), [this] {
    if (process_active_) process_.request_stop();
  });
  make_build_setup(tasks);
  message_ = label(_("Open a folder or create a project."), PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3);
  struct Mount {
    ShellRegions regions;
    std::size_t filled = 0;
  } mount{{{ {"workspace_actions", heading}, {"workspace_title", workspace_title_},
             {"navigation", navigation}, {"work_area", work_area_},
             {"project_tasks", tasks}, {"status", message_} }}};
  shell_host_.data = &mount;
  shell_host_.slot = [](void* data, std::string_view id, plainroot_ui_widget* slot) {
    auto& mount = *static_cast<Mount*>(data);
    const auto found = std::ranges::find(mount.regions, id, &ShellRegion::id);
    if (found != mount.regions.end() && mount_shell_region(slot, *found)) ++mount.filled;
  };
  auto* root = plainroot_generated_view::create_workspace(context_, shell_host_);
  shell_host_.data = nullptr;
  shell_host_.slot = nullptr;
  if (!root || mount.filled != mount.regions.size()) return false;
  append(padding, root);
  if (plainroot_ui_context_set_root_v1(context_, padding) != PLAINROOT_UI_RESULT_OK) return false;
  refresh_review();
  show(Page::files);
  return true;
}

void Workbench::attach(plainroot_toolkit_window* window) {
  window_ = window;
  (void)plainroot_toolkit_window_set_resize_callback_v1(window_,
      [](void* data, plainroot_toolkit_window*, const plainroot_toolkit_window_state_v1*,
         const plainroot_ui_rect_v1* bounds) {
        auto& self = *static_cast<Workbench*>(data);
        self.compact_ = bounds && bounds->width < 660;
        self.show(self.page_);
      }, this);
  const std::array<std::string_view, 5> commands{"open-folder", "new-project", "save", "undo", "redo"};
  const auto& configured = plainroot_generated_view::shortcuts;
  std::array<plainroot_toolkit_shortcut_v1, configured.size()> shortcuts{};
  for (std::size_t i = 0; i < configured.size(); ++i) {
    const auto& shortcut = configured[i];
    const auto command = std::ranges::find(commands, shortcut.command);
    if (shortcut.scope != "window" || command == commands.end())
      throw std::runtime_error("unexpected shortcut in Designer workbench");
    auto& entry = shortcuts[i];
    entry.struct_size = sizeof(entry);
    entry.action_id = shortcut.command.data();
    entry.user_data = &buttons_[std::distance(commands.begin(), command)];
    entry.callback = [](void* data, plainroot_toolkit_application*, plainroot_toolkit_window*, const char*) {
      static_cast<Button*>(data)->action();
    };
    if (plainroot_toolkit_shortcut_parse_v1(shortcut.chord.data(), &entry.key, &entry.modifiers) !=
        PLAINROOT_TOOLKIT_RESULT_OK)
      throw std::runtime_error("could not parse workbench keyboard shortcuts");
  }
  if (plainroot_toolkit_window_set_shortcuts_v1(window_, shortcuts.data(), shortcuts.size()) !=
      PLAINROOT_TOOLKIT_RESULT_OK)
    throw std::runtime_error("could not register workbench keyboard shortcuts");
}

int Workbench::close_requested(void* data, plainroot_toolkit_window*) {
  return static_cast<Workbench*>(data)->can_leave();
}

bool Workbench::can_leave() {
  if (saving_ || opening_ || creating_ || review_.applying) {
    status(_("Wait for the current file operation."));
    return false;
  }
  if (document_ && plainroot_editor_document_dirty_v1(document_.get())) {
    status(_("Save or revert your edits before leaving this file."));
    return false;
  }
  return true;
}

void Workbench::status(std::string_view message) {
  if (message_) text(message_, message);
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::update() {
  const bool file_ready = document_ && !opening_ && !saving_ && !review_.applying;
  const bool dirty = file_ready && plainroot_editor_document_dirty_v1(document_.get());
  enabled(editor_, file_ready);
  enabled(save_button_, dirty);
  enabled(discard_button_, dirty);
  enabled(undo_button_, file_ready);
  enabled(redo_button_, file_ready);
  enabled(diff_button_, file_ready && !process_active_);
  const bool build_ready = !root_.empty() && !process_active_ && !debug_.active;
  const auto* make = std::get_if<MakeProfile>(&build_setup_.active);
  const bool cmake = std::holds_alternative<CMakeProfile>(build_setup_.active);
  for (const auto& [action, button] : build_buttons_) {
    bool supported = action != BuildAction::discover;
    if (make)
      supported = action == BuildAction::build || (action == BuildAction::test && !make->test_command.empty());
    if (cmake) supported = action != BuildAction::run;
    visible(button, supported);
    enabled(button, build_ready && supported);
  }
  visible(profile_menu_, !make);
  visible(compiler_menu_, !make);
  enabled(profile_menu_, build_ready && !make);
  enabled(compiler_menu_, build_ready && !make);
  enabled(build_setup_.open, build_ready);
  enabled(build_setup_.apply, build_ready);
  enabled(build_setup_.import_profile, build_ready);
  enabled(build_setup_.export_profile, build_ready);
  enabled(cancel_button_, process_active_);
  update_language_controls();
  update_debug_controls();
  update_review_controls();
  update_owner_controls();
#ifdef PLAINROOT_IDE_CONNECTIONS
  update_connections();
  update_github();
#endif
  update_codex();
  if (file_ready) {
    const Path path(plainroot_editor_document_path_v1(document_.get()));
    text(filename_, display_text(path.filename().string()) + (dirty ? " *" : ""));
  }
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::show(Page page) {
  if (page != Page::language) (void)plainroot_ui_menu_set_open_v1(language_.mode_menu, 0);
  page_ = page;
  const bool dedicated = page == Page::debugger || page == Page::review || page == Page::owner ||
      page == Page::build_setup || page == Page::connections || page == Page::github || page == Page::codex;
  visible(tree_panel_, page == Page::files || (!compact_ && !dedicated));
  const bool show_document = page == Page::editor || (!compact_ && page == Page::files);
  visible(document_panel_, show_document);
  if (document_visible_ != show_document) {
    document_visible_ = show_document;
    refresh_document_view();
  }
  visible(output_panel_, page == Page::output);
  visible(language_.panel, page == Page::language);
  visible(debug_.panel, page == Page::debugger);
  visible(review_.panel, page == Page::review);
  visible(owner_review_.panel, page == Page::owner);
  visible(build_setup_.panel, page == Page::build_setup);
#ifdef PLAINROOT_IDE_CONNECTIONS
  visible(connections_.panel, page == Page::connections);
  visible(github_.panel, page == Page::github);
#endif
  if (codex_.panel) visible(codex_.panel, page == Page::codex);
  visible(project_tasks_, !dedicated && (!compact_ || page != Page::language));
  if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
}

void Workbench::focus_tree() {
  (void)plainroot_ui_tree_focus_node_v1(tree_, root_node_);
}

void Workbench::set_output(std::string_view output) {
  if (output_text_) (void)plainroot_ui_widget_destroy_subtree_v1(output_text_);
  const auto value = display_text(output);
  output_text_ = plainroot_ui_code_block_create_v1(context_, value.data(), length(value), 0, 18, 1);
  append(output_scroll_, output_text_);
}

}  // namespace plainroot::ide
