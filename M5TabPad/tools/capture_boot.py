"""Capture the brief USB Serial/JTAG boot log during an OTA reboot."""

import time

import serial
from serial.tools import list_ports


def main():
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        if any(port.device.upper() == "COM207" for port in list_ports.comports()):
            try:
                port = serial.serial_for_url("COM207", baudrate=115200, timeout=0.2,
                                             do_not_open=True)
                port.rts = False
                port.dtr = False
                port.open()
            except serial.SerialException:
                time.sleep(0.1)
                continue
            print("COM207 opened", flush=True)
            try:
                until = time.monotonic() + 30
                while time.monotonic() < until:
                    data = port.read(4096)
                    if data:
                        print(data.decode("utf-8", "replace"), end="", flush=True)
            except serial.SerialException as exc:
                print(f"COM207 detached: {exc}", flush=True)
            finally:
                port.close()
            return
        time.sleep(0.1)
    print("COM207 did not appear", flush=True)


if __name__ == "__main__":
    main()
