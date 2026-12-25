#!/bin/bash
# Compare the glib and fnmatch replacements with the originals, on Linux.
# usage: run_host_tests.sh WORKDIR   (for the compiled programs)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$1
mkdir -p "$out"
gcc -Wall -Wextra -o "$out/glib_real" "$here/test_glib.c" $(pkg-config --cflags --libs glib-2.0)
gcc -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -g -o "$out/glib_mini" -idirafter "$here/../include" -I"$here/../include" "$here/test_glib.c" "$here/../glib_mini.c"
gcc -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -g -Dfnmatch=my_fnmatch -c -o "$out/my_fnmatch.o" "$here/../fnmatch.c"
gcc -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -g -o "$out/fnmatch" "$here/test_fnmatch.c" "$out/my_fnmatch.o"
status=0
count=0
for ini in "$here"/config/*.ini; do
    "$out/glib_real" "$ini" > "$out/real.txt" && "$out/glib_mini" "$ini" > "$out/mini.txt" &&
        diff "$out/real.txt" "$out/mini.txt" || { echo "FAIL $(basename "$ini")"; status=1; }
    count=$((count + 1))
done
echo "glib: $count files compared, status $status"
[ "$count" -ge 10 ] || status=1
"$out/fnmatch" || status=1
exit $status
