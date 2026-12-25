#!/bin/bash
# Make the zip file to distribute, from a finished build.
# usage: win32/package.sh BUILD_DIR     (llvm-mingw must be on PATH)
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
version=$(sed -n 's/.*VERSION "\(.*\)".*/\1/p' "$build/src/version.h")
name=tio-$version-windows
out=$build/package/$name

rm -rf "${build:?}/package"
mkdir -p "$out/licenses" "$out/examples"
i686-w64-mingw32-strip -o "$out/tio.exe" "$build/src/tio.exe"
python3 "$root/win32/check_imports.py" "$out/tio.exe"
cp "$root/win32/README-Windows.txt" "$root/win32/config.example" "$root/man/tio.1.txt" "$out"
cp "$root"/examples/lua/*.lua "$out/examples"
cp "$root/LICENSE" "$out/licenses/tio.txt"
cp "$root/subprojects/tre-0.9.0/LICENSE" "$out/licenses/tre.txt"
# Lua's licence is at the end of its main header
sed -n '/^\* Copyright/,/^\*\*\*/p' "$root/subprojects/lua-5.4.8/src/lua.h" | sed '$d; s/^\* \{0,1\}//' > "$out/licenses/lua.txt"
test -s "$out/licenses/lua.txt"
toolchain=$(dirname "$(command -v i686-w64-mingw32-clang)")/..
cp "$toolchain/i686-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt" "$out/licenses/mingw-w64.txt"
cp "$toolchain/i686-w64-mingw32/share/mingw32/COPYING.winpthreads.txt" "$out/licenses/winpthreads.txt"
cp "$toolchain/LICENSE.TXT" "$out/licenses/llvm.txt"
cp "$root/win32/COPYING" "$out/licenses/COPYING.txt"
sed -i "s/@VERSION@/$version/" "$out/README-Windows.txt"
sed -i 's/\r*$/\r/' "$out"/*.txt "$out"/config.example "$out"/licenses/*.txt

(cd "$build/package" && python3 -m zipfile -c "$name.zip" "$name")
ls -l "$build/package/$name.zip"
