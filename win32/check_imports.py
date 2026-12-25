#!/usr/bin/env python3
"""Check that a program will load on 32-bit Windows 7 with nothing else installed.

usage: check_imports.py PROGRAM.EXE [READOBJ]

Every imported function must be listed in win7_imports.txt. Before adding one,
look up its minimum supported client in Microsoft's documentation: it must be
Windows 7 or earlier. For msvcrt.dll, it must be in Windows 7's own copy.
"""

import pathlib
import re
import subprocess
import sys


def main():
    program = sys.argv[1]
    readobj = sys.argv[2] if len(sys.argv) > 2 else "llvm-readobj"
    text = subprocess.run([readobj, "--file-headers", "--coff-imports", program], check=True,
                          stdout=subprocess.PIPE, universal_newlines=True).stdout

    allowed = set()
    for line in (pathlib.Path(__file__).parent / "win7_imports.txt").read_text().splitlines():
        if line and not line.startswith("#"):
            dll, names = line.split(":")
            allowed.update((dll.lower(), name) for name in names.split())

    problems = []
    fields = dict(re.findall(r"^ *(Machine|M\w+SubsystemVersion|M\w+OperatingSystemVersion): (?:\w+ \()?(\w+)", text, re.M))
    if fields["Machine"] != "0x14C":
        problems.append("not a 32-bit x86 program")
    for kind in ("Subsystem", "OperatingSystem"):
        version = int(fields[f"Major{kind}Version"]), int(fields[f"Minor{kind}Version"])
        if version > (6, 1):
            problems.append(f"{kind} version is {version[0]}.{version[1]}, Windows 7 is 6.1")

    imports = set()
    for section in re.findall(r"^(?:Delay)?Import \{\n(.*?)^\}", text, re.M | re.S):
        dll = re.search(r"Name: (\S+)", section)[1].lower()
        imports.update((dll, symbol) for symbol in re.findall(r"Symbol: (\S*)", section))
    if re.search(r"Symbol:\s+\(\d+\)|Ordinal:", text):
        problems.append("imports a function by number: cannot check")
    if not imports:
        problems.append("no imports found: cannot check")
    problems += [f"{dll}: {name} is not in win7_imports.txt" for dll, name in sorted(imports - allowed)]

    for problem in problems:
        print(f"{program}: {problem}", file=sys.stderr)
    if not problems:
        print(f"{program}: {len(imports)} imports, all available on Windows 7")
    return 1 if problems else 0


sys.exit(main())
