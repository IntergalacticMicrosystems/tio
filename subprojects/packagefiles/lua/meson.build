project('lua', 'c', version : '5.4.8', license : 'MIT', default_options : ['warning_level=0'])

lua_lib = static_library('lua', files(
  'src/lapi.c', 'src/lauxlib.c', 'src/lbaselib.c', 'src/lcode.c', 'src/lcorolib.c', 'src/lctype.c',
  'src/ldblib.c', 'src/ldebug.c', 'src/ldo.c', 'src/ldump.c', 'src/lfunc.c', 'src/lgc.c', 'src/linit.c',
  'src/liolib.c', 'src/llex.c', 'src/lmathlib.c', 'src/lmem.c', 'src/loadlib.c', 'src/lobject.c',
  'src/lopcodes.c', 'src/loslib.c', 'src/lparser.c', 'src/lstate.c', 'src/lstring.c', 'src/lstrlib.c',
  'src/ltable.c', 'src/ltablib.c', 'src/ltm.c', 'src/lundump.c', 'src/lutf8lib.c', 'src/lvm.c', 'src/lzio.c'))

lua_dep = declare_dependency(link_with : lua_lib, include_directories : include_directories('src'))
