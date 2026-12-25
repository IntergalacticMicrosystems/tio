"""Tests of tio.exe on a real Windows system, run from Linux with pytest.

They need a Windows virtual machine reachable over SSH (with PowerShell as the
shell) whose COM1 and COM2 are each connected to a Unix socket on this computer, as QEMU does
with "-chardev socket,path=com1.sock,server=on,wait=off". tio.exe must already be in
TIO_TEST_DIR. Settings, with their defaults:

  TIO_TEST_SSH     command that runs its arguments in the VM        (required)
  TIO_TEST_SERIAL  path of the socket for TIO_TEST_PORT              (required)
  TIO_TEST_PORT    serial port to use                               (COM1)
  TIO_TEST_DIR     folder in the VM                                 (C:\\t)
  TIO_TEST_SOCKET  host:port that is forwarded to port 4242 in the VM   (none)
  TIO_TEST_USB     socket of a QEMU usb-redir device, see usb_cdc.py    (none)
"""

import base64
import fcntl
import os
import pty
import re
import select
import shlex
import socket
import struct
import subprocess
import termios
import threading
import time
import warnings

import pytest

from usb_cdc import UsbSerial

SSH = shlex.split(os.environ["TIO_TEST_SSH"])
PORT = os.environ.get("TIO_TEST_PORT", "COM1")
DIR = os.environ.get("TIO_TEST_DIR", r"C:\t")
QUIT = b"\x14q"


def command_line(script):
    script = "$ProgressPreference='SilentlyContinue'; Set-Location -ErrorAction Stop -LiteralPath '" + DIR + "'; " + script
    return "powershell -NoProfile -EncodedCommand " + base64.b64encode(script.encode("utf-16le")).decode()


def powershell(script, check=True, timeout=30):
    """Run a script in the VM and return its output"""
    result = subprocess.run(SSH + [command_line(script)], stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
    text = result.stdout.decode(errors="replace").replace("\r\n", "\n")
    assert not check or result.returncode == 0, text
    return text


def put(name, data):
    # In pieces, as the length of a command line is limited
    for i in range(0, len(data), 6000):
        powershell(f"$f = [IO.File]::Open('{DIR}\\{name}', '{'Append' if i else 'Create'}'); "
                   f"$b = [Convert]::FromBase64String('{base64.b64encode(data[i:i + 6000]).decode()}'); "
                   "$f.Write($b, 0, $b.Length); $f.Close()")


def get(name):
    return base64.b64decode(powershell(f"[Convert]::ToBase64String([IO.File]::ReadAllBytes('{DIR}\\{name}'))"))


class Reader:
    """Collects what arrives on a file descriptor"""

    def __init__(self, fd):
        self.fd = fd
        self.data = b""

    def pump(self, timeout):
        if not select.select([self.fd], [], [], timeout)[0]:
            return False
        try:
            data = os.read(self.fd, 65536)
        except OSError:
            data = b""
        self.data += data
        return bool(data)

    def expect(self, pattern, timeout=6):
        """Wait for a regular expression and consume the data up to its end"""
        end = time.time() + timeout
        while True:
            match = re.search(pattern, self.data, re.DOTALL)
            if match:
                self.data = self.data[match.end():]
                return match
            assert time.time() < end, f"no {pattern!r} in {self.data[-2000:]!r}"
            self.pump(0.1)

    def read(self, count, timeout=6):
        end = time.time() + timeout
        while len(self.data) < count and time.time() < end:
            self.pump(0.1)
        data, self.data = self.data[:count], self.data[count:]
        return data

    def quiet(self, seconds=0.5):
        """Return everything received until nothing more arrives for a while"""
        while self.pump(seconds):
            pass
        data, self.data = self.data, b""
        return data


class Port(Reader):
    """Our end of a serial cable"""

    def __init__(self, path):
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.connect(path)
        super().__init__(None)
        self.arrived = threading.Condition()
        self.incoming = b""
        threading.Thread(target=self.receive, daemon=True).start()

    def receive(self):
        """Always read, or the port in the VM stalls once the socket is full"""
        try:
            while data := self.socket.recv(65536):
                with self.arrived:
                    self.incoming += data
                    self.arrived.notify()
        except OSError:
            pass

    def pump(self, timeout):
        with self.arrived:
            if not self.incoming:
                self.arrived.wait(timeout)
            data, self.incoming = self.incoming, b""
        self.data += data
        return bool(data)

    def close(self):
        self.socket.shutdown(socket.SHUT_RDWR)
        self.socket.close()

    def send(self, data):
        self.socket.sendall(data)


class Tio(Reader):
    """tio.exe in a Windows console"""

    def __init__(self, args, env="", command=None):
        command = command or f'{env} .\\tio.exe {args}'
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")     # About forking with threads: the child only calls exec
            self.pid, fd = pty.fork()
        if self.pid == 0:
            os.environ["TERM"] = "xterm-256color"
            os.execvp(SSH[0], [SSH[0], "-t"] + SSH[1:] + [command_line(command + '; "status=$LASTEXITCODE"')])
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("4H", 24, 80, 0, 0))
        super().__init__(fd)

    def type(self, data):
        os.write(self.fd, data)

    def connected(self):
        self.expect(rb"Connected to")
        time.sleep(0.2)
        return self

    def quit(self, status=0):
        self.type(QUIT)
        self.expect(rb"status=%d" % status)
        self.close()

    def close(self):
        if self.pid:
            os.close(self.fd)
            os.waitpid(self.pid, 0)
            self.pid = 0


@pytest.fixture
def port():
    port = Port(os.environ["TIO_TEST_SERIAL"])
    port.quiet(0.1)
    yield port
    port.close()


@pytest.fixture
def tio():
    started = []

    def start(args, **options):
        started.append(Tio(args, **options))
        return started[-1]

    yield start
    for t in started:
        t.close()


@pytest.fixture(autouse=True)
def clean():
    yield
    powershell(f"Get-Process tio -ErrorAction SilentlyContinue | ? Path -like '{DIR}\\*' | Stop-Process -Force; "
               "Remove-Item -ErrorAction SilentlyContinue config, *.log, *.bin, *.lua, *.inc, *.sock; exit 0")


def running():
    """Number of tio processes started from our folder"""
    return int(powershell(f"@(Get-Process tio -ErrorAction SilentlyContinue | ? Path -like '{DIR}\\*').Count; exit 0"))


ALL_BYTES = bytes(range(256))


# Without a port

def test_version():
    assert powershell(r".\tio.exe --version").startswith("tio v")


def test_list():
    text = powershell(r".\tio.exe --list")
    assert re.search(rf"^{PORT} +\w{{4}} +[\d.]+ Serial +Communications Port \({PORT}\)$", text, re.M), text


def test_invalid_option():
    text = powershell(r".\tio.exe -b fast COM1; $LASTEXITCODE", check=False)
    assert "Invalid baudrate" in text and text.strip().endswith("1")


def test_config_profile(port, tio):
    put("config", b"[include more.inc]\r\n[my device]\r\npattern = ^my(COM[0-9]+)$\r\ndevice = %m1\r\nbaudrate = 57600\r\n")
    put("more.inc", f"[extra]\r\ndevice = {PORT}\r\nbaudrate = 4800\r\n".encode())
    t = tio("my" + PORT).connected()
    t.type(b"\x14c")
    t.expect(rb"Baudrate: 57600")
    t.quit()
    t = tio("extra").connected()
    t.type(b"\x14c")
    t.expect(rb"Baudrate: 4800")
    t.quit()


def test_config_error():
    put("config", b"[x]\nbaudrate = fast\n")
    text = powershell(r".\tio.exe x; $LASTEXITCODE", check=False)
    assert "cannot be interpreted" in text and text.strip().endswith("1")


# Serial port

def test_terminal(port, tio):
    t = tio(PORT).connected()
    port.send("Hello æ€😀\r\n".encode())
    t.expect("Hello æ€😀".encode())
    t.type(b"abc\r")
    assert port.read(4) == b"abc\r"
    t.type(b"\x03\x1a\x1b[A\x7f\t")     # Ctrl-C, Ctrl-Z, up, backspace, tab
    assert port.read(7) == b"\x03\x1a\x1b[A\x7f\t"
    t.type("é€".encode())
    assert port.read(5) == "é€".encode()
    t.quit()


def test_unsupported_baudrate(port):
    text = powershell(rf".\tio.exe -b 921600 {PORT}; $LASTEXITCODE", check=False)
    assert "does not support these settings" in text
    assert text.endswith("1\n"), text


def test_receive_binary(port, tio):
    """Nothing is lost at 115200 baud. QEMU does not limit the speed, so do that here."""
    data = ALL_BYTES * 1024
    t = tio(PORT + " --log --log-file rx.log").connected()
    start = time.monotonic()
    for i in range(0, len(data), 1500):
        port.send(data[i:i + 1500])
        while time.monotonic() - start < i / 15000:     # 30% more than 115200 baud
            t.pump(0.01)
    t.quiet(1)
    t.quit()
    received = get("rx.log")
    assert len(received) == len(data)
    assert received == data


def test_send_binary(port):
    # Much more than the 64 KB tio reads ahead
    powershell(f"$b = New-Object byte[] 200000; (New-Object Random 1).NextBytes($b); [IO.File]::WriteAllBytes('{DIR}\\tx.bin', $b)")
    data = get("tx.bin")
    assert len(data) == 200000
    text = powershell(f'cmd /c "tio.exe {PORT} < tx.bin"')
    assert port.read(len(data), 20) == data, text


def test_quit_with_blocked_output(port, tio):
    """Nothing reads what tio prints, so its main thread is stuck"""
    t = tio('', command=f'cmd /c ".\\tio.exe {PORT} | ping -n 15 127.0.0.1 > NUL"')
    time.sleep(2)
    port.send(b"x" * 100000)
    time.sleep(2)
    assert running() == 1
    t.type(QUIT)
    time.sleep(2)
    assert running() == 0


def test_flush_while_receiving(port, tio):
    """Not mistaken for an unplugged port, which would end tio here"""
    t = tio(PORT + " --no-reconnect").connected()
    for _ in range(20):
        port.send(b"x" * 5000)
        t.type(b"\x14F")
        time.sleep(0.1)
    port.quiet(0.5)
    t.type(b"alive")
    port.expect(rb"alive")
    t.quit()


def test_close_window(port, tio):
    """Closing the window saves the log"""
    t = tio(PORT + " --log --log-file closed.log").connected()
    port.send(b"no line end")
    t.expect(rb"no line end")
    t.close()
    time.sleep(1)
    assert running() == 0
    assert get("closed.log") == b"no line end"


def test_input_mapping(port, tio):
    t = tio(PORT + " -m INLCR --log --log-file map.log").connected()
    port.send(b"a\nb")
    t.expect(rb"b")
    t.quit()
    assert get("map.log") == b"a\rb"


def test_output_delay(port, tio):
    t = tio(PORT + " -o 20").connected()
    start = time.monotonic()
    t.type(b"0123456789")
    assert port.read(10) == b"0123456789"
    assert time.monotonic() - start > 0.17
    t.quit()


def test_settings(port, tio):
    """The port accepts all settings, and the previous ones come back afterwards.
    See test_usb_requests for what reaches the device."""
    powershell(f"mode {PORT} baud=2400 parity=o data=8 stop=1")
    before = powershell("mode " + PORT)
    assert "2400" in before
    t = tio(PORT + " -b 9600 -d 7 -p even -s 2 -f soft").connected()
    port.send(b"still here")
    t.expect(rb"still here")
    t.quit()
    assert powershell("mode " + PORT) == before


def test_lines(port, tio):
    t = tio(PORT).connected()
    t.type(b"\x14L")
    t.expect(rb"DTR: LOW.*?RTS: LOW.*?CTS: LOW.*?DSR: LOW")
    t.type(b"\x14g0")
    t.expect(rb"DTR to HIGH")
    t.type(b"\x14L")
    t.expect(rb"DTR: HIGH.*?RTS: LOW")
    t.type(b"\x14g1")
    t.expect(rb"RTS to HIGH")
    t.type(b"\x14L")
    t.expect(rb"DTR: HIGH.*?RTS: HIGH")
    t.type(b"\x14b")
    t.quit()


def test_busy_port(port, tio):
    first = tio(PORT).connected()
    text = powershell(rf".\tio.exe --no-reconnect {PORT}; $LASTEXITCODE", check=False)
    assert "In use by another program" in text, text

    # Normally it waits, but has to say what for
    second = tio(PORT)
    second.expect(rb"Could not open COM\d \(In use by another program\)")
    first.quit()
    second.expect(rb"Connected to")
    second.quit()


def test_missing_port(tio):
    t = tio("COM77")
    t.expect(rb"Could not open COM77.*?Waiting for tty device")
    t.quit()


def test_quit_while_receiving(port, tio):
    for _ in range(3):
        t = tio(PORT).connected()
        port.send(b"x" * 20000)
        t.quit()
        port.quiet(0.1)


# Features

def test_hex_and_line_modes(port, tio):
    t = tio(PORT + " --output-mode hex").connected()
    port.send(b"\x00\xffA")
    t.expect(rb"00 ff 41")
    t.quit()
    t = tio(PORT + " --input-mode line").connected()
    t.type(b"helo\x1b[D\x1b[Dl\r")
    port.expect(rb"hello")
    t.type(b"\x1b[A\r")
    port.expect(rb"hello")
    t.quit()


@pytest.mark.parametrize("format,pattern", [
    ("24hour", rb"\[\d\d:\d\d:\d\d\.\d{3}\] line"),
    ("24hour-start", rb"\[00:00:\d\d\.\d{3}\] line"),
    ("iso8601", rb"\[\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}\] line"),
    ("epoch-usec", rb"\[1[78]\d{8}\.\d{6}\] line"),
])
def test_timestamps(port, tio, format, pattern):
    t = tio(PORT + f" -t --timestamp-format {format} -c none").connected()
    port.send(b"line\r\n")
    t.expect(pattern)
    t.quit()


def test_automatic_log_name(port, tio):
    t = tio(PORT + " --log").connected()
    port.send(b"logged\n")
    t.expect(b"logged")
    # Written after each line, not just at exit
    assert "logged" in powershell("$f = [IO.File]::Open((Get-Item tio_*_*.log), 'Open', 'Read', 'ReadWrite'); "
                                  "(New-Object IO.StreamReader $f).ReadToEnd()")
    t.quit()


def test_script(port, tio):
    put("test.lua", rb'''
tio.write("login\n")
local found = tio.expect("name: (%w+)", 5000)
tio.write("got " .. tostring(found) .. "\n")
tio.write("line " .. tostring(tio.readline(5000)) .. "\n")
tio.write("timeout " .. tostring(tio.read(1, 300)) .. "\n")
local ports = {}
for _, p in ipairs(tio.ttysearch()) do ports[#ports + 1] = p.path end
table.sort(ports)
tio.write("ports " .. table.concat(ports, ","):match("COM1,COM2") .. "\n")
tio.write("end\n")
''')
    t = tio(PORT + " --script-file test.lua")
    port.expect(rb"login\n")
    port.send(b"your name: fred ")
    port.expect(rb"got f\w*\n")
    port.send(b"text\n")
    port.expect(rb"line .*text\n")
    start = time.monotonic()
    port.expect(rb"timeout nil\nports COM1,COM2\nend\n")
    assert time.monotonic() - start > 0.25
    t.quit()


def test_exec(port, tio):
    t = tio(PORT + ' --exec "echo one&& echo two 1>&2&& exit 3"')
    port.expect(rb"one\r\n.*two")
    t.expect(rb"exited with status 3.*status=3")

    # Not kept waiting by what stays in the background; the normal, 64-bit cmd.exe
    t = tio(PORT + ' --exec "start /b ping -n 20 127.0.0.1 > NUL& echo arch=%PROCESSOR_ARCHITECTURE%=& exit -1"')
    port.expect(rb"arch=(AMD64|ARM64)=")
    t.expect(rb"exited with status -1.*status=-1")


def crc16(data):
    crc = 0
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = (crc << 1 ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xffff
    return crc


def receive_blocks(port):
    """Receive one XMODEM or YMODEM file"""
    data = b""
    port.send(b"C")
    while True:
        start = port.read(1, 15)
        assert start in (b"\x01", b"\x02", b"\x04"), start
        if start == b"\x04":
            port.send(b"\x06")
            return data
        size = 128 if start == b"\x01" else 1024
        block = port.read(size + 4)
        assert block[0] ^ block[1] == 255
        if crc16(block[2:-2]) != int.from_bytes(block[-2:], "big"):
            port.send(b"\x15")
            continue
        data += block[2:-2]
        port.send(b"\x06")


@pytest.mark.parametrize("protocol", ["0", "1"])
def test_xmodem_send(port, tio, protocol):
    data = (ALL_BYTES + b"\r\n\x1a") * 20
    put("send.bin", data)
    t = tio(PORT).connected()
    t.type(b"\x14x" + protocol.encode())
    t.expect(rb"file name:")
    t.type(b"send.bin\r")
    t.expect(rb"abort transfer")
    received = receive_blocks(port)
    assert received[:len(data)] == data
    t.expect(rb"Done")
    t.quit()


def test_xmodem_receive(port, tio):
    data = (ALL_BYTES + b"\r\n\x1a") * 3
    data += b"\x1a" * (-len(data) % 128)
    t = tio(PORT).connected()
    t.type(b"\x14x2")
    t.expect(rb"file name:")
    t.type(b"receive.bin\r")
    port.expect(rb"C", 15)
    for i in range(0, len(data), 128):
        block = data[i:i + 128]
        number = (i // 128 + 1) & 255
        port.send(bytes([1, number, 255 - number]) + block + crc16(block).to_bytes(2, "big"))
        port.expect(rb"\x06")
    port.send(b"\x04")
    port.expect(rb"\x06")
    t.expect(rb"Done")
    t.quit()
    assert get("receive.bin") == data


@pytest.mark.skipif("TIO_TEST_SOCKET" not in os.environ, reason="no forwarded port")
def test_sockets(port, tio):
    host, number = os.environ["TIO_TEST_SOCKET"].split(":")
    t = tio(PORT + " -S inet:4242").connected()
    clients = [socket.create_connection((host, int(number))) for _ in range(3)]
    time.sleep(1)
    port.send(b"to all")
    def receive(client, count):
        client.settimeout(5)
        received = b""
        while len(received) < count:
            part = client.recv(count - len(received))
            assert part, "closed"
            received += part
        return received

    for client in clients:
        assert receive(client, 6) == b"to all"
    for i, client in enumerate(clients):
        client.sendall(b"from %d" % i)
        assert port.read(6) == b"from %d" % i
    clients[0].close()
    time.sleep(0.5)
    port.send(b"more")
    assert receive(clients[1], 4) == b"more"
    t.quit()

    # The port can be used again at once
    t = tio(PORT + " -S inet:4242")
    t.expect(rb"Listening on socket.*Connected to")
    t.quit()
    for client in clients:
        client.close()


def test_unix_socket(port, tio):
    for _ in range(2):
        t = tio(PORT + " -S unix:test.sock")
        t.expect(rb"Listening on socket.*Connected to")
        t.quit()


def render(data, columns=80, lines=24):
    import pyte
    screen = pyte.Screen(columns, lines)
    pyte.ByteStream(screen).feed(data)
    return screen


def test_translated_ansi(port, tio):
    """Colours, cursor movement and erasing without the console's own support"""
    t = tio(PORT, env="$env:TIO_NO_VT=1;")
    data = t.expect(rb".*?Connected to COM\d").string
    port.send(b"\x1b[2J\x1b[Hplain \x1b[31mred\x1b[0m \x1b[1;32mgreen\x1b[0m \x1b[44mblue\x1b[0m\r\n"
              b"12345\x1b[3D\x1b[K|\r\nwrong\r\x1b[Kright\x1b]0;title\x07\x1b(B!\r\n\x1b[5;10Hthere\x1b[Astep\ndown")
    data += t.quiet(1.5)
    screen = render(data)
    text = "\n".join(line.rstrip() for line in screen.display)
    assert "plain red green blue\n12|\nright!\n" in text, text
    assert "\x1b" not in text and "[31m" not in text
    row = next(i for i, line in enumerate(screen.display) if line.startswith("plain"))
    assert screen.buffer[row][6].fg in ("red", "cd0000")
    assert screen.buffer[row][10].fg in ("brightgreen", "00ff00")
    assert screen.buffer[row][16].bg in ("blue", "0000ee")
    rows = {word: next(i for i, line in enumerate(screen.display) if word in line) for word in ("there", "step", "down")}
    assert rows["there"] == rows["step"] + 1 == rows["down"]
    t.quit()


@pytest.mark.parametrize("env", ["", "$env:TIO_NO_VT=1;"])
def test_console_restored(port, tio, env):
    state = '"after=$([Console]::CursorVisible),$([Console]::ForegroundColor),$([Console]::BackgroundColor),$([Console]::OutputEncoding.CodePage)"'
    t = tio(PORT + "; " + state, env=state.replace("after", "before") + ";" + env)
    before = t.expect(rb"before=([\w,]+)")[1]
    t.connected()
    port.send(b"\x1b[?25l\x1b[?5h\x1b[31;44mchanged")
    t.expect(rb"changed")
    t.type(QUIT)
    after = t.expect(rb"after=([\w,]+)")[1]
    assert before == after


# USB adapter

@pytest.fixture
def usb():
    """An adapter that can be plugged in, and the port name Windows gave it"""
    path = os.environ.get("TIO_TEST_USB")
    if not path:
        pytest.skip("no USB redirection")
    adapters = []

    def plug_in():
        adapters.append(UsbSerial(path))
        return adapters[-1]

    yield plug_in
    for adapter in adapters:
        try:
            adapter.unplug()
        except OSError:
            pass


def find_usb_port():
    for _ in range(10):
        match = re.search(r"^(COM\d+) .* usbser +USB Serial Device", powershell(r".\tio.exe --list"), re.M)
        if match:
            return match[1]
        time.sleep(1)
    assert False, "USB port not found"


def test_usb_requests(usb, tio):
    """What reaches the adapter: line settings, DTR and RTS"""
    adapter = usb()
    name = find_usb_port()
    adapter.lines.clear()
    t = tio(f"{name} -b 12345 -d 7 -p even -s 2").connected()
    assert adapter.coding == (12345, 2, 2, 7)
    assert adapter.lines[-1] == (True, True)
    for key, expected in ((b"1", (True, False)), (b"0", (False, False)), (b"1", (False, True)), (b"0", (True, True))):
        t.type(b"\x14g" + key)
        t.expect(rb"Setting (DTR|RTS) to")
        time.sleep(0.3)
        assert adapter.lines[-1] == expected
    t.type(b"\x14b")
    time.sleep(1)
    assert adapter.breaks[0] > 0 and adapter.breaks[-1] == 0
    t.quit()


def test_unplug(usb, tio):
    adapter = usb()
    t = tio(find_usb_port()).connected()
    for i in range(3):
        t.type(b"ping%d" % i)
        adapter.expect(b"ping%d" % i)
        adapter.send(b"pong%d" % i)
        t.expect(rb"pong%d" % i)
        adapter.unplug()
        t.expect(rb"Disconnected.*?Waiting for tty device")
        adapter = usb()
        t.expect(rb"Connected to", 15)
        time.sleep(0.3)
    t.quit()


def test_connect_new(usb, tio):
    t = tio("--auto-connect new")
    t.expect(rb"Waiting for tty device")
    time.sleep(1)
    adapter = usb()
    t.expect(rb"Connected to COM", 15)
    adapter.send(b"found")
    t.expect(rb"found")
    t.quit()
