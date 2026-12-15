#!/usr/bin/env python3
"""Zero-dependency Windows/Linux host controller for nuwa USB CDC-ACM debug (VID 1209, PID 316D).

Usage:
  python scripts/nuwa-usb-ctl.py find
  python scripts/nuwa-usb-ctl.py ping [--port COMx]
  python scripts/nuwa-usb-ctl.py status [--port COMx] [--seconds 3]
  python scripts/nuwa-usb-ctl.py logs [--port COMx] [--seconds 30] [--out log.txt]
  python scripts/nuwa-usb-ctl.py reboot-fastboot [--port COMx]
  python scripts/nuwa-usb-ctl.py reboot [--port COMx]
"""
import argparse
import ctypes
from ctypes import wintypes
import os
import re
import subprocess
import sys
import time


def find_nuwa_port():
    if os.name == "nt":
        ps = (
            "Get-CimInstance Win32_PnPEntity | "
            "Where-Object { $_.PNPDeviceID -match 'VID_1209&PID_316D' -and $_.Name -match 'COM\\d+' } | "
            "Select-Object -ExpandProperty Name"
        )
        out = subprocess.check_output(["powershell", "-NoProfile", "-Command", ps], text=True, stderr=subprocess.DEVNULL)
        m = re.search(r"(COM\d+)", out)
        return m.group(1) if m else None
    for p in sorted(os.listdir("/dev")):
        if p.startswith("ttyACM"):
            return f"/dev/{p}"
    return None


class WinSerial:
    def __init__(self, port, timeout_ms=200):
        k32 = ctypes.windll.kernel32
        self.k32 = k32
        path = f"\\\\.\\{port}"
        GENERIC_READ = 0x80000000
        GENERIC_WRITE = 0x40000000
        OPEN_EXISTING = 3
        INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
        k32.CreateFileW.restype = wintypes.HANDLE
        h = k32.CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None)
        if h == INVALID_HANDLE_VALUE or h == 0:
            raise OSError(f"Failed to open {port} (err={ctypes.GetLastError()})")
        self.h = h

        class COMMTIMEOUTS(ctypes.Structure):
            _fields_ = [
                ("ReadIntervalTimeout", wintypes.DWORD),
                ("ReadTotalTimeoutMultiplier", wintypes.DWORD),
                ("ReadTotalTimeoutConstant", wintypes.DWORD),
                ("WriteTotalTimeoutMultiplier", wintypes.DWORD),
                ("WriteTotalTimeoutConstant", wintypes.DWORD),
            ]

        tmo = COMMTIMEOUTS(50, 0, timeout_ms, 0, 1000)
        k32.SetCommTimeouts(h, ctypes.byref(tmo))
        # Assert DTR (SETDTR = 5) + RTS (SETRTS = 3) so device streams logs
        k32.EscapeCommFunction(h, 5)
        k32.EscapeCommFunction(h, 3)

    def write(self, data: bytes):
        written = wintypes.DWORD(0)
        ok = self.k32.WriteFile(self.h, data, len(data), ctypes.byref(written), None)
        if not ok:
            raise OSError(f"WriteFile failed (err={ctypes.GetLastError()})")
        return written.value

    def read(self, n=4096) -> bytes:
        buf = ctypes.create_string_buffer(n)
        got = wintypes.DWORD(0)
        ok = self.k32.ReadFile(self.h, buf, n, ctypes.byref(got), None)
        if not ok:
            return b""
        return buf.raw[: got.value]

    def close(self):
        if getattr(self, "h", None):
            self.k32.CloseHandle(self.h)
            self.h = None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["find", "ping", "status", "logs", "reboot-fastboot", "reboot"])
    ap.add_argument("--port", default=None)
    ap.add_argument("--seconds", type=float, default=3.0)
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    port = args.port or find_nuwa_port()
    if args.cmd == "find":
        if port:
            print(port)
            return 0
        print("NOT_FOUND", file=sys.stderr)
        return 1

    if not port:
        print("ERROR: nuwa USB Debug (VID 1209, PID 316D) not found", file=sys.stderr)
        return 1

    ser = WinSerial(port)
    try:
        if args.cmd in ("ping", "status", "reboot-fastboot", "reboot"):
            ser.write((args.cmd + "\n").encode("ascii"))
        deadline = time.time() + (1.5 if args.cmd in ("reboot-fastboot", "reboot") else args.seconds)
        chunks = []
        while time.time() < deadline:
            data = ser.read(4096)
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
                chunks.append(data)
                if args.cmd == "ping" and b"pong" in b"".join(chunks):
                    break
                if args.cmd == "status" and b"=== END STATUS ===" in b"".join(chunks):
                    break
                if args.cmd in ("reboot-fastboot", "reboot") and b"OK " in b"".join(chunks):
                    break
            else:
                time.sleep(0.05)
        if args.out:
            with open(args.out, "wb") as f:
                f.write(b"".join(chunks))
    finally:
        ser.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
