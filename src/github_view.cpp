#include "workbench.hpp"

#ifdef PLAINROOT_IDE_CONNECTIONS
#include <plainroot/i18n/i18n.h>
#include <plainroot/ui/content.h>
#include <plainroot/ui/style.h>

namespace plainroot::ide {
namespace {

void text(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_widget_set_text_v1(widget, value.data(), value.size());
}

void message_text(plainroot_ui_widget* widget, std::string_view value) {
  (void)plainroot_ui_rich_text_clear_v1(widget);
  if (!value.empty())
    (void)plainroot_ui_rich_text_append_v1(widget, value.data(), value.size(),
        PLAINROOT_UI_COLOR_ON_SURFACE_VARIANT_V3, 0, nullptr, 0, nullptr, nullptr);
}

std::string field(plainroot_ui_widget* widget) {
  const char* value = nullptr;
  uint32_t size = 0;
  (void)plainroot_ui_text_field_get_text_v1(widget, &value, &size);
  return value ? std::string(value, size) : std::string{};
}

const char* git_message(GitResult result) {
  switch (result) {
    case GitResult::ok: return _("Git operation completed.");
    case GitResult::invalid: return _("Check the Git request and its inputs.");
    case GitResult::refused: return _("Git operation declined.");
    case GitResult::stale: return _("The repository or selected file changed. Review it again.");
    case GitResult::no_changes: return _("There are no staged changes to commit.");
    case GitResult::unavailable: return _("Open a Git worktree at its root on a branch.");
    case GitResult::in_progress: return _("Finish the Git operation already in progress.");
    case GitResult::canceled: return _("Request canceled.");
    case GitResult::failed: return _("The Git operation failed.");
    case GitResult::no_key: return _("This profile has no GitHub token.");
    case GitResult::store_unavailable: return _("The desktop secret store is unavailable or locked.");
    case GitResult::remote_rejected: return _("GitHub did not accept the request.");
  }
  return "";
}

const char* approval_label(GitOperation action) {
  switch (action) {
    case GitOperation::stage: return _("Stage Reviewed File");
    case GitOperation::commit: return _("Create Reviewed Commit");
    case GitOperation::push: return _("Push Reviewed Commit");
  }
  return "";
}

}  // namespace

void Workbench::make_github(plainroot_ui_widget* navigation) {
  auto& view = github_;
  const std::string_view name = _("GitHub");
  button(navigation, name.data(), [this] {
    show(Page::github);
    (void)plainroot_ui_widget_accessibility_perform_action_v1(
        github_.review ? github_.cancel : github_.profile, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
  });
  view.panel = box(PLAINROOT_UI_AXIS_VERTICAL, 1);
  append(work_area_, view.panel);
  auto* scroll = plainroot_ui_vertical_scroll_area_create_v1(context_, 0, 1, 1);
  append(view.panel, scroll);
  auto* body = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(scroll, body);
  view.form = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.form);
  const auto group = [&](std::string_view title, std::string_view hint = "") {
    auto* parent = plainroot_ui_form_field_create_v1(context_, title.data(), title.size(), hint.data(),
        hint.size(), 4, 0);
    append(view.form, parent);
    return parent;
  };
  const auto input = [&](std::string_view title, std::string_view initial,
                         std::string_view hint, uint32_t limit) {
    auto* control = plainroot_ui_text_field_create_v1(
        context_, initial.data(), initial.size(), "", 0, limit, 0, nullptr, nullptr);
    (void)plainroot_ui_widget_set_text_direction_v1(control, PLAINROOT_UI_TEXT_LTR);
    append(group(title, hint), control);
    return control;
  };
  view.profile = input(_("Profile name"), "default", "", 64);
  view.key = plainroot_ui_password_field_create_v1(context_, "", 0, "", 0, 1024, 0, nullptr, nullptr);
  (void)plainroot_ui_widget_set_text_direction_v1(view.key, PLAINROOT_UI_TEXT_LTR);
  append(group(_("GitHub personal access token")), view.key);
  auto* account = plainroot_ui_toolbar_create_v1(context_, name.data(), name.size(), 0);
  append(view.form, account);
  view.save = button(account, _("Save GitHub Token"), [this] { github_account_action(GitHubAccountAction::save); });
  view.remove = button(account, _("Remove GitHub Token"), [this] { github_account_action(GitHubAccountAction::remove); });
  view.check = button(account, _("Check GitHub Account"), [this] { github_account_action(GitHubAccountAction::check); });
  view.repository = input(_("GitHub repository"), "", _("Enter the owner and repository name, separated by a slash."), 150);
  const std::string_view message = _("Commit message");
  view.commit_message = plainroot_ui_text_area_create_v1(context_, "", 0, "", 0, 4096, 3, 0, nullptr, nullptr);
  (void)plainroot_ui_widget_set_accessible_name_v1(view.commit_message, message.data(), message.size());
  append(group(message), view.commit_message);
  view.output = box(PLAINROOT_UI_AXIS_VERTICAL);
  append(body, view.output);
  view.message = plainroot_ui_rich_text_create_v1(context_, 0, 0);
  append(view.panel, view.message);
  auto* actions = plainroot_ui_toolbar_create_v1(context_, name.data(), name.size(), 0);
  append(view.panel, actions);
  view.stage = button(actions, _("Review File for Staging"), [this] { review_git_operation(GitOperation::stage); });
  view.commit = button(actions, _("Review Commit"), [this] { review_git_operation(GitOperation::commit); });
  view.push = button(actions, _("Review Push"), [this] { review_git_operation(GitOperation::push); });
  view.confirm = button(actions, _("Create Reviewed Commit"), [this] { confirm_git_operation(); });
  (void)plainroot_ui_button_set_style_v1(view.confirm, PLAINROOT_UI_BUTTON_STYLE_FILLED);
  view.cancel = button(actions, _("Cancel Request"), [this] {
    if (github_.busy) process_.request_stop();
    else {
      github_.review.reset();
      show_github_evidence("");
      message_text(github_.message, git_message(GitResult::refused));
      update();
    }
  });
  update_github();
}

void Workbench::update_github() {
  auto& view = github_;
  if (!view.cancel) return;
  const bool ready = !process_active_ && !view.review && !debug_.active;
  for (auto* widget : {view.profile, view.key, view.repository, view.commit_message, view.save, view.remove, view.check})
    (void)plainroot_ui_widget_set_enabled_v1(widget, ready);
  (void)plainroot_ui_widget_set_visible_v1(view.form, !view.review);
  for (auto* widget : {view.stage, view.commit, view.push}) {
    (void)plainroot_ui_widget_set_visible_v1(widget, !view.review);
    (void)plainroot_ui_widget_set_enabled_v1(widget, ready && !root_.empty());
  }
  (void)plainroot_ui_widget_set_enabled_v1(view.stage,
      ready && document_ && !opening_ && !saving_ && !plainroot_editor_document_dirty_v1(document_.get()));
  (void)plainroot_ui_widget_set_visible_v1(view.confirm, view.review.has_value());
  (void)plainroot_ui_widget_set_enabled_v1(view.confirm, view.review && !process_active_ && !debug_.active);
  (void)plainroot_ui_widget_set_enabled_v1(view.cancel, view.review || view.busy);
}

void Workbench::show_github_evidence(std::string_view value) {
  if (github_.text) (void)plainroot_ui_widget_destroy_subtree_v1(github_.text);
  github_.text = nullptr;
  if (value.empty()) return;
  const std::unique_ptr<char, decltype(&g_free)> utf8(g_utf8_make_valid(value.data(), value.size()), g_free);
  const auto visible = visible_review_bytes(utf8.get());
  github_.text = plainroot_ui_code_block_create_v1(context_, visible.data(), visible.size(), 0, 12, 0);
  (void)plainroot_ui_widget_set_text_direction_v1(github_.text, PLAINROOT_UI_TEXT_LTR);
  append(github_.output, github_.text);
}

void Workbench::reset_github() {
  auto& view = github_;
  view.review.reset();
  text(view.key, "");
  text(view.repository, "");
  text(view.commit_message, "");
  message_text(view.message, "");
  show_github_evidence("");
}

void Workbench::review_git_operation(GitOperation action) {
  if (root_.empty() || process_active_ || debug_.active || github_.review || review_.applying) return;
  GitRequest request{action, root_, {}, {}, {}, {}};
  if (action == GitOperation::stage) {
    if (!document_ || opening_ || saving_ || plainroot_editor_document_dirty_v1(document_.get())) return;
    request.file = plainroot_editor_document_path_v1(document_.get());
  } else if (action == GitOperation::commit) {
    request.message = field(github_.commit_message);
  } else {
    request.profile = field(github_.profile);
    request.repository = field(github_.repository);
    if (!valid_credential_profile(request.profile)) {
      message_text(github_.message, git_message(GitResult::invalid));
      return;
    }
  }
  message_text(github_.message, _("Preparing Git review…"));
  show_github_evidence("");
  process_active_ = github_.busy = true;
  update();
  process_ = std::jthread([this, request = std::move(request), generation = generation_](std::stop_token stop) {
    auto result = review_git(request, stop);
    if (stop.stop_requested()) result = {GitResult::canceled, {}};
    post([this, generation, result = std::move(result)]() mutable {
      process_active_ = github_.busy = false;
      if (generation == generation_) {
        github_.review = std::move(result.review);
        if (github_.review) {
          const auto& review = *github_.review;
          const auto& pending = review.request;
          std::string details = pending.workspace.string() + "\n" + review.branch + "\n\n";
          const char* message = _("Review the selected file before staging it.");
          if (pending.operation == GitOperation::stage)
            details += pending.file.string() + "\n\n" + review.snapshot;
          else if (pending.operation == GitOperation::commit) {
            details += pending.message + "\n\n" + review.evidence;
            message = _("Review the exact staged changes and commit message.");
          } else {
            details += "https://github.com/" + pending.repository + ".git\n" + pending.profile +
                "\n\n" + review.head + "\n" + review.evidence;
            message = _("Pushing sends this commit and its reachable history to GitHub.");
          }
          text(github_.confirm, approval_label(pending.operation));
          message_text(github_.message, message);
          show_github_evidence(details);
        } else message_text(github_.message, git_message(result.result));
      }
      update();
      if (generation == generation_ && github_.review)
        (void)plainroot_ui_widget_accessibility_perform_action_v1(
            github_.cancel, PLAINROOT_UI_ACCESSIBILITY_ACTION_FOCUS);
    });
  });
}

void Workbench::confirm_git_operation() {
  if (process_active_ || debug_.active || !github_.review || review_.applying) return;
  const auto action = github_.review->request.operation;
  if (action == GitOperation::stage &&
      (!document_ || saving_ || opening_ || plainroot_editor_document_dirty_v1(document_.get()) ||
       root_ / github_.review->request.file != Path(plainroot_editor_document_path_v1(document_.get())))) {
    github_.review.reset();
    show_github_evidence("");
    message_text(github_.message, git_message(GitResult::stale));
    update();
    return;
  }
  auto selected = std::move(*github_.review);
  github_.review.reset();
  show_github_evidence("");
  message_text(github_.message, _("Git operation running…"));
  process_active_ = github_.busy = true;
  update();
  process_ = std::jthread([this, selected = std::move(selected), action, generation = generation_](std::stop_token stop) {
    const auto result = apply_git(selected, action, publish_github, stop);
    post([this, generation, result] {
      process_active_ = github_.busy = false;
      if (generation == generation_) message_text(github_.message, git_message(result));
      update();
    });
  });
}

void Workbench::github_account_action(GitHubAccountAction action) {
  if (process_active_ || github_.review) return;
  auto profile = field(github_.profile);
  const char* value = nullptr;
  uint32_t size = 0;
  (void)plainroot_ui_text_field_get_text_v1(github_.key, &value, &size);
  Secret key;
  if (action == GitHubAccountAction::save && value && valid_api_key(std::string_view(value, size)))
    key.reset(secret_value_new(value, size, "text/plain"));
  text(github_.key, "");
  if (!valid_credential_profile(profile) || (action == GitHubAccountAction::save && !key)) {
    message_text(github_.message, _("Enter a valid profile name and GitHub token."));
    return;
  }
  show_github_evidence("");
  message_text(github_.message, action == GitHubAccountAction::check ? _("Checking GitHub account…")
                                                           : _("Contacting the desktop secret store…"));
  process_active_ = github_.busy = true;
  update();
  process_ = std::jthread([this, profile = std::move(profile), key = std::move(key), action,
                          generation = generation_](std::stop_token stop) {
    const char* message = "";
    std::string login;
    if (action == GitHubAccountAction::check) {
      auto result = inspect_github_account(profile, stop, [](std::string_view identity, std::stop_token read_stop) {
        return read_credential(CredentialProvider::github, identity, read_stop);
      });
      message = result.status == GitResult::ok ? _("GitHub account verified.") : git_message(result.status);
      login = std::move(result.login);
    } else {
      const auto result = action == GitHubAccountAction::save
          ? save_credential(CredentialProvider::github, profile, key, stop)
          : remove_credential(CredentialProvider::github, profile, stop);
      switch (result) {
        case CredentialStatus::ok: message = action == GitHubAccountAction::save
            ? _("GitHub token saved.") : _("GitHub token removed."); break;
        case CredentialStatus::missing: message = git_message(GitResult::no_key); break;
        case CredentialStatus::unavailable: message = git_message(GitResult::store_unavailable); break;
        case CredentialStatus::canceled: message = git_message(GitResult::canceled); break;
        default: message = git_message(GitResult::invalid); break;
      }
    }
    post([this, generation, message, login = std::move(login)] {
      process_active_ = github_.busy = false;
      if (generation == generation_) {
        message_text(github_.message, message);
        show_github_evidence(login);
      }
      update();
    });
  });
}

}  // namespace plainroot::ide
#endif
