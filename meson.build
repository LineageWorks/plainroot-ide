project(
  'plainroot-ide',
  'cpp',
  version: '0.1.0',
  license: 'GPL-3.0-or-later',
  license_files: ['LICENSE'],
  meson_version: '>= 1.3.0',
  default_options: ['cpp_std=c++23', 'warning_level=3'],
)

toolkit = dependency('plainroot-toolkit', method: 'pkg-config')
ui = dependency('plainroot-ui', version: '>= 0.38.0', method: 'pkg-config')
markdown = dependency('plainroot-ui-mdviewer', version: '>= 0.1.1', method: 'pkg-config')
render = dependency('plainroot-render', version: '>= 0.16.4', method: 'pkg-config')
core = dependency('plainroot-core', method: 'pkg-config')
source = dependency('plainroot-source', version: '>= 0.1.2', method: 'pkg-config')
i18n = dependency('plainroot-i18n', method: 'pkg-config')
document = dependency('plainroot-editor-document', method: 'pkg-config')
threads = dependency('threads')
json = dependency('jansson')
glib = dependency('glib-2.0')
net = dependency('plainroot-net', version: '>= 0.1.0', method: 'pkg-config', required: get_option('connections'))
auth = dependency('plainroot-auth', version: '>= 0.6.0', method: 'pkg-config', required: get_option('connections'))
secret = dependency('libsecret-1', version: '>= 0.19.0', method: 'pkg-config', required: get_option('connections'))
connection_sources = []
github_sources = []
connection_deps = []
connection_args = []
if net.found() and secret.found() and auth.found()
  connection_sources = files('src/credentials.cpp', 'src/openai_responses.cpp')
  github_sources = files('src/git_review.cpp', 'src/github.cpp')
  connection_deps = [net, auth, secret]
  connection_args = ['-DPLAINROOT_IDE_CONNECTIONS']
endif
python = import('python').find_installation()
app_root = 'templates/plainroot-app'
widget_root = 'templates/plainroot-widget'
widget_package = widget_root / 'data/plainroot-plugins/packages/@PACKAGE_ID@'
project_templates = custom_target(
  'embed Plainroot project templates',
  input: [
    app_root / 'meson.build.in',
    app_root / 'README.md.in',
    app_root / 'src/main.cpp.in',
    app_root / 'data/@APP_ID@.desktop.in',
    app_root / 'po/meson.build.in',
    app_root / 'po/LINGUAS.in',
    app_root / 'po/POTFILES.in',
    app_root / 'po/@PROJECT_NAME@.pot.in',
    app_root / 'po/de.po.in',
    app_root / 'po/ru.po.in',
    app_root / 'po/ar.po.in',
    app_root / 'po/he.po.in',
    widget_root / 'meson.build.in',
    widget_root / 'README.md.in',
    widget_root / 'layout.json.in',
    widget_package / 'plugin.lua.in',
    widget_package / 'clock.service.lua.in',
    widget_package / 'clock.widget.lua.in',
  ],
  output: 'project_template_files.hpp',
  command: [python, files('tools/embed-project-templates.py'), '@OUTPUT@',
            meson.current_source_dir() / 'templates', '@INPUT@'],
)
project_sources = files('src/project.cpp', 'src/make_project.cpp', 'src/cmake_project.cpp', 'src/process.cpp',
                        'src/plainroot_templates.cpp', 'src/native_templates.cpp') + [project_templates]
project_dependencies = [core, json, glib, threads]
clangd_sources = files('src/clangd_client.cpp', 'src/lsp_positions.cpp', 'src/lsp_transport.cpp', 'src/interactive_process.cpp')

patch_sources = files('src/patch_proposal.cpp', 'src/patch_review.cpp', 'src/document_owner.cpp')

owner_protocol = files('src/owner_mcp.cpp')

debug_protocol = files('src/gdb_mi.cpp', 'src/debug_session.cpp')

codex_protocol = files('src/codex_session.cpp', 'src/codex_runtime.cpp')

executable(
  'plainroot-ide',
  project_sources + files('src/main.cpp', 'src/workbench.cpp', 'src/workspace.cpp', 'src/actions.cpp',
                         'src/project_wizard.cpp', 'src/build_setup.cpp', 'src/build_preferences.cpp',
                         'src/build_profile_exchange.cpp',
                         'src/source_analysis.cpp', 'src/markdown_preview.cpp',
                         'src/document_tabs.cpp', 'src/document_canvas.cpp',
                         'src/language_worker.cpp', 'src/language_tools.cpp',
                         'src/source_task.cpp', 'src/source_tool_actions.cpp', 'src/source_document.cpp',
                         'src/debug_tools.cpp', 'src/debug_worker.cpp', 'src/review_tools.cpp',
                         'src/owner_review.cpp', 'src/codex_view.cpp') +
                         clangd_sources + debug_protocol + patch_sources + owner_protocol + codex_protocol +
                         connection_sources + github_sources + files('src/connections.cpp', 'src/github_view.cpp'),
  dependencies: project_dependencies + [toolkit, ui, i18n, document, source, markdown, render] + connection_deps,
  cpp_args: connection_args,
  install: true,
)

install_data('data/org.plainroot.ide.desktop', install_dir: get_option('datadir') / 'applications')
subdir('po')

designer = find_program('plainroot-designer', required: get_option('designer_export_check'))
if designer.found()
  test('Designer workbench export freshness', python,
    args: [files('tests/designer_exports.py'), designer.full_path(), meson.current_source_dir() / 'design'])
endif

workflow_test = executable(
  'plainroot-ide-workflow-test',
  project_sources + files('tests/workflow.cpp'),
  include_directories: include_directories('src'),
  dependencies: project_dependencies + [document],
)
test('local project workflow', workflow_test, timeout: 180)

build_preferences_test = executable(
  'plainroot-ide-build-preferences-test',
  'src/build_preferences.cpp',
  'src/make_project.cpp',
  'tests/build_preferences.cpp',
  include_directories: include_directories('src'),
  dependencies: [core, glib],
)
test('Workspace build preferences', build_preferences_test)

if find_program('make', required: false).found()
  make_project_test = executable(
    'plainroot-ide-make-project-test',
    project_sources + files('tests/make_project.cpp'),
    include_directories: include_directories('src'),
    dependencies: project_dependencies,
  )
  test('Real Make project targets, diagnostics, and test cancellation', make_project_test,
    args: meson.current_source_dir() / 'tests/fixtures/make-project', timeout: 30)
  test('Generate and consume all GNU Make C and C++ variants', workflow_test,
    args: ['--native-make'], timeout: 90)
endif

if find_program('cmake', required: false).found() and find_program('ctest', required: false).found()
  cmake_project_test = executable(
    'plainroot-ide-cmake-project-test',
    project_sources + files('tests/cmake_project.cpp'),
    include_directories: include_directories('src'),
    dependencies: project_dependencies,
  )
  test('CMake File API and real Ninja and CTest workflow', cmake_project_test,
    args: [meson.current_source_dir() / 'tests/fixtures/cmake-project',
           meson.current_source_dir() / 'tests/fixtures/cmake-replies'], timeout: 60)
  test('Generate and consume all CMake C and C++ variants', workflow_test,
    args: ['--native-cmake'], timeout: 90)
endif

source_test = executable(
  'plainroot-ide-source-test',
  'src/source_analysis.cpp',
  'tests/source_analysis.cpp',
  include_directories: include_directories('src'),
  dependencies: [source, ui, threads],
)
test('Source analysis revision and typing burst', source_test)

clangd_test = executable(
  'plainroot-ide-clangd-test', clangd_sources + files('src/process.cpp', 'tests/clangd_client.cpp'),
  include_directories: include_directories('src'),
  dependencies: [source, glib, json, threads],
)
test('Local LSP framing, positions and interruption', clangd_test,
  args: ['fake', files('tests/lsp_fixture.py')])
clangd = find_program('clangd', required: false)
if clangd.found()
  test('Real clangd unsaved diagnostics, completion and definition', clangd_test,
    args: ['real', clangd.full_path()], timeout: 30)
endif

toolkit_lua = dependency('plainroot-toolkit-lua', required: false)
if toolkit_lua.found()
  shell_test = executable(
    'plainroot-ide-shell-test',
    'tests/shell.cpp',
    include_directories: include_directories('.', 'src'),
    dependencies: [toolkit, toolkit_lua, ui],
  )
  test('Designer shell focus and action parity', shell_test,
    args: files('design/generated/view_workspace.ui.lua'))
endif

sdk_test_env = environment()
sdk_pkg_config_paths = get_option('pkg_config_path')
if sdk_pkg_config_paths.length() > 0
  sdk_test_env.prepend('PKG_CONFIG_PATH', sdk_pkg_config_paths)
endif
foreach sdk_dep : [core, toolkit, ui, i18n]
  sdk_libdir = sdk_dep.get_variable(pkgconfig: 'libdir')
  if sdk_dep.get_variable(pkgconfig: 'srcdir', default_value: '') != ''
    sdk_libdir = sdk_dep.get_variable(pkgconfig: 'prefix')
  endif
  sdk_test_env.prepend('LD_LIBRARY_PATH', sdk_libdir)
endforeach
test('Plainroot application template', workflow_test,
  args: ['--sdk-app'],
  env: sdk_test_env,
  timeout: 120,
)

widget_host = find_program('plainroot-pluginsd', required: false)
if widget_host.found()
  test('Plainroot widget template', workflow_test,
    args: ['--sdk-widget', widget_host.full_path()],
    env: sdk_test_env,
    timeout: 120,
  )
endif

source_task_test = executable(
  'plainroot-ide-source-task-test', 'tests/source_tasks.cpp', 'src/source_task.cpp', 'src/process.cpp',
  include_directories: include_directories('src'),
  dependencies: [source, threads],
)
test('Python syntax with selected interpreter', source_task_test, args: ['python', python.full_path()])
foreach mode, command : {'bash': 'bash', 'lua': 'luac', 'just': 'just', 'glslc': 'glslc', 'msgfmt': 'msgfmt'}
  if find_program(command, required: false).found()
    test('Explicit source tool: ' + mode, source_task_test, args: [mode, python.full_path()])
  endif
endforeach

source_document_test = executable(
  'plainroot-ide-source-document-test', 'tests/source_documents.cpp', 'src/source_document.cpp',
  include_directories: include_directories('src'),
  dependencies: [source, toolkit, ui, json],
)
test('JSON format and Plainroot stylesheet validation', source_document_test)

debug_test = executable(
  'plainroot-ide-debug-test',
  debug_protocol + project_sources + files('src/interactive_process.cpp', 'tests/debug_session.cpp'),
  include_directories: include_directories('src'),
  dependencies: project_dependencies,
)
test('Local debugger protocol records', debug_test)
gdb = find_program('gdb', required: false)
strip_program = find_program('strip', required: false)
if gdb.found() and strip_program.found()
  test('Real GDB local breakpoint, step, locals and termination', debug_test,
    args: [gdb.full_path(), strip_program.full_path()], timeout: 60)
endif

patch_review_test = executable(
  'plainroot-ide-patch-review-test', patch_sources + files('tests/patch_review.cpp'),
  include_directories: include_directories('src'),
  dependencies: [json, glib],
)
test('Offline multi-file patch review and recovery', patch_review_test)

owner_test = executable(
  'plainroot-ide-owner-test',
  owner_protocol + files('tests/owner_mcp.cpp', 'src/document_owner.cpp', 'src/interactive_process.cpp'),
  include_directories: include_directories('src'),
  dependencies: [json, glib, threads],
)
test('Offline MCP owner lifecycle and proposal decisions', owner_test, args: files('tests/owner_mcp_fixture.py'))

codex_session_test = executable(
  'plainroot-ide-codex-session-test',
  codex_protocol + files('src/interactive_process.cpp', 'tests/codex_session.cpp'),
  include_directories: include_directories('src'),
  dependencies: [json, threads],
)
test('Offline Codex app-server session, login, streaming, and interruption', codex_session_test,
  args: [python.full_path(), files('tests/codex_fixture.py')], timeout: 30)

if connection_deps.length() > 0
  responses_test = executable(
    'plainroot-ide-openai-test',
    connection_sources + files('tests/openai_responses.cpp'),
    include_directories: include_directories('src'),
    dependencies: connection_deps + [json, threads],
    cpp_args: ['-DPLAINROOT_IDE_PROVIDER_FIXTURE'],
  )
  test('Isolated OpenAI streaming, cancellation and credential removal', python,
    args: [files('tests/openai_fixture.py'), responses_test], timeout: 20)
  if find_program('git', required: false).found()
    git_review_test = executable(
      'plainroot-ide-git-review-test',
      github_sources + files('src/process.cpp', 'src/credentials.cpp', 'tests/git_review.cpp'),
      include_directories: include_directories('src'),
      dependencies: connection_deps + [json, threads],
      cpp_args: ['-DPLAINROOT_IDE_PROVIDER_FIXTURE'],
    )
    test('Separate approvals for Git stage, commit and push', git_review_test)
    test('Isolated GitHub account lookup and revoked token', python,
      args: [files('tests/github_account_fixture.py'), git_review_test], timeout: 20)
  endif
  bus_session = find_program('dbus-run-session', required: false)
  if bus_session.found()
    empty_services = meson.current_build_dir() / 'empty-secret-services'
    private_secret_env = ['XDG_DATA_HOME=' + empty_services, 'XDG_DATA_DIRS=' + empty_services]
    test('Secret Service provider isolation and removal', bus_session,
      args: ['--', python.full_path(), files('tests/secret_service_fixture.py'), responses_test],
      env: private_secret_env, timeout: 15)
    test('Provider secret store unavailable', bus_session,
      args: ['--', responses_test, '--absent'], env: private_secret_env, timeout: 15)
    if find_program('git', required: false).found()
      test('GitHub push credential and reviewed destination isolation', bus_session,
        args: ['--', python.full_path(), files('tests/github_push_fixture.py', 'tests/secret_service_fixture.py'),
               git_review_test], env: private_secret_env, timeout: 20)
    endif
  endif
endif
