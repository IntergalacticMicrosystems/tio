tio for Windows
===============

tio is a serial device tool. This version runs on Windows 7 and later, 32-bit
and 64-bit, with a processor that has SSE2. It needs nothing else: unzip it anywhere and run tio.exe from a
Command Prompt, PowerShell or Windows Terminal window. To remove it, delete
the folder.

  tio --list            Show serial ports
  tio COM3              Connect to COM3 at 115200 baud
  tio -b 9600 COM3      Connect at 9600 baud
  tio --help            Show all options

While connected, press Ctrl-T then Q to quit, or Ctrl-T then ? for the other
commands. The full manual is in tio.1.txt.

USB serial adapters need their own driver, which Windows 10 and 11 usually
install by themselves. On Windows 7 get it from the maker of the adapter.


Configuration
-------------

To save settings, copy config.example to a file named "config" (without an
extension) in the same folder as tio.exe and edit it. In configuration files
write \\ for each backslash, or use / in paths.


Differences from other systems
------------------------------

- Ports are named COM1, COM2 and so on.
- --exec runs commands with cmd.exe.
- RS-485 mode is not available.
- A port can be used by one program at a time, and only at speeds its hardware
  supports. Built-in ports usually stop at 115200 baud.
- If flow control holds back output for 5 seconds, it is discarded.
- Windows 7 does not tell when a port was plugged in, so there --list shows
  no useful uptime and --auto-connect latest may choose the wrong port.
- Before Windows 10 version 1903, file names and --exec commands can only
  contain characters of the system's own code page, and typed ones only ASCII.
- Unix sockets (-S unix:) need Windows 10 or later. Network sockets work on
  all versions, but Windows Firewall may ask for permission.
- Before Windows 10 the console cannot show everything a serial device may
  send: colours and simple cursor movement work, full-screen programs may not.
- In the MSYS2 and Git Bash terminal (mintty), run "winpty tio ...".


Licence
-------

tio is free software under the GNU General Public License, version 2 or
later. See the licenses folder, also for the libraries it contains.

This is version @VERSION@. Its source code, with the build instructions and
the download locations of the libraries, is at
https://github.com/IntergalacticMicrosystems/tio
