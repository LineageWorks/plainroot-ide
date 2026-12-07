#include "workbench.hpp"

#include <plainroot/core/filesystem.hpp>
#include <plainroot/i18n/i18n.h>

#include <glib.h>

#include <algorithm>
#include <array>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace plainroot::ide {
namespace fs = std::filesystem;
namespace {

plainroot_ui_tree_node_v1 tree_node(uint64_t id, uint64_t parent, uint64_t order,
                                    const std::string& name, bool directory) {
  plainroot_ui_tree_node_v1 node{};
  node.struct_size = sizeof(node);
  node.id = id;
  node.parent_id = parent;
  node.sibling_order = order;
  node.label_utf8 = name.data();
  node.label_length = name.size();
  node.icon = directory ? PLAINROOT_UI_ICON_FOLDER : PLAINROOT_UI_ICON_INSERT_DRIVE_FILE;
  node.enabled = node.visible = node.selectable = true;
  node.can_have_children = directory;
  node.children_state = directory ? PLAINROOT_UI_TREE_CHILDREN_UNLOADED
                                  : PLAINROOT_UI_TREE_CHILDREN_LOADED;
  return node;
}

}  // namespace

void Workbench::choose_folder(bool create) {
  if (!window_ || choosing_ || (create && !can_leave())) return;
  const char* title = create ? _("Choose the parent folder") : _("Open Folder");
  plainroot_toolkit_file_chooser_options_v1 options{};
  options.struct_size = sizeof(options);
  options.mode = PLAINROOT_TOOLKIT_FILE_CHOOSER_SELECT_FOLDER;
  options.title_utf8 = title;
  options.title_length = std::char_traits<char>::length(title);
  if (!root_.empty()) {
    options.initial_folder_bytes = root_.c_str();
    options.initial_folder_length = root_.native().size();
  }
  chooser_creates_ = create;
  choosing_ = true;
  const auto started = plainroot_toolkit_window_show_file_chooser_v1(
      window_, &options,
      [](void* data, plainroot_toolkit_window*, plainroot_toolkit_file_chooser_result_v1 result,
         const plainroot_toolkit_file_selection_v1* selection, uint32_t count, const char*) {
        auto& self = *static_cast<Workbench*>(data);
        self.choosing_ = false;
        if (result == PLAINROOT_TOOLKIT_FILE_CHOOSER_CANCELLED) {
          if (self.chooser_creates_) self.show_project_wizard();
          return;
        }
        if (result != PLAINROOT_TOOLKIT_FILE_CHOOSER_ACCEPTED || !count || !selection ||
            !selection[0].local_path_bytes || !selection[0].local_path_length) {
          if (self.chooser_creates_)
            self.show_project_wizard(_("The folder picker could not select a local folder. Enter its path instead."));
          else
            self.status(_("Choose an accessible local folder."));
          return;
        }
        Path path(std::string(selection[0].local_path_bytes, selection[0].local_path_length));
        if (self.chooser_creates_) self.create_project_at(std::move(path));
        else self.open_workspace(std::move(path));
      }, this);
  if (started != PLAINROOT_TOOLKIT_RESULT_OK) {
    choosing_ = false;
    if (create) show_project_wizard(_("The folder picker could not select a local folder. Enter its path instead."));
    else status(_("Unable to open the folder chooser."));
  }
}

void Workbench::create_project_at(Path parent) {
  if (!can_leave()) {
    show_project_wizard();
    return;
  }
  if (reviewed_files_.empty()) {
    show_project_wizard(_("Project creation failed."));
    return;
  }
  creating_ = true;
  status(_("Creating project…"));
  if (!files_.submit([this, parent = std::move(parent), spec = reviewed_, files = reviewed_files_] {
        const auto error = generate_project(parent, spec.name, files);
        post([this, destination = parent / spec.name, backend = spec.build_system, error] {
          creating_ = false;
          if (!error) {
            open_workspace(std::move(destination), backend);
            return;
          }
          const char* message = _("Project creation failed.");
          if (error == std::errc::file_exists)
            message = _("That project folder already exists.");
          else if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory)
            message = _("The parent folder does not exist or is not a directory.");
          else if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
                   error == std::errc::read_only_file_system)
            message = _("The parent folder is not writable.");
          else if (error == std::errc::no_space_on_device)
            message = _("There is not enough space to create the project.");
          status("");
          show_project_wizard(message);
        });
      })) {
    creating_ = false;
    status("");
    show_project_wizard(_("The file queue is full. Try again."));
  }
}

void Workbench::open_workspace(Path path, std::optional<BuildSystem> generated) {
  if (!can_leave()) return;
  const auto request = ++chooser_generation_;
  auto fd = std::shared_ptr<int>(new int(-1), [](int* descriptor) {
    if (*descriptor >= 0) close(*descriptor);
    delete descriptor;
  });
  if (!folders_.submit([this, path = std::move(path), request, fd, generated] {
        std::error_code error;
        const auto absolute = fs::canonical(path, error);
        if (!error) *fd = open(absolute.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        post([this, absolute, request, fd, generated] {
          if (request != chooser_generation_ || !can_leave()) return;
          if (*fd < 0) {
            status(_("Unable to open the workspace."));
            return;
          }
          set_workspace(absolute, std::exchange(*fd, -1), generated);
        });
      })) status(_("The file queue is full. Try again."));
}

void Workbench::set_workspace(Path path, int lease, std::optional<BuildSystem> generated) {
  if (root_node_) {
    auto* replacement = make_tree();
    if (!replacement || plainroot_ui_widget_add_child_v1(tree_content_, replacement) != PLAINROOT_UI_RESULT_OK) {
      if (replacement) (void)plainroot_ui_widget_destroy_subtree_v1(replacement);
      close(lease);
      status(_("Unable to display project files."));
      return;
    }
    (void)plainroot_ui_widget_destroy_subtree_v1(tree_);
    tree_ = replacement;
  }
  ++generation_;
  ++open_generation_;
  clear_debug_workspace();
  clear_owner_review();
  review_.proposal.reset();
  review_.result.reset();
  review_.decisions.clear();
  language_.enabled = false;
  (void)plainroot_ui_menu_set_open_v1(language_.mode_menu, 0);
  language_worker_.reset();
  clear_language_result();
  set_language_message("");
  (void)plainroot_ui_widget_set_text_v1(language_.interpreter, "python3", 7);
  (void)plainroot_ui_widget_set_text_v1(language_.recipe, "", 0);
  if (process_.joinable()) process_.request_stop();
#ifdef PLAINROOT_IDE_CONNECTIONS
  reset_connections();
  reset_github();
#endif
  reset_codex();
  nodes_.clear();
  if (root_lease_ >= 0) close(root_lease_);
  root_lease_ = lease;
  root_ = std::move(path);
  reset_build_setup(generated);
  root_node_ = next_node_++;
  nodes_.emplace(root_node_, Node{root_, true});
  const auto label = display_text(root_.filename().empty() ? root_.string() : root_.filename().string());
  const auto title = display_text(root_.string());
  (void)plainroot_ui_widget_set_text_direction_v1(workspace_title_, PLAINROOT_UI_TEXT_LTR);
  (void)plainroot_ui_widget_set_text_v1(workspace_title_, title.data(), title.size());
  auto root = tree_node(root_node_, 0, 0, label, true);
  if (plainroot_ui_tree_apply_nodes_v1(tree_, &root, 1) != PLAINROOT_UI_RESULT_OK) {
    status(_("Unable to display project files."));
    return;
  }
  document_.reset();
  document_owner_ = DocumentOwner::none;
  project_source_hint_.reset();
  source_modes_.clear();
  diagnostic_.reset();
  (void)plainroot_ui_widget_set_visible_v1(diagnostic_button_, false);
  const auto* placeholder = _("Select a file to edit");
  (void)plainroot_ui_widget_set_text_v1(filename_, placeholder, std::char_traits<char>::length(placeholder));
  set_output(_("Build output and Git changes appear here."));
  (void)plainroot_ui_tabs_set_active_v1(document_tabs_, static_cast<uint32_t>(DocumentTab::editor));
  sync_editor();
  show(Page::files);
  focus_tree();
  (void)plainroot_ui_tree_set_expanded_v1(tree_, root_node_, 1);
  status(!generated || persist_build_setup() ? _("Workspace ready.")
                                              : _("Unable to save the workspace build profile."));
  refresh_review();
}

void Workbench::list_children(uint64_t node, uint64_t token) {
  const auto current = generation_;
  const auto path = nodes_.at(node).path;
  if (!files_.submit([this, current, node, token, path] {
        plainroot::core::filesystem::DirectoryListing entries;
        const bool ok = plainroot::core::filesystem::list_directory(path.string(), entries) == PLAINROOT_CORE_FS_OK;
        std::vector<std::pair<std::string, bool>> children;
        for (size_t i = 0; ok && i < entries.size(); ++i) {
          plainroot::core::filesystem::Entry entry;
          if (entries.get(i, entry) == PLAINROOT_CORE_FS_OK &&
              (entry.kind == PLAINROOT_CORE_FS_ENTRY_DIRECTORY ||
               entry.kind == PLAINROOT_CORE_FS_ENTRY_REGULAR_FILE) &&
              entry.name != ".git") {
            children.emplace_back(entry.name, entry.kind == PLAINROOT_CORE_FS_ENTRY_DIRECTORY);
          }
        }
        std::sort(children.begin(), children.end(), [](const auto& left, const auto& right) {
          if (left.second != right.second) return left.second;
          return left.first < right.first;
        });
        post([this, current, node, token, path, ok, children = std::move(children)] {
          if (current != generation_ || !nodes_.contains(node)) return;
          std::vector<std::string> labels;
          std::vector<plainroot_ui_tree_node_v1> rows;
          labels.reserve(children.size());
          rows.reserve(children.size());
          for (const auto& [name, directory] : children) {
            const auto id = next_node_++;
            labels.push_back(display_text(name));
            rows.push_back(tree_node(id, node, rows.size(), labels.back(), directory));
            nodes_.emplace(id, Node{path / name, directory});
          }
          const char* error = ok ? "" : _("Unable to read this folder.");
          uint8_t accepted = false;
          const auto result = plainroot_ui_tree_complete_children_v1(
              tree_, node, token, rows.data(), rows.size(),
              ok ? PLAINROOT_UI_TREE_CHILDREN_LOADED : PLAINROOT_UI_TREE_CHILDREN_ERROR,
              error, std::char_traits<char>::length(error), &accepted);
          if (!accepted || result != PLAINROOT_UI_RESULT_OK)
            for (const auto& row : rows) nodes_.erase(row.id);
          if (window_) (void)plainroot_toolkit_window_request_redraw(window_);
        });
      })) {
    uint8_t accepted = false;
    const char* error = _("The file queue is full. Try again.");
    (void)plainroot_ui_tree_complete_children_v1(tree_, node, token, nullptr, 0,
        PLAINROOT_UI_TREE_CHILDREN_ERROR, error, std::char_traits<char>::length(error), &accepted);
  }
}

void Workbench::open_file(Path path, std::size_t line, std::optional<ClangdDefinition> target,
                          bool verify_local) {
  if (opening_ || saving_ || review_.applying) return;
  const auto current = ++open_generation_;
  opening_ = true;
  (void)plainroot_ui_menu_set_open_v1(language_.mode_menu, 0);
  if (language_.enabled) {
    language_worker_.submit({});
    clear_language_result();
  }
  update();
  if (!files_.submit([this, path = std::move(path), line, current, root = root_, target = std::move(target), verify_local] {
        const std::string path_string = path.string();
        plainroot::core::filesystem::Metadata info;
        auto result = plainroot::core::filesystem::stat(path_string, info);
        if (target || verify_local) {
          std::error_code error;
          const auto relative = path.lexically_relative(root);
          if (fs::canonical(path, error) != path || error || relative.empty() || *relative.begin() == "..")
            result = PLAINROOT_CORE_FS_INVALID_ARGUMENT;
        }
        if (result == PLAINROOT_CORE_FS_OK && info.kind != PLAINROOT_CORE_FS_ENTRY_REGULAR_FILE)
          result = PLAINROOT_CORE_FS_INVALID_ARGUMENT;
        if (result == PLAINROOT_CORE_FS_OK && info.size_bytes >= editor_byte_limit)
          result = PLAINROOT_CORE_FS_TOO_LARGE;
        auto next = std::shared_ptr<plainroot_editor_document>(
            plainroot_editor_document_create_v1(), plainroot_editor_document_release_v1);
        if (result == PLAINROOT_CORE_FS_OK)
          result = next ? plainroot_editor_document_open_v1(next.get(), path_string.c_str(), editor_byte_limit - 1)
                        : PLAINROOT_CORE_FS_OUT_OF_MEMORY;
        std::optional<plainroot_source_language_v1> hint;
        if (result == PLAINROOT_CORE_FS_OK && path.extension() == ".h") {
          auto candidate = path;
          std::error_code error;
          if (fs::is_regular_file(candidate.replace_extension(".c"), error) &&
              !fs::is_regular_file(candidate.replace_extension(".cpp"), error) &&
              !fs::is_regular_file(candidate.replace_extension(".cc"), error) &&
              !fs::is_regular_file(candidate.replace_extension(".cxx"), error) &&
              !fs::is_regular_file(candidate.replace_extension(".C"), error))
            hint = PLAINROOT_SOURCE_C;
        }
        auto owner = DocumentOwner::none;
        if (result == PLAINROOT_CORE_FS_OK) {
          size_t size = 0;
          const auto* text = plainroot_editor_document_text_v1(next.get(), &size);
          owner = document_owner(path_string, std::string_view(text ? text : "", size));
        }
        post([this, next, result, current, line, path_string, root, target, hint, owner] {
          if (current != open_generation_) return;
          opening_ = false;
          if (result == PLAINROOT_CORE_FS_TOO_LARGE) {
            char* argv[] = {const_cast<char*>("plainroot-editor"),
                            const_cast<char*>(path_string.c_str()), nullptr};
            GError* error = nullptr;
            const auto flags = static_cast<GSpawnFlags>(
                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL);
            if (g_spawn_async(root.c_str(), argv, nullptr, flags, nullptr, nullptr, nullptr, &error))
              status(_("Sent the file to Plainroot Editor."));
            else {
              status(_("Plainroot Editor is unavailable."));
              g_clear_error(&error);
            }
          } else if (result != PLAINROOT_CORE_FS_OK) {
            status(_("Unable to open this text file."));
            if (language_.enabled) request_language(LanguageAction::diagnostics);
          } else {
            if (!document_ || Path(plainroot_editor_document_path_v1(document_.get())) != Path(path_string))
              (void)plainroot_ui_widget_set_text_v1(language_.recipe, "", 0);
            document_ = next;
            document_owner_ = owner;
            project_source_hint_ = hint;
            show_editor_tab();
            sync_editor();
            update();
            (void)plainroot_ui_widget_accessibility_perform_action_v1(
                editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
            if (target) {
              size_t size = 0;
              const char* text = plainroot_editor_document_text_v1(document_.get(), &size);
              const auto offset = from_lsp_position(std::string_view(text, size), target->position, target->encoding);
              if (offset) place_cursor(*offset);
              else scroll_to_line(target->position.line + 1);
            } else scroll_to_line(line ? line : 1);
            status(_("File opened."));
          }
          update();
        });
      })) {
    opening_ = false;
    if (language_.enabled) request_language(LanguageAction::diagnostics);
    status(_("The file queue is full. Try again."));
    update();
  }
}

void Workbench::sync_editor() {
  std::size_t size = 0;
  const char* value = plainroot_editor_document_text_v1(document_.get(), &size);
  syncing_ = true;
  const auto result = plainroot_ui_widget_set_text_v1(editor_, value ? value : "", size);
  syncing_ = false;
  if (result == PLAINROOT_UI_RESULT_OK) refresh_source_analysis(std::string_view(value ? value : "", size));
}

void Workbench::refresh_source_analysis(std::string_view text) {
  const char* path = plainroot_editor_document_path_v1(document_.get());
  (void)plainroot_ui_text_area_set_color_ranges_v1(editor_, nullptr, 0);
  auto mode = project_source_hint_;
  if (path) {
    const auto chosen = source_modes_.find(Path(path));
    if (chosen != source_modes_.end()) mode = chosen->second;
  }
  source_mode_ = source_analysis_.submit(path ? path : "", text, mode);
  refresh_document_view();
  set_language_message("");
  if (language_.enabled) request_language(LanguageAction::diagnostics);
}

plainroot_ui_result_v1 Workbench::insert_indented_newline(uint8_t* handled) {
  const char* value = nullptr;
  uint32_t size = 0;
  size_t anchor = 0, cursor = 0;
  if (plainroot_ui_text_field_get_text_v1(editor_, &value, &size) != PLAINROOT_UI_RESULT_OK ||
      plainroot_ui_text_area_get_selection_v1(editor_, &anchor, &cursor) != PLAINROOT_UI_RESULT_OK)
    return PLAINROOT_UI_RESULT_OK;
  const size_t begin = std::min(anchor, cursor);
  const size_t end = std::max(anchor, cursor);
  const size_t search_start = begin > 16385 ? begin - 16385 : 0;
  const auto suffix = std::string_view(value, size).substr(search_start, begin - search_start);
  const auto newline = suffix.rfind('\n');
  if (newline == suffix.npos && search_start != 0) return PLAINROOT_UI_RESULT_OK;
  const auto line = newline == suffix.npos ? suffix : suffix.substr(newline + 1);
  plainroot_source_indent_v1 indent{};
  indent.struct_size = sizeof(indent);
  if (plainroot_source_indent_after_v1(source_mode_, line.data(), line.size(), &indent) != PLAINROOT_SOURCE_OK ||
      (!indent.prefix_bytes && !indent.extra_level))
    return PLAINROOT_UI_RESULT_OK;
  constexpr size_t max_indentation = 256;
  if (indent.prefix_bytes > max_indentation) return PLAINROOT_UI_RESULT_OK;
  const auto prefix = line.substr(0, indent.prefix_bytes);
  const bool tabs = prefix.find('\t') != prefix.npos;
  const size_t width = !indent.extra_level ? 0 : tabs ? 1 : source_mode_ == PLAINROOT_SOURCE_MESON ? 2 : 4;
  const size_t insertion_size = prefix.size() + width + 1;
  if (insertion_size > max_indentation + 1 || size - (end - begin) + insertion_size > editor_byte_limit)
    return PLAINROOT_UI_RESULT_OK;
  std::array<char, max_indentation + 1> insertion;
  insertion[0] = '\n';
  std::copy(prefix.begin(), prefix.end(), insertion.begin() + 1);
  std::fill_n(insertion.begin() + 1 + prefix.size(), width, tabs ? '\t' : ' ');
  *handled = PLAINROOT_UI_EVENT_HANDLED_NO_DEFAULT;
  return plainroot_ui_context_insert_text_v1(context_, insertion.data(), insertion_size);
}

void Workbench::scroll_to_line(std::size_t line) {
  size_t size = 0;
  auto* value = plainroot_editor_document_text_v1(document_.get(), &size);
  std::string_view text(value, size);
  std::size_t offset = 0;
  while (line > 1) {
    const auto next = text.find('\n', offset);
    if (next == text.npos) return;
    offset = next + 1;
    --line;
  }
  place_cursor(offset);
}

void Workbench::place_cursor(std::size_t offset) {
  plainroot_editor_document_selection_v1(document_.get(), offset, offset);
  (void)plainroot_ui_text_area_set_selection_v1(editor_, offset, offset);
}

void Workbench::save() {
  if (!document_ || saving_ || opening_ || review_.applying || !plainroot_editor_document_dirty_v1(document_.get())) return;
  plainroot_ui_accessibility_info_v1 info{};
  info.struct_size = sizeof(info);
  const bool restore_focus = plainroot_ui_widget_accessibility_v1(editor_, &info) == PLAINROOT_UI_RESULT_OK &&
                             (info.state & PLAINROOT_UI_WIDGET_STATE_FOCUSED);
  saving_ = true;
  update();
  if (!files_.submit([this, document = document_, restore_focus] {
        const auto result = plainroot_editor_document_save_v1(document.get());
        post([this, result, restore_focus] {
          saving_ = false;
          if (result == PLAINROOT_CORE_FS_BUSY)
            status(_("The file changed on disk. Your edits remain open."));
          else if (result == PLAINROOT_CORE_FS_COMMITTED_NOT_DURABLE)
            status(_("Saved, but disk durability could not be confirmed."));
          else if (result != PLAINROOT_CORE_FS_OK)
            status(_("Unable to save. Your edits remain open."));
          else status(_("File saved."));
          update();
          if (restore_focus && document_visible_ && document_tab_ == DocumentTab::editor)
            (void)plainroot_ui_widget_accessibility_perform_action_v1(
                editor_, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
        });
      })) {
    saving_ = false;
    status(_("The file queue is full. Try again."));
    update();
  }
}

void Workbench::history(bool redo) {
  if (!document_ || saving_ || opening_ || review_.applying) return;
  size_t anchor = 0, cursor = 0;
  if (plainroot_editor_document_history_v1(document_.get(), redo, &anchor, &cursor)) {
    sync_editor();
    (void)plainroot_ui_text_area_set_selection_v1(editor_, anchor, cursor);
    update();
  }
}

}  // namespace plainroot::ide
