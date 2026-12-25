# Native Windows port of tio: plan

Based on upstream `6fb3a64`, 2026-12-24. Combines separate plans by Claude, GPT-6.3-Astra and Gemini 4 Neon.

## Goal

One folder you can copy to any PC from Windows 7 32-bit to Windows 11 and run. No installer, runtime, Windows Update or registry setup. Linux, macOS and BSD builds unaffected, and upstream changes still easy to merge.

## Approach

1. Ship one 32-bit `tio.exe`. It also runs on 64-bit Windows.
2. Link everything statically except DLLs that are part of Windows 7. Use the built-in `msvcrt.dll`, not the newer UCRT, which Windows 7 only has after an update.
3. Leave tio's source almost untouched. Put a small Windows version of the POSIX calls it uses (a "shim") in `win32/`.

### Why a shim, not a refactor

Astra and Neon both propose splitting `tty.c` (3,012 lines) behind a new platform interface. That is the cleaner textbook design, but it rewrites the code upstream changes most, risks regressions on Linux and macOS, and needs a new POSIX test suite first.

tio uses few POSIX calls, so I tested the alternative. With about 150 lines of stub headers, 17 of 18 source files compile unmodified for i686 Windows. Only `misc.c` fails, on `fork`/`waitpid`. This proves the interface fits, not that it works at run time: the stubs have no code behind them.

This is not a copy of the MSYS2 layer. The shim calls the Windows serial API directly and only covers what tio needs.

**When to reconsider:** if phase 2 needs more than small, isolated edits in `tty.c`, or if upstream answers issue #378 by asking for a separate backend. The serial and console code in the shim would carry over.

## What was checked

| Claim | Result |
|---|---|
| Toolchain can target Windows 7 32-bit | llvm-mingw 20261215 (msvcrt) built a 32-bit exe with Lua, threads, sockets and SetupAPI. It imports only `KERNEL32`, `msvcrt`, `WS2_32` and `SETUPAPI`; 313 KB. **Not yet run on Windows.** |
| glib is unsuitable | Its docs give Windows 8 as the minimum from 2.78.4 (2.72.4 not confirmed). tio uses only its key-file, list and string helpers. |
| Old HiFiPhile port | 255 commits behind. Bundles LGPL-3.0-or-later libserialport, drops config regexes, sockets unfinished. Use as reference only. |
| SSE2 | The toolchain's default 32-bit output and its runtime libraries contain SSE2 instructions. See decision 2. |

## Layout

```
win32/
  include/        glib.h, regex.h (TRE), termios.h, poll.h, sys/*.h ...
  shim.h          force-included in Windows builds only
  serial.c        COM port: open, settings, read/write, lines, break
  fd.c            virtual descriptors, pipe(), select(), poll(), read/write/close
  console.c       keyboard input, output, ANSI colours for Windows 7
  devices.c       port listing (replaces the Linux /sys code)
  glib_mini.c     the ~25 glib functions tio uses
  compat.c        exec, fnmatch, mmap and small helpers
  check_imports.py
  cross-i686.ini  meson cross file
subprojects/      Lua 5.4.8 and TRE, pinned, built statically
```

Expected edits to existing files, all small:

- `meson.build`, `src/meson.build`: Windows branch, static dependencies, skip man pages.
- `misc.c`: `execute_shell_command()` for Windows.
- `configfile.c`: look beside the exe first.
- `log.c`: no colons in automatic file names (`log.c:46`), and flush each line, since msvcrt treats line buffering as full buffering.
- `timestamp.c`: replace `strftime("%s")`, which msvcrt lacks. Copy `tv_sec` to a `time_t` before `localtime()`; the types differ in size on 64-bit Windows.
- `tty.c`: include the Windows device list where the per-OS versions are chosen.

## Key design points

**Descriptors.** Winsock handles and C runtime descriptors can have the same number, so `read(8)` would be ambiguous. The shim hands out its own numbers from a separate range for COM ports, pipes and sockets. tio already stores all of these as `int`.

**Main loop.** Windows `select()` accepts only sockets. The shim's version uses `WaitForMultipleObjects` on the serial read event, the stdin pipe event and socket events. That is at most 19 handles; the limit is 64.

**Serial reads.** Keep one overlapped read always pending. `select()`, `poll()` and `read()` all draw from its buffer, so the main loop, Lua and file transfers share one path.

**Serial settings.**
- Open `\\.\COMn` with no sharing, which also replaces `flock` and handles COM10 and up.
- Read the current DCB first, change only the needed fields, and restore it on exit.
- Pass the baud rate straight through, so any rate the driver accepts works.
- Do the CR/NL input mapping in the shim, since tio leaves it to termios on POSIX.
- Give writes a timeout so stalled flow control can't hang tio.

**Modem lines.** Read CTS/DSR/DCD/RI from the driver. Windows can't report DTR/RTS, so remember what was last set. Keep tio's inverted HIGH/LOW display.

**Unplugging.** Treat device-gone errors as a disconnect, cancel pending I/O, close the handle at once so Windows frees the COM name, then use tio's existing retry loop.

**Port listing.** SetupAPI for name, driver, description and USB location (for the TID). Windows 7 may not record arrival time; if so, show uptime as unknown and make `--auto-connect latest` say it is unavailable. `new` works by comparing port lists.

**Console.**
- Read key events directly and convert to UTF-8 and the escape codes tio expects. Ctrl-C goes to the device; `ctrl-t q` quits.
- Use one output function that joins split UTF-8 characters.
- On Windows 10+ enable native ANSI. On Windows 7 translate colours, erase and cursor moves to console calls. Full-screen remote programs will not display fully there.
- Piped input and output are binary-safe.
- `ctrl-t q` calls `exit()` from the input thread (`tty.c:383`), so shutdown must be safe while the main thread is waiting on the port.

## Feature support

| Feature | Windows |
|---|---|
| Serial I/O, hex/line modes, mapping, logging, timestamps, Lua, X/YMODEM | Yes |
| TCP sockets (`inet:`, `inet6:`) | Yes |
| `--exec` | Yes, through `cmd.exe` with output piped to the port |
| `--auto-connect latest` | Where Windows records arrival time |
| Blink alert | Windows 10+ native; approximated on 7 |
| Unix sockets, RS-485 mode | No; clear error message |
| MSYS2/Git Bash terminal (mintty) | Appears as a pipe, so not interactive; use cmd, PowerShell or Windows Terminal |

## Phases

Each phase ends with a test that must pass.

| # | Work | Exit test |
|---|---|---|
| 0 | Cross file, pinned dependencies, import checker, CI cross-build | Probe exe passes the import check and **runs on a real Windows 7 32-bit VM** |
| 1 | glib subset, regex, fnmatch, helpers; tio links | `--version`, `--help`, profiles, includes and regex captures match Linux tio on the same config files |
| 2 | Descriptors, serial port, basic console | In the VM: all 256 byte values both ways, 1 MB with no loss, piped stdin, clean console restore |
| 3 | Listing, reconnect, modem lines, break | `--list` correct, busy port reported, port removal and return handled |
| 4 | Sockets, `--exec`, Lua, X/YMODEM | Scripted runs: file checksums match, several TCP clients, `expect` timeouts |
| 5 | Windows 7 colours, UTF-8, alerts | Checked by screenshot on Windows 7 and 11 |
| 6 | Zip, docs, real hardware | The same unzipped folder passes on clean Windows 7 32-bit, Windows 10 and 11 |

Do phase 0 first: it tests the main requirement before most of the code is written.

## Testing

- **Main rig:** Windows 7 32-bit in QEMU, with its serial port connected over TCP to a Python test script on Linux. This uses real Windows serial calls without a virtual port driver. Runs on this machine, not public CI.
- **Quick checks:** Wine, for command-line and config tests only.
- **GitHub Actions:** cross-build, import check, and non-serial tests on a Windows runner. Existing Linux and macOS jobs must stay green.
- **Import check:** every imported function must exist in a list taken from clean Windows 7 32-bit DLLs. Reject anything needing UCRT or a DLL not in Windows 7. Also review functions looked up at run time.
- **Hardware:** FTDI, CP210x, CH340 and STM32 CDC. Check line levels with a meter or scope, unusual baud rates, flow control, 100 unplug cycles. Emulation can't prove any of this.

## Package

`tio.exe`, `README-Windows.txt`, `tio.1.txt`, `config.example`, Lua examples, and `licenses/` (tio GPL, Lua, TRE, toolchain runtime). Publish the matching source with each release, as the GPL requires.

Configuration is a file named `config` beside `tio.exe`, then the existing `XDG_CONFIG_HOME` and `HOME` locations if those are set.

**Limit:** USB adapters still need their Windows driver. Windows 7 often has none built in, including for many STM32 CDC devices. tio can't remove that requirement.

## Risks

1. **Shim behaves subtly differently from POSIX.** Keep it to what tio calls; test every path in phases 2 to 4.
2. **USB drivers on surprise unplug.** Only real hardware will show this.
3. **A newer Windows function creeps in.** The import check fails the build.
4. **TRE or the glib subset parses a config differently.** Compare against Linux tio with shared test files.

## Decisions for the owner

1. **Shim or refactor?** Recommend the shim.
2. **Is an SSE2 CPU (Pentium 4 or later) acceptable as the minimum?** Recommend yes. If not, use a GCC toolchain and runtime built for older CPUs.
3. **32-bit only?** Recommend yes at first. A 64-bit build can come later; the test exe already links for x64.
4. **Windows 7 without SP1?** Recommend SP1 without later updates as the tested minimum. The design should also suit the original release, but it needs its own test.
5. **Can you supply a Windows 7 32-bit ISO and licence?** Phase 0 can't finish without one.

## Where the plans differed

| Topic | Astra | Neon | Chosen |
|---|---|---|---|
| Structure | Shared `session.c` plus separate Windows loop | Common interface, `tty.c` keeps loop | Shim; `tty.c` unchanged where possible |
| Compiler | Debian 12 GCC 12.2 | Ubuntu MinGW GCC | llvm-mingw msvcrt; already tested here, one pinned download |
| glib | inih plus own storage | Small glib-compatible subset | Neon's: keeps `configfile.c` unchanged |
| Console input | Wait on console directly | Input thread | Neon's: matches existing tio code |
| Test rig | QEMU serial over TCP | com0com driver | Astra's: no driver to install |
| Config location | Beside exe only | `%APPDATA%` and others | Beside exe first, then existing lookups |

## Existing tio bugs found on the way

Worth separate upstream pull requests:

- `tty.c:759`: "Receive file with XMODEM-CRC" calls `xymodem_send`. Fixed here.
- `configfile.c:189-190`: `exclude-drivers` and `exclude-tids` overwrite `exclude_devices`.
- `configfile.c:260`: key is spelled `rs-385-config`.
- `socket.c:232`: `optval` is passed to `setsockopt` uninitialised.
- `socket.c:104,114`: the stale socket test uses `sockfd` (still 0, so stdin)
  instead of `sfd`. Fixed here.
- `tty_connect()`: input flushed by Ctrl-T F at the wrong moment looks like an
  unplugged device. Fixed here.
- `device_name` can point into the device list, which `tio.ttysearch()` in a
  script frees. Not fixed.

## Status (2026-12-24)

Implemented, 32-bit. Tested on Windows 11 only; Windows 7 is untested, but the
build fails on any import that is not on the reviewed list in win7_imports.txt.

Differences from the plan above:

- Tests drive a real console over SSH (tests/test_windows.py). The serial ports
  are QEMU's; tests/usb_cdc.py emulates a USB adapter that uses usbser.sys, for
  unplugging. No real FTDI, CP210x or CH340 adapter has been tried.
- Unix sockets are passed through to Winsock, which has them on Windows 10+.
- Console output is collected for up to 20 ms while more data is arriving.
  Without that, tio could not keep up with 115200 baud.
- Port settings that the hardware rejects are an error, not a reconnect loop.
- Three model reviews of the finished code led to fixes for: piped input over
  64 KB being corrupted, exiting while the main thread uses the port, a silent
  wait when the port is in use, and console state after exit.

Known limits: on Windows 7, no arrival times and no non-ASCII file names (see
README-Windows.txt); times after January 2038, as time_t has 32 bits.
