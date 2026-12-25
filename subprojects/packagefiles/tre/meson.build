project('tre', 'c', version : '0.9.0', license : 'BSD-2-Clause', default_options : ['warning_level=0'])

# Plain 8-bit POSIX regular expressions; no approximate matching or wide characters
conf = configuration_data()
conf.set('HAVE_SYS_TYPES_H', 1)
conf.set('TRE_REGEX_T_FIELD', 'value')
conf.set_quoted('TRE_VERSION', '0.9.0')
configure_file(output : 'config.h', configuration : conf)
configure_file(output : 'tre-config.h', configuration : conf)

tre_inc = include_directories('.', 'local_includes')
tre_lib = static_library('tre', files(
  'lib/regcomp.c', 'lib/regerror.c', 'lib/regexec.c', 'lib/tre-ast.c', 'lib/tre-compile.c',
  'lib/tre-match-backtrack.c', 'lib/tre-match-parallel.c', 'lib/tre-mem.c', 'lib/tre-parse.c',
  'lib/tre-stack.c', 'lib/xmalloc.c'),
  c_args : ['-DHAVE_CONFIG_H'], include_directories : tre_inc)

tre_dep = declare_dependency(link_with : tre_lib, include_directories : tre_inc)
