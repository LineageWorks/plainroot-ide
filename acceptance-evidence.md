# Plainroot IDE acceptance evidence

Read this record with the [implementation study](https://github.com/LineageWorks/plainroot-docs/blob/main/plainroot-ide-implementation-study.md)
and the reproduction steps in the [IDE README](README.md). The IDE is an
independent consumer of the installed SDK. The Dev Tools workspace pins it
independently of the desktop.

The connected regression suite at IDE `f87d4ea` passed 29 tests on the staged
SDK with Core 0.11.0, Toolkit 0.22.15, UI 0.34.15, Toolkit Lua 0.9.0,
I18n 0.1.0, Editor Document 0.1.0, Source 0.1.2, Markdown Viewer 0.1.1,
and Net 0.1.0. The Gate B reopen and failed-save assertions passed on
the same SDK in a later focused rerun.
The fixture tools included Meson 1.9.1, Ninja 1.13.2, Git 2.54.0,
clangd 22.1.3, GDB 16.3, GNU Make 4.4.1, and CMake 4.3.4.
Some first-pass GUI checks used the SDK revisions recorded with their
individual acceptance notes.

The folder-path creation regression at `4f077b3` passed all 29 tests and
the installed keyboard workflow in five locales. A C project saved under
a parent path containing spaces configured, built, and passed its test.
IDE `8a422fd` then passed all 30 installed-SDK tests with connections and
the Designer export freshness check enabled. That run used UI 0.34.31,
Toolkit 0.22.21, Toolkit Lua 0.9.28, Render 0.16.4, and Source 0.1.2.

| Gate | Evidence and reproduction |
| --- | --- |
| A | The staged Designer exported the committed project twice. All four tracked C++ and Lua files matched both exports. `Designer shell focus and action parity` mounts the six native regions and checks keyboard behavior in both hosts. The installed workflow with the private FileChooser portal opened a nested file by keyboard and switched roots during a pending listing. [Shell and workflow](README.md#designer-workbench) |
| B | `local project workflow` checks exact saved and reopened content, conflicting and failed saves, and separate staged and unstaged diffs. The installed IDE opened an oversized source through standalone Editor while keeping the workspace available. [Local workflow](README.md#local-workflow) |
| C | `local project workflow` configures, builds, tests, and installs all six C and C++ Meson variants. It links staged-library consumers, checks distinct profiles and diagnostics, and rebuilds immediately after canceling a job with a child process. [Fixture](tests/workflow.cpp) |
| D1 | `Plainroot application template` validates the staged executable, package identity, and catalogs. The installed IDE generated the application, and the staged application responded to Tab and Enter at all three reference sizes, including both RTL languages. [App workflow and stage check](README.md#plainroot-application-projects) |
| D2 | `Plainroot widget template` rejects malformed manifest and unresolved service fixtures. The installed IDE staged a distinct clock package. The installed host at `f7d1c8f` loaded it and advanced it across a minute boundary. [Widget workflow and live probe](README.md#plainroot-clock-widget-packages) |
| E | The [operation matrix](source-language-matrix.md) records each language. The shared snippet matches C++ source and Markdown fence ranges, real clangd tests unsaved diagnostics, completion, and definition, and the installed 8 MiB fixture records zero IDE analysis calls. [Source checks](README.md#acceptance-checks) |
| F | `Real GDB local breakpoint, step, locals and termination` checks the native target and stripped and missing-tool cases. The installed debugger repeats the interactive breakpoint, step, local-value, and cancellation workflow. [Debugger checks](README.md#debug-a-local-program) |
| G | The patch fixture checks local approval, rejection, staleness, cancellation, and recovery. The MCP fixture verifies scoped owner decisions. Installed Designer and Modeler sessions exercised reviewed and canceled drafts, owner acceptance and rejection, staleness, and session close without provider accounts. [Patch and live owner checks](README.md#review-local-edit-proposals) |
| H | The [isolated provider checks](#gate-h-provider-evidence) and [optional Memory checks](#gate-h-agent-memory-evidence) passed. Live account and connectivity checks remain open pending opt-in. |
| I | The real GNU Make and CMake fixtures passed. All twelve generated C and C++ executable and library variants passed their advertised test, install, run, and consumer checks. [Generation and installs](README.md#generate-c-and-c-projects-with-make-or-cmake) |

## Gate H provider evidence

| Provider | Verified in isolation | Required live check |
| --- | --- | --- |
| GitHub | The fixtures read a scoped account identity, reject a revoked token, and verify provider-scoped storage and removal. A disposable bare repository and the synthetic authorization fixture cover exact destination, commit, and separate stage, commit, and push approval. | Use a test account profile and a specifically authorized disposable repository and branch. Check the account, cancel a review, then separately approve staging and committing a synthetic file and pushing its exact commit. Check the remote ref and remove the local token. |
| Codex | The installed native Codex 0.171.0 starts in a network-disabled namespace, validates its effective tool policy, and reports signed out. The stdio fixture covers device sign-in, ephemeral turns, approved text, denied tools, streaming, interruption, and sign-out. | Complete device sign-in in the IDE-managed profile. Review and send a short synthetic prompt, check the streamed reply, and sign out. Check signed-out state from a fresh IDE session. |
| Direct OpenAI | The installed Net library streams through a loopback Responses fixture. Private Secret Service tests cover credential isolation, removal, rejection, cancellation, and an unavailable store. | Save a test API key in the IDE, review and send a short synthetic prompt, check the streamed reply, and remove the key. Verify the IDE declines a later request when the profile has no credential. |

For a live run, use a disposable workspace containing only synthetic text.
Record the IDE and adapter version, profile alias, exact approved scope, result,
and revocation or sign-out outcome. A GitHub push receipt also records the
authorized destination and observed commit. Keep credentials, device codes, and
private content out of the receipt. Each provider run requires explicit opt-in.
The live GitHub push is deferred by the user and remains separate from
the account check.

## Gate H Agent Memory evidence

The installed IDE at `f87d4ea` ran in a private 1366×768 Wayland session with
no socket at `$XDG_RUNTIME_DIR/plainroot/agent-memory.sock` and no provider
account. It opened a synthetic text file by keyboard, edited it, saved it,
and preserved the exact edit on disk. Repeat the open, edit, and save check
in the private desktop debug session with an empty Memory runtime directory.

The separate Agent Memory pilot at `fbd73a4` verified bounded recall against
a disposable store and repository fallback with its socket absent. Memory found
all nine notes and matched the checked-in handoff's 6/9 score and median
314 input tokens. The median paired elapsed-time reduction was 4.74 percent.
The pilot missed the accuracy and efficiency thresholds for an IDE adapter.
Agent Memory remains an optional standalone handoff workflow. See
`docs/ide-recall-pilot.md` in the Agent Memory repository for the protocol,
results, and per-trial evidence.
