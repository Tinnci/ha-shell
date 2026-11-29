project(
  'ha-shell',
  'c',
  version: '0.4.0',
  default_options: ['c_std=gnu11', 'warning_level=2'],
)

cc = meson.get_compiler('c')
math_dep = cc.find_library('m', required: false)
glib_dep = dependency('glib-2.0')
gio_dep = dependency('gio-2.0')
gio_unix_dep = dependency('gio-unix-2.0')
json_glib_dep = dependency('json-glib-1.0')
cairo_dep = dependency('cairo')
layer_shell_dep = dependency('gtk4-layer-shell-0')
gtk4_dep = dependency('gtk4', version: '>=4.12')
adw_dep = dependency('libadwaita-1', version: '>=1.4')
wayland_client_dep = dependency('wayland-client')
epoxy_dep = dependency('epoxy')
wayland_scanner = find_program('wayland-scanner')

toplevel_xml = files('protocols/wlr-foreign-toplevel-management-unstable-v1.xml')
toplevel_client_h = custom_target(
  'wlr-foreign-toplevel-management-unstable-v1-client-protocol.h',
  input: toplevel_xml,
  output: 'wlr-foreign-toplevel-management-unstable-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
toplevel_protocol_c = custom_target(
  'wlr-foreign-toplevel-management-unstable-v1-protocol.c',
  input: toplevel_xml,
  output: 'wlr-foreign-toplevel-management-unstable-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

datadir = get_option('prefix') / get_option('datadir') / 'ha-shell'

core_sources = [
  'core/ha-agent-client.c',
  'core/ha-dashboard-model.c',
  'core/ha-glass-optics.c',
  'core/ha-i18n.c',
  'core/ha-lockscreen-clock.c',
  'core/ha-log.c',
  'core/ha-presence-motion.c',
  'core/ha-spring.c',
  'core/ha-status-model.c',
  'core/ha-status-source.c',
  'core/ha-ticker-model.c',
  'core/ha-type-scale.c',
  'core/ha-voice-activity.c',
  'core/ha-voice-motion.c',
]

ha_core_lib = static_library(
  'ha-core',
  core_sources,
  include_directories: include_directories('core'),
  dependencies: [glib_dep, gio_dep, gio_unix_dep, json_glib_dep, cairo_dep, math_dep],
)

ha_core_dep = declare_dependency(
  link_with: ha_core_lib,
  include_directories: include_directories('core'),
  dependencies: [glib_dep, gio_dep, gio_unix_dep, json_glib_dep, cairo_dep, math_dep],
)

shell_sources = [
  'src/main.c',
  'src/shell-app.c',
  'src/layer-topbar.c',
  'src/layer-dashboard.c',
  'src/layer-overlay.c',
  'src/motion-stage.c',
  'src/perf-monitor.c',
  'src/dbus-compat.c',
  'src/wallpaper.c',
  'src/analog-clock.c',
  'src/calendar-view.c',
  'src/glass-card.c',
  'src/glass-gl.c',
  'src/glass-icon.c',
  'src/settings-view.c',
  'src/sys-status.c',
  'src/power-key.c',
  'src/toplevel-manager.c',
  toplevel_client_h,
  toplevel_protocol_c,
]

ha_shell_exe = executable(
  'ha-shell',
  shell_sources,
  include_directories: include_directories('src', 'core'),
  dependencies: [
    layer_shell_dep,
    gtk4_dep,
    adw_dep,
    wayland_client_dep,
    epoxy_dep,
    ha_core_dep,
  ],
  c_args: [
    '-DHA_SHELL_VERSION="' + meson.project_version() + '"',
    '-DHA_SHELL_DATADIR="' + datadir + '"',
  ],
  install: true,
)

install_data('data/ha-shell.css', install_dir: datadir)
install_subdir('data/icons/hicolor', install_dir: datadir / 'icons')
install_subdir('data/icons/hicolor/scalable/actions', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable')
install_data('session/ha-shell-session', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
install_data('session/ha-shell.desktop', install_dir: get_option('datadir') / 'wayland-sessions')
install_data('session/phoc.ini', install_dir: datadir)

test_ha_core = executable(
  'test-ha-core',
  'tests/test_ha_core.c',
  dependencies: [ha_core_dep],
)
test('ha-core', test_ha_core)

test_ha_log = executable(
  'test-ha-log',
  'tests/test_ha_log.c',
  dependencies: [ha_core_dep],
)
test('ha-log', test_ha_log)

test_spring = executable(
  'test-spring',
  'tests/test_spring.c',
  dependencies: [ha_core_dep],
)
test('spring', test_spring)

test_presence_motion = executable(
  'test-presence-motion',
  'tests/test_presence_motion.c',
  dependencies: [ha_core_dep],
)
test('presence-motion', test_presence_motion)

test_type_scale = executable(
  'test-type-scale',
  'tests/test_type_scale.c',
  dependencies: [ha_core_dep],
)
test('type-scale', test_type_scale)

test_glass_optics = executable(
  'test-glass-optics',
  'tests/test_glass_optics.c',
  dependencies: [ha_core_dep],
)
test('glass-optics', test_glass_optics)

test_dbus_compat = executable(
  'test-dbus-compat',
  ['tests/test_dbus_compat.c', 'src/dbus-compat.c'],
  include_directories: include_directories('src'),
  dependencies: [glib_dep, gio_dep, math_dep],
)
test('dbus-compat', test_dbus_compat)

test_wallpaper = executable(
  'test-wallpaper',
  ['tests/test_wallpaper.c', 'src/wallpaper.c'],
  include_directories: include_directories('src'),
  dependencies: [gtk4_dep, json_glib_dep, cairo_dep, math_dep],
)
test('wallpaper', test_wallpaper)

test_sys_status = executable(
  'test-sys-status',
  ['tests/test_sys_status.c', 'src/sys-status.c'],
  include_directories: include_directories('src'),
  dependencies: [glib_dep, math_dep],
)
test('sys-status', test_sys_status)

test_power_key = executable(
  'test-power-key',
  ['tests/test_power_key.c', 'src/power-key.c'],
  include_directories: include_directories('src'),
  dependencies: [glib_dep],
)
test('power-key', test_power_key)

test_toplevel_manager = executable(
  'test-toplevel-manager',
  ['tests/test_toplevel_manager.c', 'src/toplevel-manager.c', toplevel_client_h, toplevel_protocol_c],
  include_directories: include_directories('src'),
  dependencies: [gtk4_dep, wayland_client_dep],
)
test('toplevel-manager', test_toplevel_manager)

test_ui_lifecycle = executable(
  'test-ui-lifecycle',
  [
    'tests/test_ui_lifecycle.c',
    'src/layer-dashboard.c',
    'src/layer-overlay.c',
    'src/settings-view.c',
    'src/dbus-compat.c',
    'src/sys-status.c',
    'src/toplevel-manager.c',
    'src/motion-stage.c',
    'src/glass-card.c',
    'src/glass-gl.c',
    'src/glass-icon.c',
    'src/analog-clock.c',
    'src/calendar-view.c',
    'src/wallpaper.c',
    'src/perf-monitor.c',
    toplevel_client_h,
    toplevel_protocol_c,
  ],
  include_directories: include_directories('src', 'core'),
  dependencies: [
    layer_shell_dep,
    gtk4_dep,
    adw_dep,
    wayland_client_dep,
    epoxy_dep,
    ha_core_dep,
  ],
)
sh = find_program('sh')
test(
  'ui-lifecycle',
  sh,
  args: [files('tests/run-ui-lifecycle.sh'), test_ui_lifecycle, files('session/phoc.ini')],
  depends: test_ui_lifecycle,
  timeout: 60,
)

py3 = find_program('python3')
test(
  'css-and-session-contract',
  py3,
  args: [meson.project_source_root() / 'tests' / 'test_css_contract.py', meson.project_source_root()],
)
