project(
  'plainroot-settings-client',
  'c',
  version: '0.2.0',
  license: 'LGPL-3.0-or-later',
  license_files: ['LICENSE', 'COPYING'],
  meson_version: '>= 1.3.0',
  default_options: ['warning_level=3', 'c_std=c11'],
)

glib = dependency('glib-2.0', version: '>= 2.58')
systemd = dependency('libsystemd')

settings_client = shared_library(
  'plainroot-settings-client',
  'src/settings_client.c',
  include_directories: include_directories('include'),
  dependencies: [glib, systemd],
  c_args: ['-DPLAINROOT_SETTINGS_CLIENT_BUILD'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  install: true,
)

install_headers('include/plainroot/settings/client.h', subdir: 'plainroot/settings')

pkg = import('pkgconfig')
pkg.generate(
  settings_client,
  name: 'plainroot-settings-client',
  description: 'Typed client for the PlainrootDE session settings service',
  subdirs: '.',
  requires_private: ['glib-2.0 >= 2.58', 'libsystemd'],
)

dbus_session = find_program('dbus-run-session', required: get_option('build_tests'))
if dbus_session.found()
  concurrent_client = executable('plainroot-settings-concurrent-client',
    'tests/concurrent_client.c',
    include_directories: include_directories('include'),
    dependencies: [glib, systemd],
    link_with: settings_client,
    build_by_default: get_option('build_tests'))
  test('Concurrent settings transactions on a shared client', dbus_session,
    args: ['--', concurrent_client])
endif
