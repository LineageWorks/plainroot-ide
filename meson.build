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
ui = dependency('plainroot-ui', version: '>= 0.34.14', method: 'pkg-config')
core = dependency('plainroot-core', method: 'pkg-config')
i18n = dependency('plainroot-i18n', method: 'pkg-config')
document = dependency('plainroot-editor-document', method: 'pkg-config')
threads = dependency('threads')
json = dependency('jansson')
glib = dependency('glib-2.0')
project_sources = files('src/project.cpp', 'src/process.cpp')
project_dependencies = [core, json, threads]

executable(
  'plainroot-ide',
  project_sources + files('src/main.cpp', 'src/workbench.cpp', 'src/workspace.cpp', 'src/actions.cpp'),
  dependencies: project_dependencies + [toolkit, ui, i18n, document, glib],
  install: true,
)

install_data('data/org.plainroot.ide.desktop', install_dir: get_option('datadir') / 'applications')
subdir('po')

workflow_test = executable(
  'plainroot-ide-workflow-test',
  project_sources + files('tests/workflow.cpp'),
  include_directories: include_directories('src'),
  dependencies: project_dependencies + [document],
)
test('local project workflow', workflow_test, timeout: 180)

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
