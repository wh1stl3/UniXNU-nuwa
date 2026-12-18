#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Version-locked iOS 16.7.16 (20H392) bluetoothd patcher and 4K-signer for nuwa.

Inspired by pubglite55/UniXNU-nuwa scripts/native_ios18_bt.py (BSD-2-Clause-Patent).
Patches the original arm64 20H392 bluetoothd for QCA WCN7850 type-0 H4 routing,
optional HCI command tolerance, and volatile root keys without touching any Apple
binaries in git. Re-signs with 4 KiB pages on macos-vm preserving original Apple
entitlements, packs sbin/bluetoothd into kernel.macho.gpuaddon, and appends its
SHA-256 CDHash to kernel.macho.trustcache.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import platform
import posixpath
import shutil
import struct
import subprocess
import tempfile
import uuid
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "out" / "gpu-ios16-20261214"
TRUST_SCRIPT = ROOT.parent.parent / "UniXNU" / "scripts" / "trust-append-module.py"
DEFAULT_INPUT = Path(
    "/mnt/c/Users/Administrator/.gemini/antigravity/brain/"
    "9f15cb85-3c32-4a10-8513-9081278bfc2a/scratch/bluetoothd-20h392"
)

ORIGINAL_SHA256 = "8b7c0a0bea51544db82269d7f2775ab7996b8740927283428c4753e032df3a8f"
ORIGINAL_UUID = "AA9424E8-0648-34E2-B3CF-E6C793B9D471"
ORIGINAL_BYTES = 8948576
BASE = 0x100000000
CAVE = 0x100003000
CAVE_END = 0x100006000

ROOT_KEY_READS = (
    0x1005950BC, 0x100595178, 0x100595234,
    0x100595288, 0x100595320, 0x10059562C,
)
ROOT_KEY_WRITES = (
    0x100595124, 0x1005951DC, 0x100595360, 0x100595444,
    0x100595488, 0x100595534, 0x1005955C0, 0x1005956A4,
)


def relative(pc: int, target: int, bits: int) -> int:
    delta = target - pc
    if delta % 4 or not -(1 << (bits + 1)) <= delta < (1 << (bits + 1)):
        raise ValueError(f"branch out of range: {pc:#x} -> {target:#x}")
    return (delta // 4) & ((1 << bits) - 1)


def branch(pc: int, target: int, link: bool = False) -> int:
    return (0x94000000 if link else 0x14000000) | relative(pc, target, 26)


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b + (b"\x00" * (8 - rem) if rem else b"")


def extract_cdhash_sha256_20(macho: bytes) -> bytes:
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IIIIIIII", macho, 0)
    assert magic == 0xFEEDFACF, f"not arm64 Mach-O: {magic:#x}"
    off = 32
    cs_off = cs_size = 0
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", macho, off)
        if cmd == 0x1D:
            cs_off, cs_size = struct.unpack_from("<II", macho, off + 8)
            break
        off += cmdsize
    assert cs_off and cs_size, "missing LC_CODE_SIGNATURE"
    sb = macho[cs_off : cs_off + cs_size]
    sb_magic, _, count = struct.unpack_from(">III", sb, 0)
    assert sb_magic == 0xFADE0CC0
    for i in range(count):
        btype, boff = struct.unpack_from(">II", sb, 12 + i * 8)
        if btype == 0:
            cd_magic, cd_len = struct.unpack_from(">II", sb, boff)
            assert cd_magic == 0xFADE0C02
            return hashlib.sha256(sb[boff : boff + cd_len]).digest()[:20]
    raise RuntimeError("no CodeDirectory in LC_CODE_SIGNATURE")


def update_gpuaddon(addon_path: Path, rel_name: str, mode: int, new_body: bytes) -> None:
    data = addon_path.read_bytes()
    magic, count, _, total = struct.unpack_from("<8sIIQ", data, 0)
    assert magic == b"NGPUADD2" and total == len(data)
    files = []
    at = 24
    replaced = False
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        assert len(body) == fsize
        at += (packed + 7) & ~7
        if name == rel_name:
            print(f"Replacing gpuaddon entry: {name} (old {fsize} B -> new {len(new_body)} B)")
            files.append((name, mode, new_body))
            replaced = True
        else:
            files.append((name, fmode, body))
    if not replaced:
        print(f"Adding gpuaddon entry: {rel_name} ({len(new_body)} B)")
        files.append((rel_name, mode, new_body))
    body_out = bytearray()
    for name, fmode, body in files:
        nb = name.encode() + b"\x00"
        comp = zlib.compress(body, 9)
        body_out += struct.pack("<IIQQ", len(nb), fmode, len(body), len(comp))
        body_out += pad8(nb)
        body_out += pad8(comp)
    out = struct.pack("<8sIIQ", b"NGPUADD2", len(files), 0, 24 + len(body_out)) + bytes(body_out)
    tmp = addon_path.with_suffix(".gpuaddon.tmp")
    tmp.write_bytes(out)
    tmp.replace(addon_path)


class Patcher:
    def __init__(self, raw: bytes) -> None:
        if len(raw) != ORIGINAL_BYTES or hashlib.sha256(raw).hexdigest() != ORIGINAL_SHA256:
            raise ValueError("bluetoothd SHA-256 or size mismatch (expected 20H392)")
        magic, cpu, subtype, kind, ncmds, scmds, _, _ = struct.unpack_from("<8I", raw, 0)
        if magic != 0xFEEDFACF or cpu != 0x100000C or subtype != 0 or kind != 2:
            raise ValueError(f"unexpected Mach-O header: cpu={cpu:#x} sub={subtype:#x} kind={kind}")
        at = 32
        img_uuid = None
        self.segments = []
        for _ in range(ncmds):
            cmd, sz = struct.unpack_from("<II", raw, at)
            if cmd == 0x19:
                name, va, _, off, fs = struct.unpack_from("<16sQQQQ", raw, at + 8)
                self.segments.append((name.rstrip(b"\0").decode(), va, off, fs))
            elif cmd == 0x1B:
                img_uuid = str(uuid.UUID(bytes=raw[at + 8 : at + 24])).upper()
            at += sz
        if img_uuid != ORIGINAL_UUID:
            raise ValueError(f"UUID mismatch: {img_uuid} != {ORIGINAL_UUID}")
        self.data = bytearray(raw)
        c0, c1 = self.off(CAVE), self.off(CAVE_END - 1) + 1
        if any(self.data[c0:c1]):
            raise ValueError("__TEXT cave 0x100003000..0x100006000 is not empty")
        self.cursor = CAVE

    def off(self, va: int) -> int:
        for _, sva, soff, sfs in self.segments:
            if sva <= va < sva + sfs:
                return soff + (va - sva)
        raise ValueError(f"unmapped VA {va:#x}")

    def word(self, va: int) -> int:
        return struct.unpack_from("<I", self.data, self.off(va))[0]

    def put(self, va: int, words: list[int], expected: list[int] | None = None) -> None:
        if expected is not None:
            actual = [self.word(va + 4 * i) for i in range(len(expected))]
            if actual != expected:
                raise ValueError(
                    f"mismatch at {va:#x}: got {[hex(x) for x in actual]}, expected {[hex(x) for x in expected]}"
                )
        for i, w in enumerate(words):
            struct.pack_into("<I", self.data, self.off(va + 4 * i), w)

    def emit(self, words: list) -> int:
        start = self.cursor
        if start + 4 * len(words) > CAVE_END:
            raise ValueError("cave exhausted")
        resolved = [w(start + 4 * i) if callable(w) else w for i, w in enumerate(words)]
        self.put(start, resolved)
        self.cursor += 4 * len(words)
        return start

    def apply_all(self) -> None:
        # 1. controller_type_zero at 0x1002831c0
        e1 = self.emit([
            0xB901B91F,                                    # str wzr, [x8, #440]
            0x52800014,                                    # mov w20, #0
            lambda pc: branch(pc, 0x1002831C4),
        ])
        self.put(0x1002831C0, [branch(0x1002831C0, e1)], [0xB941B914])

        # 2. registration at 0x100166c74
        e2 = self.emit([
            0x35000040,                                    # cbnz w0, +8
            lambda pc: branch(pc, 0x100166C80),
            0x51000409,                                    # sub w9, w0, #1
            lambda pc: branch(pc, 0x100166C78),
        ])
        self.put(0x100166C74, [branch(0x100166C74, e2)], [0x51000409])

        # 3. callbacks_0 at 0x100166a20
        e3 = self.emit([
            0x35000040,                                    # cbnz w0, +8
            lambda pc: branch(pc, 0x100166AC8),
            0x51000408,                                    # sub w8, w0, #1
            lambda pc: branch(pc, 0x100166A24),
        ])
        self.put(0x100166A20, [branch(0x100166A20, e3)], [0x51000408])

        # 4. callbacks_1 at 0x100166e68
        e4 = self.emit([
            0x35000048,                                    # cbnz w8, +8
            lambda pc: branch(pc, 0x100166EEC),
            0x51000509,                                    # sub w9, w8, #1
            lambda pc: branch(pc, 0x100166E6C),
        ])
        self.put(0x100166E68, [branch(0x100166E68, e4)], [0x51000509])

        # 5. hci_optional
        self.put(0x10010C688, [0xAA1F03E0], [0xAA1303E0])  # mov x0, xzr
        self.put(
            0x10010C6B8,
            [0x52800000, branch(0x10010C6BC, 0x10010C6F4)],
            [0x710B341F, 0x540001C1],
        )
        self.put(0x10010C774, [0xAA1F03E0], [0xAA1303E0])  # mov x0, xzr
        self.put(0x10010BB20, [branch(0x10010BB20, 0x1001C2220, link=True)], [0x9402D9D9])
        self.put(0x10010BBB4, [branch(0x10010BBB4, 0x1001C2220, link=True)], [0x9402D9B4])
        # Expose BluetoothRestart(reason) low byte as exit status for diagnostics
        self.put(0x100090770, [0x2A1403E0], [0x52800020])  # mov w0, w20

        # 5b. address_first: queue 0x2005 (LE_Set_Random_Address) before 0x200b/0x200c LE scan
        e_addr = self.emit([
            0xD100C3FF,                                    # sub sp, sp, #48
            0xA9027BFD,                                    # stp x29, x30, [sp, #32]
            0xF9000BF3,                                    # str x19, [sp, #16]
            0xAA0003F3,                                    # mov x19, x0
            lambda pc: branch(pc, 0x100192930, link=True), # bl GET_LE_ADDR(dst7)
            0x39400268,                                    # ldrb w8, [x19]
            0x340000C8,                                    # cbz w8, +24 (.done)
            0x91000668,                                    # add x8, x19, #1
            0xF90003E8,                                    # str x8, [sp]
            0xAA1F03E1,                                    # mov x1, xzr
            0x528014A0,                                    # mov w0, #165 (0xa5 = 0x2005)
            lambda pc: branch(pc, 0x10010CA98, link=True), # bl COMMAND_SUBMIT
            0xF9400BF3,                                    # ldr x19, [sp, #16]
            0xA9427BFD,                                    # ldp x29, x30, [sp, #32]
            0x9100C3FF,                                    # add sp, sp, #48
            0xD65F03C0,                                    # ret
        ])
        self.put(0x100199E0C, [branch(0x100199E0C, e_addr, link=True)], [0x97FFE2C9])
        self.put(0x10019A514, [branch(0x10019A514, e_addr, link=True)], [0x97FFE107])

        # 6. volatile_root_keys in readRootKeys
        for site in ROOT_KEY_READS:
            w = self.word(site)
            if (w & 0xFF00001F) != 0x54000001:
                raise ValueError(f"root key read b.ne mismatch at {site:#x}: {w:#x}")
            off = (w >> 5) & 0x7FFFF
            if off & (1 << 18):
                off -= 1 << 19
            self.put(site, [branch(site, site + (off << 2))], [w])
        for site in ROOT_KEY_WRITES:
            w = self.word(site)
            if (w & 0xFF00001F) != 0x34000000:
                raise ValueError(f"root key write cbz mismatch at {site:#x}: {w:#x}")
            off = (w >> 5) & 0x7FFFF
            if off & (1 << 18):
                off -= 1 << 19
            self.put(site, [branch(site, site + (off << 2))], [w])
        self.put(0x1005956CC, [0x52800013], [0x52801053])  # mov w19, #0


def resign_4k_on_macos(orig_path: Path, patched_path: Path, signed_out: Path, ssh_host: str) -> None:
    use_win_ssh = (os.name == "nt") or ("microsoft" in platform.release().lower() and shutil.which("ssh.exe"))
    ssh = "ssh.exe" if use_win_ssh else "ssh"
    scp = "scp.exe" if use_win_ssh else "scp"

    def to_scp(p: Path) -> str:
        s = str(p.resolve())
        if use_win_ssh and os.name != "nt" and s.startswith("/mnt/") and len(s) > 6:
            return f"{s[5].upper()}:{s[6:].replace('/', chr(92))}"
        return s

    rdir = f"/tmp/nuwa-bt-{os.getpid()}"
    r_orig = posixpath.join(rdir, "bluetoothd.orig")
    r_pat = posixpath.join(rdir, "bluetoothd.patched")
    r_ent = posixpath.join(rdir, "ent.plist")
    subprocess.check_call([ssh, "-o", "BatchMode=yes", ssh_host, f"mkdir -p {rdir}"])
    try:
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(orig_path), f"{ssh_host}:{r_orig}"])
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(patched_path), f"{ssh_host}:{r_pat}"])
        cmd = (
            f"codesign -d --entitlements :- {r_orig} 2>/dev/null | "
            f"python3 -c 'import sys; d=sys.stdin.buffer.read(); idx=d.find(b\"<?xml\"); idx=d.find(b\"<plist\") if idx<0 else idx; assert idx>=0; sys.stdout.buffer.write(d[idx:])' > {r_ent} && "
            f"codesign --force --sign - --pagesize 4096 --timestamp=none --entitlements {r_ent} {r_pat} && "
            f"codesign -v {r_pat}"
        )
        subprocess.check_call([ssh, "-o", "BatchMode=yes", ssh_host, cmd])
        subprocess.check_call([scp, "-o", "BatchMode=yes", f"{ssh_host}:{r_pat}", to_scp(signed_out)])
    finally:
        subprocess.run([ssh, "-o", "BatchMode=yes", ssh_host, f"rm -rf {rdir}"], check=False)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input", type=Path, default=DEFAULT_INPUT)
    ap.add_argument("--ssh-host", default="macos-vm")
    args = ap.parse_args()

    raw = args.input.read_bytes()
    patcher = Patcher(raw)
    patcher.apply_all()
    print(f"Patched 20H392 bluetoothd cleanly (cave used={patcher.cursor - CAVE} B)")

    with tempfile.TemporaryDirectory(dir="/mnt/c/Users/Administrator/AppData/Local/Temp" if Path("/mnt/c/Users/Administrator/AppData/Local/Temp").is_dir() else None) as td:
        tdir = Path(td)
        pat_file = tdir / "bluetoothd.patched"
        sig_file = tdir / "bluetoothd.signed"
        pat_file.write_bytes(bytes(patcher.data))
        resign_4k_on_macos(args.input, pat_file, sig_file, args.ssh_host)
        signed_bytes = sig_file.read_bytes()

    cdhash = extract_cdhash_sha256_20(signed_bytes)
    print(f"Signed 4K bluetoothd ({len(signed_bytes)} B), CDHash={cdhash.hex()}")

    addon_path = OUT_DIR / "kernel.macho.gpuaddon"
    trust_path = OUT_DIR / "kernel.macho.trustcache"
    update_gpuaddon(addon_path, "sbin/bluetoothd", 0o755, signed_bytes)

    trust_tmp = trust_path.with_suffix(".trustcache.tmp")
    subprocess.run(
        ["python3", str(TRUST_SCRIPT), str(trust_path), str(trust_tmp), cdhash.hex()],
        check=True,
    )
    trust_tmp.replace(trust_path)
    print(f"ADDON_SHA256={hashlib.sha256(addon_path.read_bytes()).hexdigest()}")
    print(f"TRUST_SHA256={hashlib.sha256(trust_path.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
