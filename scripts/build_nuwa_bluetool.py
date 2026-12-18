#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build 4K-signed BlueTool in WSL (no macOS VM), pack sbin/BlueTool into
kernel.macho.gpuaddon, and append its SHA-256 CDHash to kernel.macho.trustcache."""
import hashlib
import plistlib
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BT_DIR = ROOT / "package" / "bluetooth"
OUT_DIR = ROOT / "out" / "gpu-ios16-20261214"
LLVM = Path("/opt/unixnu-linux/llvm/bin")
TRUST_SCRIPT = ROOT.parent.parent / "UniXNU" / "scripts" / "trust-append-module.py"

LIBSYSTEM_TBD = """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-ios ]
install-name: '/usr/lib/libSystem.B.dylib'
current-version: 1319.100.3
exports:
  - targets: [ arm64-ios ]
    symbols:
      - dyld_stub_binder
      - __NSConcreteGlobalBlock
      - __NSConcreteStackBlock
      - __Block_object_assign
      - __Block_object_dispose
      - ___error
      - _dispatch_main
      - _dispatch_queue_create
      - _strcmp
      - _sysctlbyname
      - _xpc_connection_create_mach_service
      - _xpc_connection_resume
      - _xpc_connection_send_message
      - _xpc_connection_set_event_handler
      - _xpc_connection_set_target_queue
      - _xpc_dictionary_create_reply
      - _xpc_dictionary_get_remote_connection
      - _xpc_dictionary_get_string
      - _xpc_dictionary_get_value
      - _xpc_dictionary_set_int64
      - _xpc_dictionary_set_string
      - _xpc_get_type
      - _xpc_release
      - __xpc_type_connection
      - __xpc_type_dictionary
...
"""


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
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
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


def main() -> None:
    with tempfile.TemporaryDirectory() as td:
        tdir = Path(td)
        sys_tbd = tdir / "libSystem.B.tbd"
        obj = tdir / "NuwaBlueTool.o"
        out_bin = tdir / "BlueTool"
        sys_tbd.write_text(LIBSYSTEM_TBD, encoding="utf-8")

        subprocess.run(
            [
                str(LLVM / "clang"),
                "-target", "arm64-apple-ios16.0",
                "-ffreestanding",
                "-fno-stack-protector",
                "-fblocks",
                "-O2",
                "-Wall", "-Wextra", "-Werror",
                "-c", str(BT_DIR / "NuwaBlueTool.c"),
                "-o", str(obj),
            ],
            check=True,
        )
        subprocess.run(
            [
                "/usr/bin/ld64.lld-14",
                "-arch", "arm64",
                "-platform_version", "ios", "16.0", "16.0",
                "-adhoc_codesign",
                "-o", str(out_bin),
                str(obj),
                str(sys_tbd),
            ],
            check=True,
        )
        macho = out_bin.read_bytes()
        cdhash = extract_cdhash_sha256_20(macho)
        print(f"Built BlueTool ({len(macho)} B), CDHash={cdhash.hex()}")

        addon_path = OUT_DIR / "kernel.macho.gpuaddon"
        trust_path = OUT_DIR / "kernel.macho.trustcache"
        update_gpuaddon(addon_path, "sbin/BlueTool", 0o755, macho)
        job = {
            "Label": "com.apple.BlueTool",
            "ProgramArguments": ["/usr/sbin/BlueTool", "-R"],
            "MachServices": {"com.apple.BlueTool": True},
            "UserName": "root",
            "POSIXSpawnType": "Interactive",
            "EnableTransactions": True,
            "EnablePressuredExit": False,
            "ThrottleInterval": 3,
        }
        update_gpuaddon(addon_path, "daemons/com.apple.BlueTool.plist", 0o644, plistlib.dumps(job))

        trust_tmp = trust_path.with_suffix(".trustcache.tmp")
        subprocess.run(
            [
                "python3", str(TRUST_SCRIPT),
                str(trust_path), str(trust_tmp),
                cdhash.hex(),
            ],
            check=True,
        )
        trust_tmp.replace(trust_path)
        print(f"ADDON_SHA256={hashlib.sha256(addon_path.read_bytes()).hexdigest()}")
        print(f"TRUST_SHA256={hashlib.sha256(trust_path.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
