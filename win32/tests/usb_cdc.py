"""An emulated USB CDC serial adapter for a QEMU virtual machine.

It talks the usbredir protocol to a QEMU "usb-redir" device:

  -chardev socket,id=usb,path=usb.sock,server=on,wait=off -device usb-redir,chardev=usb

Windows uses its own driver, usbser.sys, for it.
"""

import socket
import struct
import threading

HELLO, CONNECT, INTERFACE_INFO, EP_INFO = 0, 1, 4, 5
SET_CONFIGURATION, GET_CONFIGURATION, CONFIGURATION_STATUS = 6, 7, 8
SET_ALT, GET_ALT, ALT_STATUS = 9, 10, 11
START_INTERRUPT, STOP_INTERRUPT, INTERRUPT_STATUS, CANCEL = 15, 16, 17, 21
CONTROL, BULK, INTERRUPT = 100, 101, 103

# Device version, maximum packet sizes, 64-bit packet IDs and 32-bit lengths. USB 3 controllers need them.
CAPABILITIES = 1 << 1 | 1 << 4 | 1 << 5 | 1 << 6

BULK_HEADER = "<BBHIH"  # Endpoint, status, length, stream, high half of length

VENDOR, PRODUCT = 0x1209, 0x0001    # pid.codes test IDs


def string(text):
    data = text.encode("utf-16le")
    return bytes([len(data) + 2, 3]) + data


DEVICE = struct.pack("<BBHBBBBHHHBBBB", 18, 1, 0x200, 2, 0, 0, 64, VENDOR, PRODUCT, 0x100, 1, 2, 3, 1)
BODY = (bytes([9, 4, 0, 0, 1, 2, 2, 1, 0,       # Communications interface
               5, 0x24, 0, 0x10, 1,             # Header
               5, 0x24, 1, 0, 1,                # Call management
               4, 0x24, 2, 2,                   # Abstract control management
               5, 0x24, 6, 0, 1,                # Union
               7, 5, 0x83, 3, 16, 0, 8,         # Notifications
               9, 4, 1, 0, 2, 10, 0, 0, 0,      # Data interface
               7, 5, 0x02, 2, 0, 2, 0,          # Bulk out, 512 bytes
               7, 5, 0x81, 2, 0, 2, 0]))        # Bulk in, 512 bytes
CONFIGURATION = struct.pack("<BBHBBBBB", 9, 2, 9 + len(BODY), 2, 1, 0, 0x80, 50) + BODY
STRINGS = [bytes([4, 3, 9, 4]), string("tio"), string("Emulated serial port"), string("TIO0001")]


class UsbSerial:
    """Plugged in from construction to unplug(). Records what the driver asks for:
    coding = (baud rate, stop bits, parity, data bits), lines = list of (DTR, RTS),
    breaks = list of durations, 0 being the end"""

    def __init__(self, path):
        self.lock = threading.Condition()
        self.received = b""
        self.outgoing = b""
        self.reads = []         # Outstanding bulk in requests: (id, length)
        self.coding = None
        self.lines = []
        self.breaks = []
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.connect(path)
        self.packet(HELLO, 0, b"tio test".ljust(64, b"\0") + struct.pack("<I", CAPABILITIES))
        threading.Thread(target=self.run, daemon=True).start()

    def unplug(self):
        self.socket.shutdown(socket.SHUT_RDWR)
        self.socket.close()

    def send(self, data):
        with self.lock:
            self.outgoing += data
            self.answer_reads()

    def expect(self, data, timeout=10):
        """Wait for data from the computer and consume up to its end"""
        with self.lock:
            assert self.lock.wait_for(lambda: data in self.received, timeout), f"no {data!r} in {self.received!r}"
            self.received = self.received.split(data, 1)[1]

    # Protocol

    def packet(self, kind, ident, data):
        self.socket.sendall(struct.pack("<III" if kind == HELLO else "<IIQ", kind, len(data), ident) + data)

    def exactly(self, count):
        data = b""
        while len(data) < count:
            part = self.socket.recv(count - len(data))
            if not part:
                raise OSError("closed")
            data += part
        return data

    def announce(self):
        def table(values, code, default):
            return struct.pack(f"<32{code}", *(values.get(i, default) for i in range(32)))
        # Endpoint n is at index n for output and 16 + n for input
        self.packet(EP_INFO, 0, table({0: 0, 16: 0, 2: 2, 17: 2, 19: 3}, "B", 255) + table({19: 8}, "B", 0) +
                    table({2: 1, 17: 1}, "B", 0) + table({0: 64, 16: 64, 2: 512, 17: 512, 19: 16}, "H", 0))
        self.packet(INTERFACE_INFO, 0, struct.pack("<I", 2) + table({1: 1}, "B", 0) + table({0: 2, 1: 10}, "B", 0) +
                    table({0: 2}, "B", 0) + table({0: 1}, "B", 0))
        self.packet(CONNECT, 0, struct.pack("<BBBBHHH", 2, 2, 0, 0, VENDOR, PRODUCT, 0x100))

    def answer_reads(self):
        while self.reads and self.outgoing:
            ident, length = self.reads.pop(0)
            data, self.outgoing = self.outgoing[:length], self.outgoing[length:]
            self.packet(BULK, ident, struct.pack(BULK_HEADER, 0x81, 0, len(data), 0, 0) + data)

    def control(self, ident, data):
        endpoint, request, kind, _, value, index, length = struct.unpack("<BBBBHHH", data[:10])
        payload = data[10:]
        reply, status = b"", 0
        if (kind, request) == (0x80, 6):                        # Get descriptor
            table = {1: [DEVICE], 2: [CONFIGURATION], 3: STRINGS,
                     6: [struct.pack("<BBHBBBBBB", 10, 6, 0x200, 2, 0, 0, 64, 1, 0)]}.get(value >> 8, [])
            if value & 255 < len(table):
                reply = table[value & 255][:length]
            else:
                status = 4                                      # Stall
        elif (kind, request) in ((0x80, 0), (0x81, 0), (0x82, 0)):  # Get status
            reply = b"\0\0"
        elif (kind, request) == (0x21, 0x20):                   # Set line coding
            self.coding = struct.unpack("<IBBB", payload[:7])
        elif (kind, request) == (0xa1, 0x21):                   # Get line coding
            reply = struct.pack("<IBBB", *(self.coding or (9600, 0, 0, 8)))
        elif (kind, request) == (0x21, 0x22):                   # Set control line state
            self.lines.append((bool(value & 1), bool(value & 2)))
        elif (kind, request) == (0x21, 0x23):                   # Send break
            self.breaks.append(value)
        elif kind & 0x60 and kind & 0x80:
            status = 4
        size = len(reply) if kind & 0x80 else length
        self.packet(CONTROL, ident, struct.pack("<BBBBHHH", endpoint, request, kind, status, value, index, size) + reply)
        self.lock.notify_all()

    def run(self):
        try:
            header = "<III"     # Up to and including the greeting
            while True:
                kind, length, ident = struct.unpack(header, self.exactly(struct.calcsize(header)))
                header = "<IIQ"
                data = self.exactly(length)
                with self.lock:
                    self.handle(kind, ident, data)
        except OSError:
            pass

    def handle(self, kind, ident, data):
        if kind == HELLO:
            self.announce()
        elif kind == SET_CONFIGURATION:
            self.packet(CONFIGURATION_STATUS, ident, bytes([0, data[0]]))
        elif kind == GET_CONFIGURATION:
            self.packet(CONFIGURATION_STATUS, ident, bytes([0, 1]))
        elif kind == SET_ALT:
            self.packet(ALT_STATUS, ident, bytes([0, data[0], data[1]]))
        elif kind == GET_ALT:
            self.packet(ALT_STATUS, ident, bytes([0, data[0], 0]))
        elif kind in (START_INTERRUPT, STOP_INTERRUPT):
            self.packet(INTERRUPT_STATUS, ident, bytes([0, data[0]]))
        elif kind == CONTROL:
            self.control(ident, data)
        elif kind == BULK:
            endpoint, _, length, _, high = struct.unpack(BULK_HEADER, data[:10])
            if endpoint & 0x80:
                self.reads.append((ident, min(length | high << 16, 16384)))
                self.answer_reads()
            else:
                self.received += data[10:]
                self.packet(BULK, ident, struct.pack(BULK_HEADER, endpoint, 0, length, 0, high))
                self.lock.notify_all()
        elif kind == CANCEL:
            if any(read[0] == ident for read in self.reads):
                self.reads = [read for read in self.reads if read[0] != ident]
                self.packet(BULK, ident, struct.pack(BULK_HEADER, 0x81, 1, 0, 0, 0))
