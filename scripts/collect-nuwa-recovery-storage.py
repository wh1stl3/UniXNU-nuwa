#!/usr/bin/env python3
"""Bounded read-only nuwa recovery GPT and FDT collection via native adb."""
import argparse
import binascii
import datetime
import hashlib
import json
import pathlib
import re
import struct
import subprocess

BLOCK = 4096
MAX_ENTRIES = 1024 * 1024
MAX_FDT = 1024 * 1024
SECTORS = dict(zip(("sda", "sdb", "sdc", "sdd", "sde", "sdf"),
                   (494804992, 40960, 40960, 65536, 4710400, 65536)))
DISKS = tuple(SECTORS)
RUN = pathlib.Path(__file__).resolve().parents[1] / "out" / "20261126-recovery-readonly"


def crc(data):
    return binascii.crc32(data) & 0xffffffff


def geometry(sectors, block):
    if block != BLOCK or sectors < 64 or sectors % (BLOCK // 512):
        raise ValueError("invalid geometry")
    return sectors // (BLOCK // 512)


def header(raw, lbas, primary):
    if len(raw) != BLOCK or raw[:8] != b"EFI PART":
        raise ValueError("missing or truncated GPT header")
    rev, size, check, reserved = struct.unpack_from("<IIII", raw, 8)
    if rev != 0x10000 or not 92 <= size <= BLOCK or reserved:
        raise ValueError("invalid revision/header size/reserved")
    copy = bytearray(raw[:size])
    copy[16:20] = b"\0" * 4
    if crc(copy) != check:
        raise ValueError("header CRC mismatch")
    here, alt, first, last = struct.unpack_from("<QQQQ", raw, 24)
    entries, count, esize, ecrc = struct.unpack_from("<QIII", raw, 72)
    if (here, alt) != ((1, lbas - 1) if primary else (lbas - 1, 1)):
        raise ValueError("invalid header location or reciprocal pointer")
    if not (2 <= first <= last < lbas - 1):
        raise ValueError("invalid usable range")
    if not count or esize < 128 or esize % 128 or esize & (esize - 1):
        raise ValueError("invalid entry layout")
    nbytes = count * esize
    if nbytes > MAX_ENTRIES:
        raise ValueError("entry array too large")
    blocks = (nbytes + BLOCK - 1) // BLOCK
    if primary:
        if entries < 2 or entries + blocks > first:
            raise ValueError("primary entries outside metadata area")
    elif entries <= last or entries + blocks > lbas - 1:
        raise ValueError("backup entries outside metadata area")
    return dict(here=here, alt=alt, first=first, last=last, entries=entries,
                count=count, esize=esize, ecrc=ecrc, nbytes=nbytes,
                blocks=blocks, guid=raw[56:72].hex(), revision=rev, size=size)


def pair(a, b):
    for k in ("first", "last", "guid", "revision", "count", "esize", "ecrc"):
        if a[k] != b[k]:
            raise ValueError("header disagreement: " + k)


def entries(raw, h):
    if len(raw) != h["blocks"] * BLOCK:
        raise ValueError("truncated entry blocks")
    table = raw[:h["nbytes"]]
    if crc(table) != h["ecrc"]:
        raise ValueError("entry CRC mismatch")
    parts = []
    for index in range(h["count"]):
        e = table[index * h["esize"]:(index + 1) * h["esize"]]
        if e[:16] == bytes(16):
            continue
        first, last, attrs = struct.unpack_from("<QQQ", e, 32)
        if not h["first"] <= first <= last <= h["last"]:
            raise ValueError("partition outside usable range")
        name = e[56:128].decode("utf-16le", errors="strict").split("\0", 1)[0]
        parts.append(dict(index=index + 1, first=first, last=last, attrs=attrs, name=name))
    order = sorted(parts, key=lambda x: x["first"])
    for a, b in zip(order, order[1:]):
        if a["last"] >= b["first"]:
            raise ValueError("partition overlap")
    return parts


class TransportError(ValueError):
    pass


class Recovery:
    def __init__(self, client):
        with client.open("rb") as f:
            if f.read(4) != b"\x7fELF":
                raise ValueError("use a native Linux adb client, not adb.exe")
        self.adb = [str(client.resolve()), "-H", "127.0.0.1", "-P", "5037"]
        self.audit = []
        self.serial = self.recovery_serial()
        features = self.host("-s", self.serial, "features")
        if features.returncode or b"shell_v2" not in re.split(rb"[,\s]+", features.stdout):
            raise TransportError("shell_v2 not negotiated")
        rc, data, err = self.capture(r"printf 'a\r\nb\000'; printf diagnostic >&2; exit 23")
        if (rc, data, err) != (23, b"a\r\nb\0", b"diagnostic"):
            raise TransportError("binary/status/stderr probe failed: " + str(self.audit[-1]))
        self.identity()

    def recovery_serial(self):
        devices = self.host("devices", "-l")
        serials = re.findall(rb"^(\S+)[ \t]+recovery[ \t]+[^\r\n]*\bdevice:nuwa\b", devices.stdout, re.M)
        self.audit.append(dict(command="devices -l", rc=devices.returncode,
                               recovery_nuwa_matches=len(serials)))
        if devices.returncode or len(serials) != 1:
            raise TransportError("not exactly one nuwa recovery")
        return serials[0].decode("ascii")

    def host(self, *args):
        try:
            return subprocess.run([*self.adb, *args], capture_output=True, timeout=45)
        except subprocess.TimeoutExpired:
            # Don't expose argv: it contains the serial.
            raise TransportError("ADB timeout after 45 s") from None

    def capture(self, command):
        try:
            result = self.host("-s", self.serial, "shell", "-T", "-n", command)
        except TransportError:
            self.audit.append(dict(command=command, result="timeout"))
            raise
        stderr = result.stderr.decode("utf8", errors="replace").replace(self.serial, "[redacted]")
        self.audit.append(dict(command=command, rc=result.returncode, bytes=len(result.stdout),
                               stderr=stderr.strip()))
        return result.returncode, result.stdout, result.stderr

    def read(self, command, expected=None):
        rc, data, _ = self.capture(command)
        if rc or (expected is not None and len(data) != expected):
            raise TransportError(f"expected_bytes={expected}: {self.audit[-1]}")
        return data

    def identity(self):
        if (self.read("getprop ro.product.device").strip() != b"nuwa"
                or self.read("getprop ro.boot.hardware").strip() != b"qcom"
                or not re.search(rb"\buid=0\(", self.read("id"))):
            raise TransportError("identity/root verification failed")

    def disk_geometry(self, disk):
        if disk not in DISKS:
            raise ValueError("LU not allowed")
        node = "/dev/block/" + disk
        sysfs = "/sys/class/block/" + disk
        data = self.read(
            f"test -b {node} && test -r {node} && stat -c '%t:%T' {node} && "
            f"cat {sysfs}/dev {sysfs}/size {sysfs}/queue/logical_block_size")
        dev_node, dev_sysfs, sectors, block = data.splitlines()
        if (tuple(int(n, 16) for n in dev_node.split(b":")) !=
                tuple(int(n) for n in dev_sysfs.split(b":")) or int(sectors) != SECTORS[disk]):
            raise ValueError("block node or known capacity disagrees with sysfs")
        return geometry(int(sectors), int(block))


def read(recovery, disk, lba, count, lbas):
    if disk not in DISKS or lba < 1 or count < 1 or count > MAX_ENTRIES // BLOCK or lba + count > lbas:
        raise ValueError("read boundary rejected")
    return recovery.read(f"dd if=/dev/block/{disk} bs={BLOCK} skip={lba} count={count}",
                         expected=count * BLOCK)


def save(path, data):
    with path.open("xb") as f:
        f.write(data)
    return dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())


def fdt_header(raw):
    if len(raw) < 40:
        raise ValueError(f"truncated FDT header: {len(raw)} bytes")
    magic, size, so, stro, rsv, ver, compat, _, strs, ss = struct.unpack_from(">10I", raw)
    if not (magic == 0xd00dfeed and size == len(raw) <= MAX_FDT and ver == 17 and compat <= ver
            and 40 <= rsv < so <= so + ss <= stro <= stro + strs <= size):
        raise ValueError(f"FDT header rejected: magic={magic:#x} totalsize={size} bytes={len(raw)}")
    return dict(magic=f"{magic:#x}", totalsize=size, version=ver, structure_offset=so,
                structure_size=ss, strings_offset=stro, strings_size=strs)


def collect(recovery, out):
    report = {disk: {"status": "deferred", "files": {}} for disk in DISKS}
    fdt = {"status": "deferred"}
    stopped = None
    for disk in DISKS:
        result = report[disk]
        result["status"] = "unavailable"
        try:
            def keep(suffix, data):
                result["files"][suffix] = save(out / f"{disk}-{suffix}.bin", data)

            lbas = recovery.disk_geometry(disk)
            result.update(sectors512=SECTORS[disk], block=BLOCK, lbas=lbas, headers={})
            heads = {}
            for side, lba in (("primary", 1), ("backup", lbas - 1)):
                raw = read(recovery, disk, lba, 1, lbas)
                try:
                    heads[side] = header(raw, lbas, side == "primary")
                except ValueError as e:
                    result["headers"][side] = str(e)
                else:
                    result["headers"][side] = "valid"
                    keep(side + "-header", raw)
            if len(heads) != 2:
                raise ValueError("both valid headers required; entry reads skipped")
            ph, bh = heads["primary"], heads["backup"]
            pair(ph, bh)
            pe = read(recovery, disk, ph["entries"], ph["blocks"], lbas)
            pp = entries(pe, ph)
            keep("primary-entries", pe)
            be = read(recovery, disk, bh["entries"], bh["blocks"], lbas)
            bp = entries(be, bh)
            keep("backup-entries", be)
            if pe[:ph["nbytes"]] != be[:bh["nbytes"]] or pp != bp:
                raise ValueError("primary and backup arrays differ")
            result.update(status="captured", header_crc="ok/ok", entries_crc="ok/ok",
                          reciprocity="ok", arrays="identical", overlap="none", partitions=pp)
        except (TransportError, OSError) as e:
            result["error"] = str(e)
            stopped = str(e)
            break
        except ValueError as e:
            result["error"] = str(e)

    if stopped is None:
        try:
            data = recovery.read(f"head -c {MAX_FDT + 1} /sys/firmware/fdt")
            info = fdt_header(data)
            digest = hashlib.sha256(data).hexdigest()
            if data == (RUN / "recovery" / "fdt.bin").read_bytes():
                source = "recovery/fdt.bin"
            else:
                save(out / "fdt.bin", data)
                source = "recovery/gpt-v2/fdt.bin"
            fdt.update(status="captured", file=source, bytes=len(data), sha256=digest, **info)
            recovery.identity()
            if recovery.recovery_serial() != recovery.serial:
                raise TransportError("initial recovery device no longer listed")
        except (ValueError, OSError) as e:
            fdt.setdefault("error", str(e))
            if fdt["status"] != "captured":
                fdt["status"] = "unavailable"
            stopped = str(e)
    return dict(gpt=report, fdt=fdt, stopped=stopped)


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--adb", required=True, type=pathlib.Path, help="native Linux client")
    args = args.parse_args()
    out = RUN / "recovery" / "gpt-v2"
    if out.exists():
        raise ValueError("collection output already exists; not repeating the run")
    recovery = Recovery(args.adb)
    out.mkdir(mode=0o700)
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    report = collect(recovery, out)
    report.update(utc_start=start, utc_end=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  commands=recovery.audit)
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
    print(json.dumps({d: {k: v for k, v in r.items() if k in ("status", "error", "headers", "lbas")}
                      for d, r in report["gpt"].items()}, indent=2))
    print("FDT:", report["fdt"])
    if report["stopped"]:
        raise SystemExit(report["stopped"])


if __name__ == "__main__":
    main()
