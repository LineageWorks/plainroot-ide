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
python = import('python').find_installation()
template_root = 'templates/plainroot-app'
app_template = custom_target(
  'embed Plainroot application template',
  input: [
    template_root / 'meson.build.in',
    template_root / 'README.md.in',
    template_root / 'src/main.cpp.in',
    template_root / 'data/@APP_ID@.desktop.in',
    template_root / 'po/meson.build.in',
    template_root / 'po/LINGUAS.in',
    template_root / 'po/POTFILES.in',
    template_root / 'po/@PROJECT_NAME@.pot.in',
    template_root / 'po/de.po.in',
    template_root / 'po/ru.po.in',
    template_root / 'po/ar.po.in',
    template_root / 'po/he.po.in',
  ],
  output: 'app_template_files.hpp',
  command: [python, files('tools/embed-app-template.py'), '@OUTPUT@',
            meson.current_source_dir() / template_root, '@INPUT@'],
)
project_sources = files('src/project.cpp', 'src/process.cpp', 'src/plainroot_app.cpp') + [app_template]
project_dependencies = [core, json, glib, threads]

executable(
  'plainroot-ide',
  project_sources + files('src/main.cpp', 'src/workbench.cpp', 'src/workspace.cpp', 'src/actions.cpp',
                         'src/project_wizard.cpp'),
  dependencies: project_dependencies + [toolkit, ui, i18n, document],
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
