# Plainroot IDE

Plainroot IDE is a native Plainroot Toolkit application for local software
projects in the optional [Plainroot Dev Tools workspace](https://github.com/LineageWorks/plainroot-devtools).
The local workbench requires a compiler and build tools for generated projects
and works without an account.

## Build and run

Install the companion desktop SDK, including Plainroot UI 0.38.0 or later,
`plainroot-render` 0.16.4, `plainroot-source` 0.1.2, and
`plainroot-ui-mdviewer` 0.3.1, along with the editor’s
`plainroot-editor-document` library.
Make the SDK available through pkg-config alongside Jansson and GLib. Meson, Ninja, Git,
and a C and C++ compiler are used by the project workflow test. The shell
parity test also uses `plainroot-toolkit-lua`.

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
./build/plainroot-ide /path/to/project
```

The install target supplies the executable, desktop entry, and German, Russian,
Arabic, and Hebrew catalogs. For a build-tree launch, set
`PLAINROOT_I18N_LOCALE_DIR` to the absolute path of `build/po`.

## Local workflow

- **Open Folder** or Ctrl+O selects a workspace through the Toolkit FileChooser.
  Navigate the tree with the arrow keys and press Enter to open a file. On
  compact windows, use **Files**, **Editor**, and **Output** to switch panes.
- **Save** or Ctrl+S writes the current UTF-8 document. Ctrl+Z undoes an edit and
  Ctrl+Shift+Z redoes it. A competing change on disk keeps your draft open.
  **Revert Edits** reloads the disk version. **Git Diff** shows the selected
  document's status and its staged and unstaged changes.
- The IDE sends files from 8 MiB to the installed standalone Plainroot Editor.
  Editor reports whether it can open the file and has a default file-backed
  limit of 256 MiB. The project tree and build controls remain available.
- The editor highlights the [supported language modes](source-language-matrix.md)
  with the shared analyzer used by Plainroot's Markdown viewer. The worker
  analyzes the latest edit after a 40 ms pause. Sources larger than 1 MiB,
  unknown modes, and results beyond 65,536 color ranges use the default text
  color. Theme changes repaint the current ranges.
- Enter preserves the current line's leading whitespace in modes with
  indentation support. It can add a level after a block opener or delimiter.
  An extra level uses a tab when the current line uses tabs, two spaces for
  Meson, or four spaces otherwise. Shift+Enter inserts a plain newline. Undo
  reverses the newline and its indentation together.
- **Wrap column** sets a persistent visual margin for the source editor.
  Choose `0` to use the available width or `1`–`1000` to cap it at a column.
  Resizing or changing the margin leaves document bytes and undo history intact.
- For Markdown files up to 64 KiB, the **Markdown** tab renders the current
  buffer, including unsaved edits. **Editor** returns to the source and its
  selection. Preview uses the shared viewer for headings, tables, lists,
  and highlighted code fences. Links and embedded HTML remain inert.
- The **Canvas** tab shows the current document's line lengths for up to
  80 lines and 64 KiB. Tab into the overview, select a line with Up or Down,
  and press Enter to return to that line in the editor. When the tab strip has
  focus, Left and Right switch document views.
- **Language Tools → Document Language** shows the effective source mode and
  lets you select a mode for the file. The selection lasts through the open
  workspace. **Automatic** uses the filename, an eligible sibling translation
  unit for ambiguous headers, or the shebang for otherwise unrecognized files.
- **Language Tools** provides opt-in Bash, Python, Lua, shader, and gettext
  checks for saved files. Python takes a command name or absolute interpreter
  path. On a saved Justfile, enter one recipe name and choose **Run Just Recipe**
  to execute it. **Cancel Task** stops a running tool. JSON check and format
  and the Plainroot CSS check use the current buffer and accept up to 1 MiB.
  JSON formatting is one undoable edit.
- For C and C++ files up to 1 MiB, configure the selected build profile, open
  a source file, and choose **Language Tools → Enable clangd**. Diagnostics
  follow unsaved edits. **Go to Diagnostic** jumps to the first reported range.
  **Complete** reads the current caret position. Select a suggestion if needed
  and choose **Apply Completion** to apply its plain-text replacement as one
  undoable edit. **Go to Definition** opens a matching source location in the
  workspace. **Disable clangd** ends the session.
- **New Project** or Ctrl+N creates a C or C++ executable, shared library, or
  static library using Meson and Ninja, GNU Make, or CMake and Ninja. It also
  creates a **Plainroot application (C++)** or a **Plainroot clock widget
  (Lua)** using Meson and Ninja. Enter the absolute path to an existing
  parent folder, then choose **Create Project**. Leave **Parent folder**
  blank to use the folder picker. **Preview Files** shows the file list.
  The generator creates a subfolder and opens it with the selected build system.
- Choose **Debug** or **Release** and run **Configure** to set up Meson with
  Ninja. The profiles use `build/` and `build-release/`. Selecting GCC or
  Clang adds a compiler-specific suffix and configures a separate build. Use **Build**,
  **Test**, **Run**, and **Stage Install** to work with that profile. The
  output pane supplies **Open Diagnostic** after a recognized compiler error.
  Staging uses the profile's `stage/` subdirectory.
- The active build system, its settings, the compiler, and Debug or Release
  selection are restored when you reopen the same workspace. The IDE stores
  them in its per-user configuration directory. Opening a workspace creates
  no project files and starts no build or test.
- **Run** opens the single installed executable or, when there are no installed
  executables, the single built executable. **Test** runs the Meson test suite.
  **Cancel Task** stops the current process group.

## Move or share a build profile

Open **Build Setup** and choose **Export Build Profile…** to save the active
settings to a new `.plainroot-build.ini` file. Choose where to save it. Paths
such as a CMake source directory or a Makefile are stored relative to the
workspace. A Make test executable can be on `PATH` or inside the project.
The exported file includes the configured Make test arguments.

Open the target workspace and choose **Import Build Profile…**. Review the
settings in the dialog and choose **Apply Profile** to save them for that
workspace. The selected source and working directories must exist in the
target project. Use the usual **Configure**, **Build**, or **Test** actions
when you are ready to run them.

## Open an existing Make project

Open the project folder and choose **Build Setup**, then **Make**. Enter the
Makefile path, working directory, and one or more targets. Relative paths
start at the workspace root. The IDE reads no Make recipes while setting up
the profile. **Use Build System** applies and saves the selection.

**Build** runs GNU Make with the selected file and targets. For **Test**, enter
the command declared by the project, such as `make check` or
`./check 'one argument'`. Quotes keep an argument together and the IDE launches
the executable directly. **Output** records the working directory and command.
Both tasks support **Cancel Task**.

For C and C++ assistance, select the workspace directory containing the
project's `compile_commands.json` in **Build Setup** and enable clangd in
**Language Tools**. The setup view shows whether the selected database is
available.

To reproduce the adapter check against the installed SDK, build the IDE with
GNU Make and a C compiler on `PATH`, then run:

```sh
meson test -C build --print-errorlogs 'Real Make project targets, diagnostics, and test cancellation'
```

The test copies `tests/fixtures/make-project` to a temporary workspace,
checks profile selection without recipe execution, builds two explicit goals
from a directory with spaces, verifies compiler diagnostic navigation data and
literal test arguments, then cancels a live recipe and rebuilds. It also checks
database availability and rejects Makefiles and databases linked outside the
workspace.

Installed acceptance used GNU Make 4.4.1, GCC 16.1.0, Toolkit 0.22.15 and
UI 0.34.15. In isolated Wayland sessions the staged IDE selected Make by
keyboard, applied the profile, built both fixture targets, canceled the
running test and rebuilt. The runs used English at 390×844, German and
Russian at 768×1024, and Arabic and Hebrew at 1366×768.

## Open an existing CMake project

In **Build Setup**, choose **CMake and Ninja**. Use `.` for a workspace with
`CMakeLists.txt` at its root, or enter the directory containing the
`CMakeLists.txt` you want to configure. **Use Build System** applies and
saves the selection.

Use **Configure** to create the selected build. Debug and Release default to
`build-cmake/` and `build-cmake-release/`. Explicit GCC and Clang profiles
have their own directories. **Build** compiles the project, **Test** runs the
CTest suite and **Stage Install** stages the project's install rules under
the build directory's `stage/` folder.

**Discover CTest Tests** lists the configured Ninja build's targets and
tests in **Output**. It reads the CMake File API codemodel and CTest's JSON
test list. It also reports whether a compilation database is available.
Select **Export compilation database** in **Build Setup** and reconfigure
to use the selected profile in **Language Tools**.

```sh
meson test -C build --print-errorlogs 'CMake File API and real Ninja and CTest workflow'
```

The test exercises the checked-in File API replies, rejects a newer failed
configuration and a reply pointing outside the reply directory, and configures
and builds the native fixture from a source directory with spaces. It discovers
two tests, runs CTest, stages the executable and runs it independently. It also
verifies that a separate Release build with database export disabled leaves the
Debug database usable.

Installed acceptance used CMake and CTest 4.3.4, Ninja 1.13.2 and GCC 16.1.0
with Toolkit 0.22.15 and UI 0.34.15. The staged IDE selected a nested source
directory by keyboard, reported the unconfigured build, then configured,
built, discovered both tests, ran CTest and staged the executable. The runs
used English at 390×844, German and Russian at 768×1024, and Arabic and Hebrew
at 1366×768. The Hebrew run turned off database export and verified its absence.

## Generate C and C++ projects with Make or CMake

In **New Project**, choose a language, target type and build system, then
use **Create Project**. The generated Make workspace
opens with the `all` build target and `make check` test command. To stage
its installation, run `make DESTDIR="$PWD/build/stage" install` from the
project root. In a generated CMake workspace, use **Configure**, **Build**,
**Test** and **Stage Install**.

Executables install into the selected prefix's binary directory. Libraries
install their headers, library file, and pkg-config metadata. A staged prefix
can be tested using its pkg-config directory and its root as the pkg-config
sysroot.

```sh
meson test -C build --print-errorlogs \
  'Generate and consume all GNU Make C and C++ variants' \
  'Generate and consume all CMake C and C++ variants'
```

Each backend's test builds and tests a generated executable, static library,
and shared library in both C and C++. It checks the exact staged file
manifest, launches each installed executable from a separate directory and
uses the staged pkg-config data to compile, link, and run an independent
consumer of each library.

The installed wizard also previewed, created, built, tested, and staged
representative Make and CMake targets in English at 390×844, German and
Russian at 768×1024, and Arabic and Hebrew at 1366×768. The right-to-left
flows checked the C++ language label and preview paths in reading order.

## Send a direct OpenAI request

Build with `-Dconnections=enabled`, the installed `plainroot-net` and
`plainroot-auth` SDKs, and `libsecret-1`. In **OpenAI**, choose a profile name and save its API key in
the desktop's default Secret Service collection. Use **Remove API Key** to
delete the local key for the selected profile. Replacing a key uses the same
profile name. Use `-Dconnections=disabled` for a local-only build.

Enter an OpenAI model ID and a prompt. **Review Request** displays the
destination, profile, model and prompt. **Send to OpenAI** authorizes that
request and streams the reply into the pane. **Cancel Request** discards the
review or stops the local stream. The request uses the entered prompt and model,
sets `store: false`, and requests up to 2,048 output tokens. The IDE keeps the
displayed reply in the current session.
[OpenAI Responses API](https://developers.openai.com/api/docs/guides/streaming-responses)

```sh
meson test -C build --print-errorlogs \
  'Isolated OpenAI streaming, cancellation and credential removal' \
  'Secret Service provider isolation and removal' \
  'Provider secret store unavailable'
```

The loopback test checks streaming over the installed network library,
cancellation, rejected credentials, redirect handling, and absent credentials.
The private D-Bus fixtures exercise provider-scoped saving, replacement,
lookup and removal, plus a session without Secret Service. They use synthetic
keys and prompts. Live provider verification is a separate opt-in run.

The installed SDK check used `plainroot-net` 0.1.0 and libsecret 0.21.7.
Keyboard review, cancellation, and the unavailable-store state passed in
English at 390×844, German and Russian at 768×1024, and Arabic and Hebrew at
1366×768. The laptop run with a disposable Secret Service also saved and
removed a synthetic key, then verified the next send stopped at the missing
key. The local-only configuration built without linking either library.

## Review Git operations and connect a GitHub profile

Open a Git worktree at its root and select **GitHub**. **Review File for
Staging** displays the selected saved UTF-8 file up to 128 KiB. **Stage Reviewed File**
stages the displayed bytes and leaves the other staged paths in place.
**Review Commit** shows the staged changes and commit message.
**Create Reviewed Commit** uses that snapshot and the configured Git author.
The adapter disables repository hooks for these operations.

To connect an account, save a GitHub personal access token under a profile
name. **Check GitHub Account** reads the identity for that profile. **Remove
GitHub Token** deletes its local credential.
[GitHub personal access token documentation](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/managing-your-personal-access-tokens)

Enter `owner/repository` and choose **Review Push**. The preview shows the
destination, profile, branch, and exact commit. **Push Reviewed Commit**
pushes that commit and its reachable history to the named GitHub repository
using HTTPS. Git enforces its normal fast-forward rules. Use **Cancel Request**
to discard a review. Changing the selected file, index, or branch invalidates
the corresponding review.

```sh
meson test -C build --print-errorlogs \
  'Separate approvals for Git stage, commit and push' \
  'Isolated GitHub account lookup and revoked token' \
  'GitHub push credential and reviewed destination isolation'
```

The Git fixture preserves unrelated index entries, verifies the commit author
and message, rejects the wrong approval and stale review, then pushes to a
disposable bare repository. The loopback and private D-Bus fixtures verify
the authenticated account, a rejected token, removal, and the destination
and commit passed to the push transport. The push fixture verifies Git reads
the token exclusively from the ephemeral authorization configuration. These
tests use Git 2.54.0 and synthetic credentials.

Installed keyboard checks passed in English at 390×844, German and Russian
at 768×1024, and Arabic and Hebrew at 1366×768. Each used an independent worktree
to decline staging, stage and commit with separate approvals, cancel a push
review, and verify that a confirmed push stopped when its secret store was
unavailable. Live GitHub acceptance is a separate opt-in run.

## Review a Codex request

Set `PLAINROOT_IDE_CODEX_BIN` to the absolute path of a trusted native,
statically linked Codex executable before launching the IDE. The native
executable inside the official package is required because the sandbox has
no host shell or Node runtime. The launcher uses `/usr/bin/bwrap` and
requires user namespaces. The **Codex** pane appears when the variable is
set. This integration works independently of `-Dconnections`.

Use **Sign In with ChatGPT** to start device sign-in. Complete it at the
displayed address in your browser. **Check Codex Sign-in** and **Sign Out of
Codex** use a network-disabled namespace. App-server manages its credentials
in the private per-user `plainroot/ide/codex` state directory under
`XDG_STATE_HOME`. Closing the IDE retains sign-in until you sign out.

Type a prompt or explicitly use **Insert Editor Selection** to add the
selected text. **Review Request** shows the proposed text. **Send to Codex**
approves transmission through the signed-in ChatGPT account for one temporary
thread. **Cancel Request** discards a review or interrupts a running turn.
The app-server has an empty working directory and inherits neither the
workspace filesystem nor the desktop session environment. Shell, hooks, web
search, and app connectors are disabled. Sign-in and approved requests
allow the sandbox to use the host network.

~~~sh
meson test -C build --print-errorlogs 'Offline Codex app-server session, login, streaming, and interruption'
build/plainroot-ide-codex-session-test --local /absolute/path/to/native-static-codex
~~~

The protocol fixture covers device login and cancellation, logout, exact
text submission, streaming, interruption, and tool and approval refusal.
The second command exercises the same launcher as the IDE with Codex CLI
0.171.0 in a fresh network-disabled profile. It verifies the handshake,
effective tool restrictions, exclusive profile access, and the signed-out
refusal to submit a prompt.
[Codex app-server protocol](https://developers.openai.com/codex/app-server)

To exercise the pane with synthetic data, use the staged IDE and catalogs
from the SDK build. Start it with the static fixture as its Codex executable.

~~~sh
umask 077
fixture_dir=$(mktemp -d)
cc -static -o "$fixture_dir/codex" tests/codex_namespace_fixture.c
mkdir -p "$fixture_dir/project" "$fixture_dir/state/plainroot/ide/codex"
printf 'review me' > "$fixture_dir/project/note.txt"
printf '%s\n' "$fixture_dir/project/note.txt" > "$fixture_dir/state/plainroot/ide/codex/fixture-host-path"
PLAINROOT_IDE_CODEX_BIN="$fixture_dir/codex" XDG_STATE_HOME="$fixture_dir/state" \
  build/plainroot-ide "$fixture_dir/project"
~~~

Check the signed-out state, select the contents of `note.txt`, insert the
selection, and decline the first review. Sign in using the fixture, then
review and approve `review me`. Confirm that the response is `Fixture reply`.
Send `hold`, cancel its turn, and sign out. The fixture records operation
names in `fixture-operations` and checks that the workspace file, shell, Git,
and desktop environment are hidden inside the runtime. The installed keyboard
workflow passed in English at 390×844, German and Russian at 768×1024, and
Arabic and Hebrew at 1366×768. Live ChatGPT sign-in and response verification
are a separate opt-in run.

## Debug a local program

Select the **Debug** build profile, configure it, and build the project.
Open a saved C or C++ file and put the caret on an executable line.
In **Debugger**, choose **Set Breakpoint at Cursor** and **Start Debugging**.
The IDE uses GDB and the runnable executable from the selected Meson build.
A single installed executable takes priority when the build also produces tests.

When the program pauses, the debugger shows the source location and local
variables. Use **Open Debug Location** to move the editor to that source,
**Step Over** or **Step Into** to step, **Continue** to resume, and
**Terminate Debugging** to end the session. Opening another workspace ends the
current session. The debugger pane uses the full work area.

Debug sessions run a local noninteractive program. GDB starts with startup
scripts, project auto-loading, and debuginfod disabled. The program's standard
input and output go to the null device so its output stays outside the GDB/MI
connection. Builds and external source tasks are disabled during a session.

Run the debugger tests with the installed staged SDK and GDB on PATH.

```sh
meson test -C build --print-errorlogs 'Local debugger protocol records'
meson test -C build --print-errorlogs 'Real GDB local breakpoint, step, locals and termination'
```

The native test builds a disposable Meson C project, hits its breakpoint,
inspects the local variable before and after a single step, continues to
normal exit, and terminates a second session. It also checks a missing GDB
and a binary stripped of debug symbols. Running the launch portion requires
a host that permits debugger ptrace.


Gate F passed with GDB 16.3 and the installed Plainroot SDK. The native test
observed the local integer change from 41 to 42 and verified that the second
inferior was gone after termination while running. The staged workbench
exercised the breakpoint, step, locals, continue, and termination controls
at 390×844 in English, 768×1024 in German and Russian, and 1366×768 in Arabic
and Hebrew.


## Review local edit proposals

Open **Review Edits** in a workspace and choose **Import Proposal**. Review
each hunk's before and after bytes, then accept or reject it. **Apply Approved
Edits** is available after every hunk has a decision. **Cancel Proposal**
discards the draft or requests cancellation of the active operation.

A proposal is a versioned JSON file. Paths are relative to the selected
workspace. Each file carries a SHA-256 of its complete saved bytes. Hunk
offsets count UTF-8 bytes from the start of that base, and hunks are sorted
by offset. For a saved `one.txt` containing `old` and a line feed, this
replaces the first three bytes.

```json
{
  "version": 1,
  "files": [{
    "path": "one.txt",
    "sha256": "01d09d19c2139a46aebfb577780d123d7396e97201bc7ead210a2ebff8239dee",
    "hunks": [{"offset": 0, "before": "old", "after": "new"}]
  }]
}
```

The reviewer accepts existing, regular UTF-8 text files under the workspace.
It checks each selected base again, prepares all replacements first, then
exchanges each destination with its replacement. If a later exchange fails,
the IDE restores earlier files where their replacements are still current.
When a concurrent edit prevents restoration, the review shows paths to retained
backups. Ordinary Git staging is a separate operation.

Open a saved Designer form or Modeler diagram in the IDE and use
**Review Edits → Open in Designer** or **Open in Modeler**. The owning
application opens the selected file through its normal startup interface.

The `Offline multi-file patch review and recovery` test covers two source
files, mixed decisions, total rejection, stale bases, cancellation during
installation, write failure, and a rollback that retains a recovery file.
The staged workbench imported and applied the same type of proposal in all
five locales at phone, tablet, and laptop sizes. The English run also
exercised rejection, cancellation, and stale detection. Installed Designer
and Modeler windows opened the selected Settings form and Notes diagram.


### Live document review

With Designer or Modeler installed on PATH, open a saved form or diagram in
the IDE. Choose **Review Edits → Document Review** to start a private owner
window for the selected file. **Read Owner Selection** discovers the owner's
document tools and reads up to eight items from the open document. Use
**Next Page** to read further items and **Previous Item** or **Next Item** to
choose a target.

Enter a name and choose **Prepare Rename**. The draft retains the document
ID and revision from the read. **Cancel Draft** discards it before it is sent.
**Send to Owner** queues the rename in the owner window. Review it there, then
use **Check Owner Decision** in the IDE. After an older revision is rejected as
stale, read the selection again to draft a change against the current document.
The owner application handles approval, rejection, save, and undo. **Disconnect**
closes the IDE session and leaves the owner window available for regular editing.

The IDE connects to the selected session using the application's local
MCP stdio adapter. Requests have a bounded page size, response size, and
timeout. The request ID stays the same for a retried submission, so the owner
can return its recorded decision.

Run the deterministic, account-free contract test with local Unix sockets
available.

```sh
meson test -C build --print-errorlogs 'Offline MCP owner lifecycle and proposal decisions'
```

Gate G passed with the installed SDK and local owner tools. The Settings
form opened via Designer's normal window entry point, accepted a rename
through its proposal dialog, saved the result, and made the next draft stale
through Undo. The Notes diagram opened in Modeler, rejected a pending rename
in its proposal dialog, preserved the saved file, and reported a closed owner
session after the window closed. The IDE discarded unsent drafts in both
sessions. The installed review controls were exercised in English at
390×844, German and Russian at 768×1024, and Arabic and Hebrew at 1366×768.
All 18 staged IDE tests passed on the host.

## Plainroot application projects

Select **Plainroot application (C++)** and enter a project name, a display
name, and an application ID such as `com.example.notes` for a namespace you own.
The preview lists the required Toolkit, UI, i18n, and gettext packages. Expose
the SDK through pkg-config before configuring. If Meson reports a missing SDK
dependency, fix package discovery and retry **Configure** in the same workspace.

The template installs a native executable, a desktop entry using the application
ID, and app-owned German, Russian, Arabic, and Hebrew catalogs. Use **Run** to
try the built application, or **Stage Install** to produce its install tree.
Press Tab to focus **Show Greeting**, then Enter to activate it.

## Plainroot clock widget packages

Select **Plainroot clock widget (Lua)** and enter a project name and a package
ID in a namespace you own. The template creates a Lua service, a Toolkit Lua
view, and an example desktop layout. **Configure** finds a
`plainroot-pluginsd` with external clock package support. **Test** checks
the generated package, and **Stage Install** writes the package and layout
under the selected build profile's stage. The generated README shows how to
start the host with that installed layout in a private Wayland session.

When `plainroot-pluginsd` is on the path at IDE configure time, the
`Plainroot widget template` test exercises the generated install tree
and the host's malformed manifest and unresolved service checks. The
`tests/staged_widget_live.py` probe takes the host executable, staged data
directory, package ID, and output directory inside a Plainroot debug session.
It captures the widget before and after a minute boundary.

## Designer workbench

The installed app mounts native workbench controls in the slots defined by
[the Designer application project](design/workbench.json). The application
project also provides the window shortcuts. Regenerate after editing it with
Plainroot Designer's application exporter.

```sh
plainroot-designer --export-application design/workbench.json /tmp/ide-export
```

Compare the C++ header and Lua files with [the checked-in exports](design/generated).
The shell parity test loads both exports, mounts native controls, and checks
keyboard focus and action dispatch.
With Plainroot Designer on `PATH`, Meson tests also compare the checked-in
exports with a fresh export. Configure CI with `-Ddesigner_export_check=enabled`
to require Designer and enforce this check.

See the [implementation study](https://github.com/LineageWorks/plainroot-docs/blob/main/plainroot-ide-implementation-study.md)
for the full release gates and the [acceptance record](acceptance-evidence.md)
for the verified stage and remaining live checks.

## Acceptance checks

- The shell test compares the generated C++ and Lua views at phone, tablet,
  and laptop sizes in English, Arabic, and Hebrew. Both views mount native
  controls and dispatch the same keyboard actions.
- The project workflow test exercises bounded opens, UTF-8 with BOM and CRLF,
  undo and redo, save conflicts, separate Git diffs, all six project variants,
  two build profiles, compiler diagnostics, staged consumers, and cancellation
  followed by another build.
- The application template test checks configure failure without the SDK and
  retry with it, generated desktop identity, installed catalogs, and keyboard
  activation from a separate working directory. The installed IDE was also
  used to generate and stage the app with Toolkit 0.22.15 and UI 0.34.14.
  The staged app responded to Tab and Enter in Arabic at phone size, Hebrew
  at tablet size, and English at laptop size in nested Wayland sessions.
- The installed IDE generated and staged a Lua clock through a private
  FileChooser portal fixture. With the desktop host at `f7d1c8f`, the
  independently installed package rendered and advanced from 21:52 to
  21:53 UTC in nested Wayland. The staged template test also rejected the
  malformed manifest and unresolved service fixtures.
- The staged application was exercised in nested Wayland with a private
  FileChooser portal fixture. The check opened a nested file by keyboard,
  switched workspaces during a pending listing, preserved an external write,
  and opened a large source in Plainroot Editor. It also created a project in
  a path with spaces, fixed a compiler error from its source jump, then rebuilt,
  tested, ran, and staged the project.
- `Source analysis revision and typing burst` submits 256 edits to a 250 KiB
  C++ fixture, checks the final UTF-8 ranges against the Markdown test's
  shared snippet, and checks revision invalidation, oversized input, and
  unknown modes. The SDK widget check verifies color-only paint, selection,
  tab expansion, and light/dark theme updates.
- The staged IDE opened that C++ fixture in nested Wayland at 390×844,
  768×1024, and 1366×768. Typing before the multibyte identifier shifted all
  four ranges by one byte. Undo restored the original positions and colors.
  Opening an 8 MiB C++ fixture launched standalone Plainroot Editor with
  the selected path and recorded zero IDE syntax-analysis calls.
- In the installed IDE, Enter after `int main() {` inserted a newline and
  four spaces. One Undo restored the original file. At the three reference
  window sizes, keyboard activation rendered an unsaved Markdown heading
  and Undo refreshed the preview in English, German, Russian, Arabic, and
  Hebrew. The shared viewer test verifies the positions of a C++ keyword,
  literal, and semicolon in an Arabic context.

### Local language server fixtures

Clangd starts only after a workspace opt-in. The client uses the selected build
profile's compilation database, synchronizes one C or C++ document at a time,
and negotiates UTF-8 or UTF-16 positions. It caps protocol frames at 2 MiB,
permits one request at a time, and allows two server starts per client instance.
The workbench discards responses from obsolete edits, file switches, and
profile changes. Opening another workspace clears the opt-in.

```sh
meson test -C build --print-errorlogs 'Local LSP framing, positions and interruption'
meson test -C build --print-errorlogs 'Real clangd unsaved diagnostics, completion and definition'
```

The real test is registered when Meson finds `clangd`. It configures two-file
C and C++ fixtures and verifies a diagnostic after non-ASCII text, its removal
after an unsaved fix, completion, and a definition in the header. The synthetic
peer tests UTF-16, stale diagnostic versions, oversized frames, invalid JSON,
server exit, and request cancellation.

The installed workbench check uses a source file with a multibyte comment
before a function reference and a definition in a separate header. Delete
one byte from the symbol, jump to its diagnostic, and apply the completion
after the remaining prefix. The restored bytes match the original file and
clangd clears the diagnostic. After saving, the definition action selects
the exact identifier in the header. The opt-in and opt-out checks inspect the
IDE's child processes. The controls were also exercised in all five supported
locales at the three reference sizes.

## License

GNU General Public License version 3 or later. See [LICENSE](LICENSE).
