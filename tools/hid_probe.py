"""Inspect or request the Tab5 HID input mode on Windows."""

import argparse
import ctypes
from ctypes import wintypes
import sys
import uuid

from tabpad_usb import GUID, SP_DEVICE_INTERFACE_DATA, win_call

HID_GUID = "4D1E55B2-F16F-11CF-88CB-001111000030"
CONFIG_COLLECTION = "vid_303a&pid_4026&mi_00&col02"
TOUCHPAD_COLLECTION = "vid_303a&pid_4026&mi_00&col01"


def config_path(collection=CONFIG_COLLECTION):
    setup = ctypes.WinDLL("setupapi", use_last_error=True)
    guid = GUID.from_buffer_copy(uuid.UUID(HID_GUID).bytes_le)
    get_devs = win_call(setup, "SetupDiGetClassDevsW", ctypes.c_void_p,
                        [ctypes.POINTER(GUID), wintypes.LPCWSTR, wintypes.HWND,
                         wintypes.DWORD])
    enum = win_call(setup, "SetupDiEnumDeviceInterfaces", wintypes.BOOL,
                    [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(GUID),
                     wintypes.DWORD, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA)])
    detail = win_call(setup, "SetupDiGetDeviceInterfaceDetailW", wintypes.BOOL,
                      [ctypes.c_void_p, ctypes.POINTER(SP_DEVICE_INTERFACE_DATA),
                       ctypes.c_void_p, wintypes.DWORD,
                       ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p])
    destroy = win_call(setup, "SetupDiDestroyDeviceInfoList", wintypes.BOOL,
                       [ctypes.c_void_p])
    devs = get_devs(ctypes.byref(guid), None, None, 0x12)
    if devs == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    found = []
    try:
        index = 0
        while True:
            item = SP_DEVICE_INTERFACE_DATA()
            item.cbSize = ctypes.sizeof(item)
            if not enum(devs, None, ctypes.byref(guid), index, ctypes.byref(item)):
                if ctypes.get_last_error() != 259:
                    raise ctypes.WinError(ctypes.get_last_error())
                break
            required = wintypes.DWORD()
            detail(devs, ctypes.byref(item), None, 0, ctypes.byref(required), None)
            data = ctypes.create_string_buffer(required.value)
            ctypes.cast(data, ctypes.POINTER(wintypes.DWORD))[0] = (
                8 if ctypes.sizeof(ctypes.c_void_p) == 8 else 6)
            if not detail(devs, ctypes.byref(item), data, required.value,
                          ctypes.byref(required), None):
                raise ctypes.WinError(ctypes.get_last_error())
            path = ctypes.wstring_at(ctypes.addressof(data) + 4)
            if collection in path.lower():
                found.append(path)
            index += 1
    finally:
        destroy(devs)
    if len(found) != 1:
        raise RuntimeError(f"Expected one Tab5 HID collection {collection}, found {len(found)}")
    return found[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--set-mode", type=int, choices=(0, 3))
    parser.add_argument("--cert", action="store_true", help="Read the 256-byte certification feature")
    args = parser.parse_args()
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    hid = ctypes.WinDLL("hid", use_last_error=True)
    create = win_call(kernel, "CreateFileW", ctypes.c_void_p,
                      [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                       ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD,
                       ctypes.c_void_p])
    close = win_call(kernel, "CloseHandle", wintypes.BOOL, [ctypes.c_void_p])
    get = win_call(hid, "HidD_GetFeature", wintypes.BOOL,
                   [ctypes.c_void_p, ctypes.c_void_p, wintypes.ULONG])
    set_feature = win_call(hid, "HidD_SetFeature", wintypes.BOOL,
                           [ctypes.c_void_p, ctypes.c_void_p, wintypes.ULONG])
    handle = create(config_path(TOUCHPAD_COLLECTION if args.cert else CONFIG_COLLECTION),
                    0xC0000000, 3, None, 3, 0x80, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if not args.cert:
            report = (ctypes.c_ubyte * 2)(4, 0)
            if get(handle, report, len(report)):
                print("Input mode before:", report[1])
            else:
                print("GetFeature failed:", ctypes.WinError(ctypes.get_last_error()))
        if args.cert:
            cert = (ctypes.c_ubyte * 257)()
            cert[0] = 3
            if get(handle, cert, len(cert)):
                print("Certification feature:", len(cert) - 1, "bytes,",
                      "nonzero:", sum(value != 0 for value in cert[1:]))
            else:
                print("Certification GetFeature failed:",
                      ctypes.WinError(ctypes.get_last_error()))
        if args.set_mode is not None:
            report[:] = (4, args.set_mode)
            if not set_feature(handle, report, len(report)):
                raise ctypes.WinError(ctypes.get_last_error())
            print("Requested input mode:", args.set_mode)
            report[:] = (4, 0)
            if get(handle, report, len(report)):
                print("Input mode after:", report[1])
    finally:
        close(handle)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as exc:
        print(f"Tab5 HID: {exc}", file=sys.stderr)
        sys.exit(1)
