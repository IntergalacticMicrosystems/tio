# Native Windows support, see shim.h

win32_args = ['-D_WIN32_WINNT=0x0601', '-DWINVER=0x0601', '-D__USE_MINGW_ANSI_STDIO=1']

win32_lib = static_library('win32',
  ['compat.c', 'console.c', 'devices.c', 'fd.c', 'fnmatch.c', 'glib_mini.c', 'serial.c'],
  c_args : win32_args,
  include_directories : include_directories('include'))

win32_dep = declare_dependency(
  # The whole library, so that its start-up code is always linked in
  link_whole : win32_lib,
  sources : import('windows').compile_resources('tio.rc', depend_files : 'tio.manifest'),
  include_directories : include_directories('include'),
  # Sockets are unsigned on Windows, so FD_SET() compares them with tio's ints
  compile_args : win32_args + ['-include', meson.current_source_dir() / 'shim.h', '-Wno-sign-compare'],
  # Windows 7 is version 6.1
  link_args : ['-static', '-Wl,--major-os-version=6,--minor-os-version=1',
               '-Wl,--major-subsystem-version=6,--minor-subsystem-version=1'],
  dependencies : [
    dependency('tre'),
    compiler.find_library('setupapi'),
    compiler.find_library('winmm'),
    compiler.find_library('ws2_32'),
  ])
