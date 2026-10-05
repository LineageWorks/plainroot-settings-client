project(
  'lattice-settings-client',
  'c',
  version: '0.1.0',
  license: 'LGPL-3.0-or-later',
  license_files: ['LICENSE', 'COPYING'],
  meson_version: '>= 1.3.0',
  default_options: ['warning_level=3', 'c_std=c11'],
)

gio = dependency('gio-2.0', version: '>= 2.66')

settings_client = shared_library(
  'lattice-settings-client',
  'src/settings_client.c',
  include_directories: include_directories('include'),
  dependencies: gio,
  c_args: ['-DLATTICE_SETTINGS_CLIENT_BUILD'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  install: true,
)

install_headers('include/lattice/settings/client.h', subdir: 'lattice/settings')

pkg = import('pkgconfig')
pkg.generate(
  settings_client,
  name: 'lattice-settings-client',
  description: 'Typed client for the Lattice session settings service',
  subdirs: '.',
  requires_private: ['gio-2.0 >= 2.66'],
)
