#!/usr/bin/env python3
"""Host-side automated test & telemetry tool for nuwa USB CDC-ACM (COM3).

Supports:
  tap <x> <y> [ms]
  swipe <x1> <y1> <x2> <y2> [ms]
  key <power|volup|voldown|home> [ms]
  snap [--mode preview|full] --out <file.png>
  ls <remote_path>
  cat <remote_path> [--offset N] [--len N]
  pull <remote_path> --out <local_file>
  klog [--bytes N] [--out <file>]
  crash
  trace [--duration SEC] --out <perfetto.json>
  cmd <raw_command>
  fastboot
"""
import argparse
import ctypes
import json
import os
import struct
import sys
import time
import zlib
from pathlib import Path

NUWA_BIN_MAGIC = b"NUWABIN1"
NUWA_BIN_HDR_FMT = "<8sIIIII"
NUWA_BIN_HDR_SIZE = struct.calcsize(NUWA_BIN_HDR_FMT)  # 28 bytes
TRACE_ENTRY_FMT = "<QHHBQ"[0:0]  # unused; exact struct below:
# struct nuwa_trace_entry { uint64_t ts_ticks; uint16_t cat; uint16_t op; uint32_t arg0; uint64_t arg1; }
TRACE_REC_FMT = "<QHHIQ"
TRACE_REC_SIZE = struct.calcsize(TRACE_REC_FMT)  # 24 bytes

CAT_NAMES = {
    1: "touch",
    2: "cpu_dvfs",
    3: "gpu",
    4: "dpu",
    5: "ufs",
    6: "crash",
}


class SerialPort:
    """Minimal cross-platform serial port (pyserial if available, else Win32 API / POSIX)."""

    def __init__(self, port: str, baud: int = 115200, timeout: float = 2.0):
        self.port = port
        self.timeout = timeout
        self._pyserial = None
        self._handle = None
        self._ps_proc = None
        if os.name != "nt" and port.upper().startswith("COM"):
            import subprocess
            ps_script = (
                f"$p=New-Object System.IO.Ports.SerialPort '{port}',{baud},'None',8,'One';"
                "$p.ReadBufferSize=4194304;$p.ReadTimeout=50;$p.WriteTimeout=2000;$p.DtrEnable=$true;$p.RtsEnable=$true;"
                "$p.Open();[Console]::Out.WriteLine('READY');[Console]::Out.Flush();"
                "$buf=New-Object byte[] 65536;"
                "while($null -ne ($line=[Console]::In.ReadLine())){"
                "if($line -eq 'Q'){break}"
                "elseif($line.StartsWith('W:')){$b=[Convert]::FromBase64String($line.Substring(2));$p.Write($b,0,$b.Length);[Console]::Out.WriteLine('OK');[Console]::Out.Flush()}"
                "elseif($line.StartsWith('R:')){$want=[int]$line.Substring(2);if($want -gt 65536){$want=65536};"
                "$avail=$p.BytesToRead;if($avail -gt 0){$toRead=[Math]::Min($avail,$want);$n=$p.Read($buf,0,$toRead);"
                "[Console]::Out.WriteLine('D:'+[Convert]::ToBase64String($buf,0,$n))}else{[Console]::Out.WriteLine('D:')};"
                "[Console]::Out.Flush()}"
                "}$p.Close()"
            )
            self._ps_proc = subprocess.Popen(
                ["powershell.exe", "-NoProfile", "-Command", ps_script],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                bufsize=1,
            )
            ready = self._ps_proc.stdout.readline().strip()
            if ready != "READY":
                err = self._ps_proc.stderr.read()
                self._ps_proc.kill()
                self._ps_proc = None
                raise OSError(f"Failed to open {port} via powershell.exe: ready={ready!r} err={err!r}")
            return
        try:
            import serial  # type: ignore

            self._pyserial = serial.Serial(port, baud, timeout=0.2, write_timeout=2.0)
            self._pyserial.dtr = True
            self._pyserial.rts = True
            return
        except Exception:
            pass

        if os.name == "nt":
            k32 = ctypes.windll.kernel32
            dev_path = f"\\\\.\\{port}" if not port.startswith("\\\\.\\") else port
            GENERIC_RW = 0xC0000000
            OPEN_EXISTING = 3
            h = k32.CreateFileW(dev_path, GENERIC_RW, 0, None, OPEN_EXISTING, 0, None)
            if h == ctypes.c_void_p(-1).value or h == -1:
                raise OSError(f"Failed to open {port} (err={ctypes.get_last_error()})")
            self._handle = h

            class COMMTIMEOUTS(ctypes.Structure):
                _fields_ = [
                    ("ReadIntervalTimeout", ctypes.c_uint32),
                    ("ReadTotalTimeoutMultiplier", ctypes.c_uint32),
                    ("ReadTotalTimeoutConstant", ctypes.c_uint32),
                    ("WriteTotalTimeoutMultiplier", ctypes.c_uint32),
                    ("WriteTotalTimeoutConstant", ctypes.c_uint32),
                ]

            to = COMMTIMEOUTS(50, 0, 200, 0, 2000)
            k32.SetCommTimeouts(h, ctypes.byref(to))
            # Assert DTR (SETDTR=5) & RTS (SETRTS=3)
            k32.EscapeCommFunction(h, 5)
            k32.EscapeCommFunction(h, 3)
        else:
            import termios

            fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            attrs = termios.tcgetattr(fd)
            attrs[0] = attrs[1] = attrs[3] = 0
            attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
            self._handle = fd

    def write(self, data: bytes) -> None:
        if self._ps_proc is not None:
            import base64
            assert self._ps_proc.stdin is not None and self._ps_proc.stdout is not None
            self._ps_proc.stdin.write("W:" + base64.b64encode(data).decode("ascii") + "\n")
            self._ps_proc.stdin.flush()
            resp = self._ps_proc.stdout.readline().strip()
            if resp != "OK":
                raise OSError(f"COM write failed: {resp!r}")
            return
        if self._pyserial is not None:
            self._pyserial.write(data)
            self._pyserial.flush()
            return
        if os.name == "nt":
            written = ctypes.c_uint32(0)
            ok = ctypes.windll.kernel32.WriteFile(
                self._handle, data, len(data), ctypes.byref(written), None
            )
            if not ok:
                raise OSError("WriteFile failed")
        else:
            os.write(self._handle, data)

    def read_some(self, n: int = 65536) -> bytes:
        if self._ps_proc is not None:
            import base64
            assert self._ps_proc.stdin is not None and self._ps_proc.stdout is not None
            self._ps_proc.stdin.write(f"R:{n}\n")
            self._ps_proc.stdin.flush()
            line = self._ps_proc.stdout.readline().strip()
            if line.startswith("D:"):
                b64 = line[2:]
                if not b64:
                    time.sleep(0.015)
                    return b""
                return base64.b64decode(b64)
            return b""
        if self._pyserial is not None:
            return self._pyserial.read(n)
        if os.name == "nt":
            buf = ctypes.create_string_buffer(n)
            got = ctypes.c_uint32(0)
            ok = ctypes.windll.kernel32.ReadFile(
                self._handle, buf, n, ctypes.byref(got), None
            )
            if not ok:
                return b""
            return buf.raw[: got.value]
        else:
            try:
                return os.read(self._handle, n)
            except BlockingIOError:
                time.sleep(0.02)
                return b""

    def close(self) -> None:
        if self._ps_proc is not None:
            try:
                if self._ps_proc.stdin is not None:
                    self._ps_proc.stdin.write("Q\n")
                    self._ps_proc.stdin.flush()
                self._ps_proc.wait(timeout=2.0)
            except Exception:
                self._ps_proc.kill()
            self._ps_proc = None
            return
        if self._pyserial is not None:
            self._pyserial.close()
        elif self._handle is not None:
            if os.name == "nt":
                ctypes.windll.kernel32.CloseHandle(self._handle)
            else:
                os.close(self._handle)
            self._handle = None


def write_png_rgb24(path: Path, width: int, height: int, rgb: bytes) -> None:
    """Pure-Python RGB24 PNG writer (no Pillow required)."""
    assert len(rgb) == width * height * 3
    stride = width * 3
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # Filter type 0 (None)
        raw.extend(rgb[y * stride : (y + 1) * stride])

    def chunk(tag: bytes, payload: bytes) -> bytes:
        c = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", c)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def drain_input(sp: SerialPort, dur: float = 0.25) -> bytes:
    end = time.monotonic() + dur
    out = bytearray()
    while time.monotonic() < end:
        c = sp.read_some(4096)
        if c:
            out.extend(c)
        else:
            time.sleep(0.02)
    return bytes(out)


def read_bin_frame(sp: SerialPort, timeout: float = 30.0):
    buf = bytearray()
    deadline = time.monotonic() + timeout
    hdr = None
    while time.monotonic() < deadline:
        chunk = sp.read_some(65536)
        if chunk:
            buf.extend(chunk)
        if hdr is None:
            idx = buf.find(NUWA_BIN_MAGIC)
            if idx != -1:
                if idx > 0:
                    del buf[:idx]
                if len(buf) >= NUWA_BIN_HDR_SIZE:
                    hdr = struct.unpack_from(NUWA_BIN_HDR_FMT, buf, 0)
                    del buf[:NUWA_BIN_HDR_SIZE]
        if hdr is not None:
            _, ftype, w, h, plen, expect_crc = hdr
            if len(buf) >= plen:
                payload = bytes(buf[:plen])
                got_crc = zlib.crc32(payload) & 0xFFFFFFFF
                if got_crc != expect_crc:
                    raise ValueError(f"CRC32 mismatch: got={got_crc:#010x} expect={expect_crc:#010x}")
                return ftype, w, h, payload
        if not chunk:
            time.sleep(0.01)
    raise TimeoutError(f"Timed out waiting for NUWABIN1 frame (buffered={len(buf)} bytes)")


def read_text_until(sp: SerialPort, end_marker: str, timeout: float = 15.0) -> str:
    buf = bytearray()
    deadline = time.monotonic() + timeout
    marker_b = end_marker.encode("ascii")
    while time.monotonic() < deadline:
        c = sp.read_some(4096)
        if c:
            buf.extend(c)
            if marker_b in buf:
                break
        else:
            time.sleep(0.02)
    return buf.decode("utf-8", errors="replace")


def trace_bin_to_perfetto_json(ns_per_1m_ticks: int, payload: bytes) -> dict:
    n = len(payload) // TRACE_REC_SIZE
    scale = (ns_per_1m_ticks / 1e6) / 1000.0 if ns_per_1m_ticks > 0 else (1e9 / 19200000.0) / 1000.0
    events = []
    t0 = None
    for i in range(n):
        ts_ticks, cat, op, arg0, arg1 = struct.unpack_from(TRACE_REC_FMT, payload, i * TRACE_REC_SIZE)
        if t0 is None:
            t0 = ts_ticks
        ts_us = (ts_ticks - t0) * scale
        cname = CAT_NAMES.get(cat, f"cat_{cat}")
        events.append(
            {
                "name": f"{cname}_op{op}",
                "cat": cname,
                "ph": "i",
                "s": "t",
                "ts": round(ts_us, 3),
                "pid": 1,
                "tid": cat,
                "args": {"arg0": arg0, "arg1": arg1, "ticks": ts_ticks},
            }
        )
    return {"traceEvents": events, "displayTimeUnit": "ms"}


def main() -> int:
    ap = argparse.ArgumentParser(description="nuwa COM3 autotest client")
    ap.add_argument("--port", default="COM3", help="Serial port (default: COM3)")
    sub = ap.add_subparsers(dest="subcmd", required=True)

    p_cmd = sub.add_parser("cmd")
    p_cmd.add_argument("text", nargs="+")

    p_tap = sub.add_parser("tap")
    p_tap.add_argument("x", type=int)
    p_tap.add_argument("y", type=int)
    p_tap.add_argument("ms", type=int, nargs="?", default=50)

    p_sw = sub.add_parser("swipe")
    p_sw.add_argument("x1", type=int)
    p_sw.add_argument("y1", type=int)
    p_sw.add_argument("x2", type=int)
    p_sw.add_argument("y2", type=int)
    p_sw.add_argument("ms", type=int, nargs="?", default=300)

    p_key = sub.add_parser("key")
    p_key.add_argument("name", choices=["power", "volup", "voldown", "home"])
    p_key.add_argument("ms", type=int, nargs="?", default=100)

    p_snap = sub.add_parser("snap")
    p_snap.add_argument("--mode", choices=["preview", "full"], default="preview")
    p_snap.add_argument("--out", required=True)

    p_ls = sub.add_parser("ls")
    p_ls.add_argument("path")

    p_cat = sub.add_parser("cat")
    p_cat.add_argument("path")
    p_cat.add_argument("--offset", type=int, default=0)
    p_cat.add_argument("--len", type=int, default=65536)

    p_pull = sub.add_parser("pull")
    p_pull.add_argument("path")
    p_pull.add_argument("--out", required=True)
    p_pull.add_argument("--len", type=int, default=65536)

    p_klog = sub.add_parser("klog")
    p_klog.add_argument("--bytes", type=int, default=16384)
    p_klog.add_argument("--out", default="")

    sub.add_parser("crash")

    p_tr = sub.add_parser("trace")
    p_tr.add_argument("--duration", type=float, default=2.0)
    p_tr.add_argument("--out", required=True)

    sub.add_parser("fastboot")

    args = ap.parse_args()
    sp = SerialPort(args.port)
    try:
        drain_input(sp, 0.2)
        if args.subcmd == "cmd":
            line = " ".join(args.text)
            sp.write((line + "\r\n").encode("ascii"))
            print(drain_input(sp, 1.0).decode("utf-8", errors="replace"), end="")
        elif args.subcmd == "tap":
            sp.write(f"tap {args.x} {args.y} {args.ms}\r\n".encode("ascii"))
            print(drain_input(sp, max(0.3, args.ms / 1000.0 + 0.2)).decode("utf-8", errors="replace"), end="")
        elif args.subcmd == "swipe":
            sp.write(f"swipe {args.x1} {args.y1} {args.x2} {args.y2} {args.ms}\r\n".encode("ascii"))
            print(drain_input(sp, max(0.4, args.ms / 1000.0 + 0.3)).decode("utf-8", errors="replace"), end="")
        elif args.subcmd == "key":
            sp.write(f"key {args.name} {args.ms}\r\n".encode("ascii"))
            print(drain_input(sp, max(0.3, args.ms / 1000.0 + 0.2)).decode("utf-8", errors="replace"), end="")
        elif args.subcmd == "snap":
            sp.write(f"snap {args.mode}\r\n".encode("ascii"))
            ftype, w, h, payload = read_bin_frame(sp, timeout=45.0 if args.mode == "full" else 15.0)
            if ftype != 1:
                raise ValueError(f"Unexpected frame type {ftype}")
            out_p = Path(args.out)
            write_png_rgb24(out_p, w, h, payload)
            print(f"OK snap {args.mode}: {w}x{h} ({len(payload)} B, CRC32 verified) -> {out_p}")
        elif args.subcmd == "ls":
            sp.write(f"ls {args.path}\r\n".encode("ascii"))
            print(read_text_until(sp, "=== LS END ===", timeout=10.0), end="")
        elif args.subcmd in ("cat", "pull"):
            off = getattr(args, "offset", 0)
            sp.write(f"cat {args.path} {off} {args.len}\r\n".encode("ascii"))
            txt = read_text_until(sp, "=== CAT END ===", timeout=15.0)
            b = txt.find("=== CAT BEGIN ===\r\n")
            e = txt.rfind("\r\n=== CAT END ===")
            body = txt[b + 19 : e] if (b != -1 and e != -1 and e >= b + 19) else txt
            if args.subcmd == "pull":
                out_p = Path(args.out)
                out_p.parent.mkdir(parents=True, exist_ok=True)
                out_p.write_text(body, encoding="utf-8", errors="replace")
                print(f"OK pull {args.path} ({len(body)} chars) -> {out_p}")
            else:
                print(body, end="")
        elif args.subcmd == "klog":
            sp.write(f"klog {args.bytes}\r\n".encode("ascii"))
            txt = read_text_until(sp, "=== KLOG END ===", timeout=15.0)
            if args.out:
                Path(args.out).write_text(txt, encoding="utf-8", errors="replace")
                print(f"OK klog ({len(txt)} chars) -> {args.out}")
            else:
                print(txt, end="")
        elif args.subcmd == "crash":
            sp.write(b"crash\r\n")
            print(drain_input(sp, 1.2).decode("utf-8", errors="replace"), end="")
        elif args.subcmd == "trace":
            sp.write(b"trace-start\r\n")
            drain_input(sp, 0.2)
            time.sleep(max(0.1, args.duration))
            sp.write(b"trace-stop\r\n")
            drain_input(sp, 0.2)
            sp.write(b"trace-dump\r\n")
            ftype, ns_1m, count, payload = read_bin_frame(sp, timeout=15.0)
            if ftype != 2:
                raise ValueError(f"Unexpected frame type {ftype}")
            pj = trace_bin_to_perfetto_json(ns_1m, payload)
            out_p = Path(args.out)
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_text(json.dumps(pj, indent=2), encoding="utf-8")
            print(f"OK trace: {len(pj['traceEvents'])} events (CRC32 verified) -> {out_p}")
        elif args.subcmd == "fastboot":
            sp.write(b"reboot-fastboot\r\n")
            print(drain_input(sp, 0.5).decode("utf-8", errors="replace"), end="")
    finally:
        sp.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
