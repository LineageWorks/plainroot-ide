#pragma once

#include "build_preferences.hpp"
#include "patch_review.hpp"
#include "document_owner.hpp"
#include "owner_mcp.hpp"
#include "debug_worker.hpp"
#include "language_worker.hpp"
#include "source_analysis.hpp"
#ifdef PLAINROOT_IDE_CONNECTIONS
#include "openai_responses.hpp"
#include "github.hpp"
#endif

#include "design/generated/application.hpp"

#include <plainroot/editor/document.h>
#include <plainroot/toolkit/toolkit.h>
#include <plainroot/ui/tree.h>

#include <condition_variable>
#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace plainroot::ide {

#define _(message) plainroot_i18n_gettext_v1("plainroot-ide", message)

class FileWorker {
 public:
  FileWorker();
  ~FileWorker();
  bool submit(std::function<void()> task);
  void stop();

 private:
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::deque<std::function<void()>> tasks_;
  std::jthread thread_;
};

class Workbench {
 public:
  explicit Workbench(plainroot_toolkit_application* application);
  ~Workbench();
  bool initialize(const char* language);
  void attach(plainroot_toolkit_window* window);
  void open_workspace(std::filesystem::path path, std::optional<BuildSystem> generated = {});
  plainroot_ui_context* context() const { return context_; }
  static int close_requested(void*, plainroot_toolkit_window*);

 private:
  enum class Page { files, editor, output, language, debugger, review, owner, build_setup,
                    connections, github, codex };
  enum class DocumentTab : uint32_t { editor, markdown, canvas };
  static constexpr uint32_t editor_byte_limit = 8 * 1024 * 1024;
  using Path = std::filesystem::path;
  using Document = std::shared_ptr<plainroot_editor_document>;
  struct Node { Path path; bool directory; };
  struct Button { std::function<void()> action; plainroot_ui_widget* widget = nullptr; };

  plainroot_ui_widget* box(uint32_t axis, float weight = 0);
  plainroot_ui_widget* button(plainroot_ui_widget* parent, const char* label,
                              std::function<void()> action);
  void append(plainroot_ui_widget* parent, plainroot_ui_widget* child);
  void post(std::function<void()> task);
  void status(std::string_view message);
  void update();
  void show(Page page);
  void show_editor_tab();
  void show_wrap_column();
  void apply_wrap_column();
  void set_wrap_column_error(std::string_view message);
  bool can_leave();
  void focus_tree();
  plainroot_ui_widget* make_tree();
  void choose_folder(bool create);
  void set_workspace(Path path, int lease, std::optional<BuildSystem> generated);
  void list_children(uint64_t node, uint64_t token);
  void open_file(Path path, std::size_t line = 0, std::optional<ClangdDefinition> target = {},
                 bool verify_local = false);
  void scroll_to_line(std::size_t line);
  void place_cursor(std::size_t offset);
  void sync_editor();
  void refresh_source_analysis(std::string_view text);
  void make_document_tabs();
  void refresh_document_view();
  plainroot_ui_widget* document_view_message(const char* message);
  plainroot_ui_widget* build_markdown_preview();
  plainroot_ui_widget* build_document_canvas();
  plainroot_ui_result_v1 insert_indented_newline(uint8_t* handled);
  void save();
  void history(bool redo);
  void git_diff();
  void new_project();
  void show_project_wizard(std::string_view message = {});
  void set_project_message(std::string_view message);
  void update_project_form();
  bool preview_project();
  void create_project();
  void create_project_at(Path parent);
#ifdef PLAINROOT_IDE_CONNECTIONS
  void make_connections(plainroot_ui_widget* navigation);
  void update_connections();
  void reset_connections();
  void review_openai_request();
  void send_openai_request();
  void change_openai_key(bool remove);
  void show_connection_text(std::string_view message);
  OpenAIRequest current_openai_request() const;
  void make_github(plainroot_ui_widget* navigation);
  void update_github();
  void reset_github();
  void review_git_operation(GitOperation action);
  void confirm_git_operation();
  enum class GitHubAccountAction { save, remove, check };
  void github_account_action(GitHubAccountAction action);
  void show_github_evidence(std::string_view text);
#endif
  enum class CodexAction { check, sign_in, sign_out, send };
  void make_codex(plainroot_ui_widget* navigation);
  void update_codex();
  void reset_codex();
  void insert_codex_selection();
  void review_codex_request();
  void codex_action(CodexAction action);
  void show_codex_text(std::string_view text);
  void make_build_setup(plainroot_ui_widget* tasks);
  void reset_build_setup(std::optional<BuildSystem> generated = {});
  void set_build_preferences(BuildPreferences preferences);
  bool valid_build_setup(const BuildPreferences& preferences) const;
  bool persist_build_setup();
  void change_build_variant();
  void update_build_setup();
  void apply_build_setup();
  void inspect_make_profile();
  void choose_build_profile(bool exporting);
  void transfer_build_profile(Path path, bool exporting);
  void show_build_profile_import(BuildPreferences preferences);
  void apply_build_profile_import();
  const char* active_build_message() const;
  void build(BuildAction action);
  BuildProfile active_profile() const;
  void finish_process(ProcessResult result, BuildAction action, const BuildProfile& profile);
  void set_output(std::string_view output);
  void make_review_panel(plainroot_ui_widget* navigation);
  void choose_patch_proposal();
  void open_in_document_owner();
  void make_owner_panel();
  void open_document_review();
  void clear_owner_review();
  void prepare_owner_rename();
  enum class OwnerAction { read, submit, status };
  void request_owner(OwnerAction action, size_t offset = 0);
  void update_owner_controls();
  void refresh_owner_review();
  void load_patch_proposal(Path path);
  void decide_patch_hunk(int decision);
  void apply_review();
  void update_review_controls();
  void refresh_review();
  void make_debug_panel(plainroot_ui_widget* navigation);
  void set_debug_breakpoint();
  void start_debugging();
  void advance_debugger(DebugAction action);
  void show_debug_result(uint64_t generation, DebugSnapshot snapshot);
  void clear_debug_workspace();
  void update_debug_controls();
  void refresh_debug_panel();
  void make_language_panel(plainroot_ui_widget* navigation);
  void choose_source_mode();
  void change_source_mode(int32_t mode);
  void run_source_task();
  void check_source_document(bool format);
  bool language_document() const;
  void update_language_controls();
  void change_language_profile();
  void toggle_language_service();
  void request_language(LanguageAction action);
  void show_language_result(LanguageResult result);
  void clear_language_result();
  void apply_completion();
  void jump_to_diagnostic();
  void set_language_message(std::string_view message);

  plainroot_toolkit_application* application_;
  plainroot_toolkit_window* window_ = nullptr;
  plainroot_ui_context* context_ = nullptr;
  plainroot_ui_widget* wrap_dialog_ = nullptr;
  plainroot_ui_widget* wrap_group_ = nullptr;
  plainroot_ui_widget* wrap_field_ = nullptr;
  plainroot_generated_view::Host shell_host_;
  plainroot_ui_widget *tree_panel_ = nullptr, *tree_content_ = nullptr, *tree_ = nullptr,
      *editor_ = nullptr, *message_ = nullptr,
      *filename_ = nullptr, *workspace_title_ = nullptr, *work_area_ = nullptr,
      *document_panel_ = nullptr, *output_panel_ = nullptr, *output_scroll_ = nullptr,
      *output_text_ = nullptr, *wizard_ = nullptr, *project_name_ = nullptr,
      *project_language_ = nullptr, *project_kind_ = nullptr, *wizard_preview_ = nullptr,
      *project_language_group_ = nullptr, *project_app_fields_ = nullptr,
      *project_build_system_ = nullptr, *sdk_build_label_ = nullptr,
      *project_display_name_ = nullptr, *project_app_id_ = nullptr,
      *project_widget_fields_ = nullptr, *project_package_id_ = nullptr,
      *project_parent_ = nullptr, *wizard_message_ = nullptr, *save_button_ = nullptr,
      *undo_button_ = nullptr, *redo_button_ = nullptr, *discard_button_ = nullptr,
      *diff_button_ = nullptr, *cancel_button_ = nullptr, *diagnostic_button_ = nullptr,
      *profile_menu_ = nullptr, *compiler_menu_ = nullptr, *project_tasks_ = nullptr;
  std::vector<std::pair<BuildAction, plainroot_ui_widget*>> build_buttons_;
  struct {
    plainroot_ui_widget *panel = nullptr, *open = nullptr, *backend = nullptr, *make_form = nullptr,
        *message = nullptr, *apply = nullptr, *database = nullptr, *cmake_form = nullptr,
        *cmake_source_group = nullptr, *cmake_source = nullptr, *cmake_database = nullptr,
        *import_profile = nullptr, *export_profile = nullptr, *import_dialog = nullptr,
        *import_summary = nullptr, *cancel_import = nullptr;
    std::array<plainroot_ui_widget*, make_field_count> fields{}, groups{};
    BuildBackend active;
    BuildPreferences preferences;
    std::optional<BuildPreferences> incoming;
    uint64_t chooser_workspace = 0;
    uint64_t transfer_request = 0;
    bool exporting = false;
    bool restoring = false;
  } build_setup_;
#ifdef PLAINROOT_IDE_CONNECTIONS
  struct {
    plainroot_ui_widget *panel = nullptr, *form = nullptr, *profile = nullptr, *key = nullptr, *model = nullptr,
        *prompt = nullptr, *save = nullptr, *forget = nullptr, *review = nullptr, *send = nullptr,
        *cancel = nullptr, *edit = nullptr, *message = nullptr, *output = nullptr, *text = nullptr;
    std::optional<OpenAIRequest> draft;
    std::string response;
    bool busy = false, showing_response = false;
  } connections_;
  struct {
    plainroot_ui_widget *panel = nullptr, *form = nullptr, *profile = nullptr, *key = nullptr,
        *repository = nullptr, *commit_message = nullptr, *save = nullptr, *remove = nullptr,
        *check = nullptr, *stage = nullptr, *commit = nullptr, *push = nullptr, *confirm = nullptr,
        *cancel = nullptr, *message = nullptr, *output = nullptr, *text = nullptr;
    std::optional<GitReview> review;
    bool busy = false;
  } github_;
#endif
  struct {
    Path executable;
    plainroot_ui_widget *panel = nullptr, *form = nullptr, *prompt = nullptr, *selection = nullptr,
        *check = nullptr, *sign_in = nullptr, *sign_out = nullptr, *review = nullptr, *send = nullptr,
        *cancel = nullptr, *edit = nullptr, *message = nullptr, *output = nullptr, *text = nullptr;
    std::optional<std::string> draft;
    std::string response;
    bool busy = false, showing_response = false, signed_in = false;
  } codex_;
  plainroot_ui_widget* document_tabs_ = nullptr;
  plainroot_ui_widget* markdown_tab_ = nullptr;
  plainroot_ui_widget* canvas_tab_ = nullptr;
  plainroot_ui_widget* document_view_parent_ = nullptr;
  plainroot_ui_widget* document_view_ = nullptr;
  DocumentTab document_tab_ = DocumentTab::editor;
  bool document_visible_ = false;
  struct CanvasLine { std::size_t offset; std::size_t width; };
  std::vector<CanvasLine> canvas_lines_;
  std::size_t canvas_line_ = 0;
  uint64_t document_view_generation_ = 0;
  plainroot_source_language_v1 source_mode_ = PLAINROOT_SOURCE_TEXT;
  std::optional<plainroot_source_language_v1> project_source_hint_;
  std::unordered_map<Path, plainroot_source_language_v1> source_modes_;
  struct {
    plainroot_ui_widget *panel = nullptr, *open = nullptr, *toggle = nullptr, *message = nullptr,
        *diagnostics = nullptr, *completion = nullptr, *definition = nullptr, *jump = nullptr,
        *choices = nullptr, *apply = nullptr, *details = nullptr, *details_viewport = nullptr,
        *server_actions = nullptr, *mode = nullptr, *mode_status = nullptr, *source_task = nullptr,
        *interpreter = nullptr, *recipe = nullptr, *mode_menu = nullptr,
        *interpreter_label = nullptr, *source_task_note = nullptr, *format_json = nullptr;
    std::vector<plainroot_ui_widget*> rows, mode_items;
    std::optional<LanguageResult> result;
    bool enabled = false;
  } language_;
  struct {
    plainroot_ui_widget *panel = nullptr, *open = nullptr, *set_breakpoint = nullptr,
        *launch = nullptr, *next = nullptr, *step = nullptr, *resume = nullptr, *terminate = nullptr,
        *location = nullptr, *point = nullptr, *status = nullptr, *output = nullptr, *text = nullptr;
    DebugLocation breakpoint;
    DebugSnapshot snapshot;
    bool active = false, waiting = false;
  } debug_;
  struct {
    plainroot_ui_widget *panel = nullptr, *open = nullptr, *import = nullptr, *previous = nullptr,
        *next = nullptr, *accept = nullptr, *reject = nullptr, *apply = nullptr, *cancel = nullptr,
        *message = nullptr, *path = nullptr, *decision = nullptr, *content = nullptr, *text = nullptr, *owner = nullptr, *live = nullptr;
    std::optional<PatchProposal> proposal;
    std::optional<PatchResult> result;
    std::vector<int> decisions;
    size_t current = 0;
    uint64_t chooser_workspace = 0;
    bool busy = false, applying = false;
  } review_;
  struct OwnerEndpoint {
    ~OwnerEndpoint();
    DocumentOwner kind = DocumentOwner::none;
    Path file, socket;
  };
  struct {
    plainroot_ui_widget *panel = nullptr, *source = nullptr, *status = nullptr, *content = nullptr,
        *read = nullptr, *next_page = nullptr, *previous = nullptr, *next = nullptr, *name = nullptr,
        *prepare = nullptr, *submit = nullptr, *cancel = nullptr, *check = nullptr, *disconnect = nullptr,
        *text = nullptr;
    std::shared_ptr<OwnerEndpoint> endpoint;
    std::optional<OwnerSelection> selection;
    std::optional<OwnerRename> draft;
    std::optional<OwnerDecision> decision;
    std::string message;
    size_t index = 0;
    bool busy = false, attempted = false;
  } owner_review_;
  std::deque<Button> buttons_;
  std::unordered_map<uint64_t, Node> nodes_;
  uint64_t next_node_ = 1, root_node_ = 0, generation_ = 0, open_generation_ = 0;
  uint64_t chooser_generation_ = 0;
  int root_lease_ = -1;
  Path root_;
  Document document_;
  DocumentOwner document_owner_ = DocumentOwner::none;
  ProjectSpec reviewed_{};
  ProjectFiles reviewed_files_;
  std::optional<Diagnostic> diagnostic_;
  Page page_ = Page::files;
  bool compact_ = false, opening_ = false, saving_ = false, process_active_ = false,
       choosing_ = false, creating_ = false, chooser_creates_ = false, syncing_ = false;
  FileWorker files_;
  FileWorker folders_;
  std::jthread process_;
  SourceAnalysis source_analysis_;
  LanguageWorker language_worker_;
  DebugWorker debug_worker_;
};

std::string display_text(std::string_view bytes);
std::string visible_review_bytes(std::string_view text);

}  // namespace plainroot::ide
