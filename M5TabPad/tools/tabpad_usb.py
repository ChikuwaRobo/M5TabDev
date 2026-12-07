"""Tab5 WinUSB diagnostics and application update tool (Windows, stdlib only).

Usage: python tools/tabpad_usb.py status
       python tools/tabpad_usb.py update build/m5tabpad.bin
"""

import argparse
import ctypes
import csv
from ctypes import wintypes
import hashlib
import pathlib
import struct
import sys
import time
import uuid

DEVICE_INTERFACE_GUID = "C0318E6E-32E5-4DB7-BA72-56391EA65B7F"
EP_OUT = 0x02
EP_IN = 0x83
HEADER = struct.Struct("<4sBBHI")
MAGIC = b"TPAD"
VERSION = 1
CMD_INFO = 0x01
CMD_STATS = 0x02
CMD_SET_MODE = 0x03
CMD_TRACE = 0x04
CMD_TRACE_RAW = 0x05
CMD_TOUCH_RAW = 0x06
CMD_MATRIX_CONTROL = 0x07
CMD_MATRIX_INFO = 0x08
CMD_MATRIX_PACKET = 0x09
CMD_MATRIX_PROFILE = 0x0a
CMD_OTA_BEGIN = 0x10
CMD_OTA_DATA = 0x11
CMD_OTA_END = 0x12
CMD_REBOOT = 0x13
CMD_OTA_ABORT = 0x14
STATUS_TEXT = {
    0: "OK", 1: "bad request", 2: "busy", 3: "device I/O error",
    4: "SHA-256 mismatch", 5: "bad offset or incomplete image", 6: "no update",
    7: "touch controller does not support raw coordinate reports",
}


class GUID(ctypes.Structure):
    _fields_ = [("Data1", wintypes.DWORD), ("Data2", wintypes.WORD),
                ("Data3", wintypes.WORD), ("Data4", ctypes.c_ubyte * 8)]


class SP_DEVICE_INTERFACE_DATA(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("InterfaceClassGuid", GUID),
                ("Flags", wintypes.DWORD), ("Reserved", ctypes.c_void_p)]


def win_call(dll, name, restype, argtypes):
    function = getattr(dll, name)
    function.restype = restype
    function.argtypes = argtypes
    return function


class WinUSB:
    def __init__(self, timeout_ms=30000):
        if sys.platform != "win32":
            raise RuntimeError("This tool uses the Windows WinUSB driver")
        setupapi = ctypes.WinDLL("setupapi", use_last_error=True)
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        self.winusb = ctypes.WinDLL("winusb", use_last_error=True)
        guid = GUID.from_buffer_copy(uuid.UUID(DEVICE_INTERFACE_GUID).bytes_le)
        get_devs = win_call(setupapi, "SetupDiGetClassDevsW", ctypes.c_void_p,
                            [ctypes.POINTER(GUID), wintypes.LPCWSTR,
                             wintypes.HWND, wintypes.DWORD])
        enum_interface = win_call(setupapi, "SetupDiEnumDeviceInterfaces", wintypes.BOOL,
                                  [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(GUID),
                                   wintypes.DWORD, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)])
        get_detail = win_call(setupapi, "SetupDiGetDeviceInterfaceDetailW", wintypes.BOOL,
                              [ctypes.c_void_p, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA),
                               ctypes.c_void_p, wintypes.DWORD,
                               ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p])
        destroy = win_call(setupapi, "SetupDiDestroyDeviceInfoList", wintypes.BOOL,
                           [ctypes.c_void_p])
        devs = get_devs(ctypes.byref(guid), None, None, 0x12)  # PRESENT | DEVICEINTERFACE
        if devs == ctypes.c_void_p(-1).value:
            raise ctypes.WinError(ctypes.get_last_error())
        paths = []
        try:
            index = 0
            while True:
                interface = SP_DEVICE_INTERFACE_DATA()
                interface.cbSize = ctypes.sizeof(interface)
                if not enum_interface(devs, None, ctypes.byref(guid), index,
                                      ctypes.byref(interface)):
                    if ctypes.get_last_error() != 259:  # ERROR_NO_MORE_ITEMS
                        raise ctypes.WinError(ctypes.get_last_error())
                    break
                required = wintypes.DWORD()
                get_detail(devs, ctypes.byref(interface), None, 0,
                           ctypes.byref(required), None)
                detail = ctypes.create_string_buffer(required.value)
                ctypes.cast(detail, ctypes.POINTER(wintypes.DWORD))[0] = (
                    8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 6)
                if not get_detail(devs, ctypes.byref(interface), detail,
                                  required.value, ctypes.byref(required), None):
                    raise ctypes.WinError(ctypes.get_last_error())
                paths.append(ctypes.wstring_at(ctypes.addressof(detail) + 4))
                index += 1
        finally:
            destroy(devs)
        if len(paths) != 1:
            raise RuntimeError(f"Expected one Tab5 WinUSB interface, found {len(paths)}")
        create_file = win_call(kernel32, "CreateFileW", ctypes.c_void_p,
                               [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                                ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                                ctypes.c_void_p])
        self.close_handle = win_call(kernel32, "CloseHandle", wintypes.BOOL,
                                     [ctypes.c_void_p])
        self.file = create_file(paths[0], 0xC0000000, 3, None, 3,
                                0x40000080, None)  # FILE_FLAG_OVERLAPPED | NORMAL
        if self.file == ctypes.c_void_p(-1).value:
            raise ctypes.WinError(ctypes.get_last_error())
        self.interface = ctypes.c_void_p()
        initialize = win_call(self.winusb, "WinUsb_Initialize", wintypes.BOOL,
                              [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)])
        if not initialize(self.file, ctypes.byref(self.interface)):
            error = ctypes.get_last_error()
            self.close_handle(self.file)
            raise ctypes.WinError(error)
        self.free = win_call(self.winusb, "WinUsb_Free", wintypes.BOOL,
                             [ctypes.c_void_p])
        self.read_pipe = win_call(self.winusb, "WinUsb_ReadPipe", wintypes.BOOL,
                                  [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p,
                                   wintypes.ULONG, ctypes.POINTER(wintypes.ULONG),
                                   ctypes.c_void_p])
        self.write_pipe = win_call(self.winusb, "WinUsb_WritePipe", wintypes.BOOL,
                                   [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p,
                                    wintypes.ULONG, ctypes.POINTER(wintypes.ULONG),
                                    ctypes.c_void_p])
        set_policy = win_call(self.winusb, "WinUsb_SetPipePolicy", wintypes.BOOL,
                              [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_ulong,
                               wintypes.ULONG, ctypes.c_void_p])
        timeout = wintypes.ULONG(timeout_ms)
        for endpoint in (EP_IN, EP_OUT):
            if not set_policy(self.interface, endpoint, 3, ctypes.sizeof(timeout),
                              ctypes.byref(timeout)):
                raise ctypes.WinError(ctypes.get_last_error())
        self.sequence = 0
        self.pending = bytearray()

    def close(self):
        self.free(self.interface)
        self.close_handle(self.file)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _read_some(self):
        buffer = ctypes.create_string_buffer(4096)
        transferred = wintypes.ULONG()
        if not self.read_pipe(self.interface, EP_IN, buffer, len(buffer),
                              ctypes.byref(transferred), None):
            raise ctypes.WinError(ctypes.get_last_error())
        self.pending.extend(buffer.raw[:transferred.value])

    def command(self, command, payload=b"", allow_no_update=False):
        if len(payload) > 1024:
            raise ValueError("Payload exceeds 1024 bytes")
        self.sequence += 1
        request = HEADER.pack(MAGIC, VERSION, command, len(payload), self.sequence) + payload
        data = ctypes.create_string_buffer(request)
        transferred = wintypes.ULONG()
        if not self.write_pipe(self.interface, EP_OUT, data, len(request),
                               ctypes.byref(transferred), None) or transferred.value != len(request):
            raise ctypes.WinError(ctypes.get_last_error())
        while len(self.pending) < HEADER.size:
            self._read_some()
        magic, version, reply_cmd, length, sequence = HEADER.unpack_from(self.pending)
        if (magic, version, reply_cmd, sequence) != (
                MAGIC, VERSION, command | 0x80, self.sequence) or length > 1024:
            raise RuntimeError("Unexpected USB response header")
        while len(self.pending) < HEADER.size + length:
            self._read_some()
        reply = bytes(self.pending[HEADER.size:HEADER.size + length])
        del self.pending[:HEADER.size + length]
        if not reply:
            raise RuntimeError("Empty USB response")
        if reply[0] == 6 and allow_no_update:
            return None
        if reply[0]:
            raise RuntimeError(f"Device rejected command: {STATUS_TEXT.get(reply[0], reply[0])}")
        return reply[1:]

    def touch_raw(self, cursor):
        return self.command(CMD_TOUCH_RAW, struct.pack("<I", cursor),
                            allow_no_update=True)

    def matrix_control(self, enabled):
        self.command(CMD_MATRIX_CONTROL, bytes((int(enabled),)))

    def matrix_info(self):
        return self.command(CMD_MATRIX_INFO)

    def matrix_packet(self, sequence, index):
        return self.command(CMD_MATRIX_PACKET,
                            struct.pack("<IB", sequence, index),
                            allow_no_update=True)

    def matrix_profile(self, sequence):
        return self.command(CMD_MATRIX_PROFILE,
                            struct.pack("<I", sequence),
                            allow_no_update=True)

    def stats(self):
        payload = self.command(CMD_STATS)
        if len(payload) < 28:
            raise RuntimeError("Truncated device statistics")
        values = struct.unpack_from("<7I", payload)
        if len(payload) >= 36:
            values += struct.unpack_from("<2I", payload, 28)
        if len(payload) >= 41:
            values += tuple(payload[36:41])
        return values


def print_status(device):
    info = device.command(CMD_INFO)
    protocol, mode, updating, ready, subtype, slot_size = struct.unpack("<BBBBBI", info[:9])
    stats = device.stats()
    print(f"Protocol {protocol}, HID mode {mode} (3=PTP), OTA slot {subtype:#04x}")
    print(f"Update active={bool(updating)}, ready={bool(ready)}, slot size={slot_size:,} B")
    print(f"Uptime={stats[0]} ms, I2C={stats[1]:,} Hz, reads={stats[2]}, "
          f"frames={stats[3]}, errors={stats[4]}")
    print(f"I2C last={stats[5]} us, max={stats[6]} us")
    if len(stats) >= 9:
        print(f"IC sensing={stats[7]} Hz, counter={stats[8]}")
    if len(stats) >= 14:
        names = ("Normal", "Init", "Error", "SmartWakeup", "Idle",
                 "PowerDown", "Pre-SmartWakeup", "Proximity", "TRGT Proximity")
        state = stats[9] & 0x0f
        state_name = names[state] if state < len(names) else "reserved"
        print(f"IC status={stats[9]:#04x} ({state_name}), control={stats[10]:#04x}, "
              f"misc_info={stats[11]:#04x}, misc_control={stats[12]:#04x}, "
              f"valid={stats[13]:#04x}")
    if len(info) >= 24:
        boot, ota0, ota1, reset, set_count, reset_count, last_id, last_type, last_value = (
            struct.unpack_from("<BBBBIIBBB", info, 9))
        print(f"Boot slot={boot:#04x}, OTA states={ota0}/{ota1}, reset reason={reset}")
        print(f"HID SetFeature count={set_count}, USB reset count={reset_count}, "
              f"last report={last_id}/{last_type}/{last_value}")
    if len(info) >= 29:
        get_count, last_get = struct.unpack_from("<IB", info, 24)
        print(f"HID GetFeature count={get_count}, last report={last_get}")
    if len(info) >= 30:
        print(f"OTA boot stage={info[29]} (1=app_main, 10-23=display steps, "
              "2=display ready, 3=USB ready, 4=confirmed)")
    if len(info) >= 31:
        print(f"Touch controller={['unknown', 'GT911', 'ST712x'][info[30]] if info[30] < 3 else info[30]}")
        if info[30] == 2:
            raw = device.touch_raw(0xffffffff)
            if raw is not None:
                from touch_raw import decode
                firmware = decode(raw).firmware
                variant = {1: "ST7121", 3: "ST7123"}.get(firmware, "unknown")
                print(f"Touch firmware version={firmware}, Tab5 display variant={variant}")


def update(device, path):
    image = pathlib.Path(path).read_bytes()
    digest = hashlib.sha256(image).digest()
    device.command(CMD_OTA_BEGIN, struct.pack("<I", len(image)) + digest)
    try:
        for offset in range(0, len(image), 512):
            block = image[offset:offset + 512]
            device.command(CMD_OTA_DATA, struct.pack("<I", offset) + block)
            if offset == 0 or (offset + len(block)) // 32768 != offset // 32768:
                print(f"{offset + len(block):,}/{len(image):,} B", flush=True)
        device.command(CMD_OTA_END)
    except Exception:
        try:
            device.command(CMD_OTA_ABORT)
        finally:
            raise
    print("Image verified and selected for next boot")
    device.command(CMD_REBOOT)


def capture_trace(device, seconds, output):
    def read_entry(cursor):
        try:
            payload = device.command(CMD_TRACE, struct.pack("<I", cursor))
        except RuntimeError as exc:
            if "no update" in str(exc):
                return None
            raise
        sequence, ms = struct.unpack_from("<II", payload)
        count = payload[8]
        id0, x0, y0 = struct.unpack_from("<Bhh", payload, 9)
        id1, x1, y1 = struct.unpack_from("<Bhh", payload, 14)
        dx, dy, events, buttons, backend, raw_ids = struct.unpack_from("<hhBBBB", payload, 19)
        raw0 = raw_ids & 15 if raw_ids != 0xff else -1
        raw1 = raw_ids >> 4 if raw_ids != 0xff else -1
        return (sequence, ms, count, id0, x0, y0, id1, x1, y1, dx, dy,
                events, buttons, backend, raw0, raw1)

    device.command(CMD_TRACE_RAW, b"\x01")
    try:
        first = read_entry(0xffffffff)
        if first is None:
            raise RuntimeError("No touch samples available")
        cursor = first[0] + 1
        rows = []
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            entry = read_entry(cursor)
            if entry is None:
                time.sleep(0.005)
                continue
            rows.append(entry)
            cursor = entry[0] + 1
    finally:
        device.command(CMD_TRACE_RAW, b"\x00")
    with open(output, "w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(("seq", "time_ms", "count", "id0", "x0", "y0",
                         "id1", "x1", "y1", "dx", "dy", "events", "buttons",
                         "fast_backend", "raw_id0", "raw_id1"))
        writer.writerows(rows)
    active = sum(row[2] > 0 for row in rows)
    backend = "ST712x fast" if first[13] else "BSP"
    print(f"Captured {len(rows)} frames ({active} with touch), backend={backend}, saved {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("status")
    command_update = sub.add_parser("update")
    command_update.add_argument("image")
    sub.add_parser("reboot")
    sub.add_parser("abort")
    mode_command = sub.add_parser("mode", help="Diagnostic override of HID input mode")
    mode_command.add_argument("value", type=int, choices=(0, 3))
    trace_command = sub.add_parser("trace", help="Capture touch samples and mouse events to CSV")
    trace_command.add_argument("--seconds", type=float, default=15)
    trace_command.add_argument("--output", default="touch_trace.csv")
    args = parser.parse_args()
    with WinUSB() as device:
        if args.command == "status":
            print_status(device)
        elif args.command == "update":
            update(device, args.image)
        elif args.command == "reboot":
            device.command(CMD_REBOOT)
        elif args.command == "mode":
            device.command(CMD_SET_MODE, bytes((args.value,)))
        elif args.command == "trace":
            capture_trace(device, args.seconds, args.output)
        else:
            device.command(CMD_OTA_ABORT)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as exc:
        print(f"Tab5 USB: {exc}", file=sys.stderr)
        sys.exit(1)
