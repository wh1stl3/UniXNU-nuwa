#!/usr/bin/env python3
"""Build NuwaBacklightMode.dylib (iOS 27 CoreBrightness mode 3 -> 1 swizzle) on macos-vm,
inject LC_LOAD_DYLIB @loader_path/NuwaBacklightMode.dylib into NativeAdrenoMetal,
4 KiB-sign both binaries, append CDHashes to owner-trust.bundle, and repack gpuaddon.bin.

Preserves original runtime artifacts as *.orig-bk28 on first run (idempotent).
"""
from __future__ import annotations

import hashlib
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

DEVICE = pathlib.Path(__file__).resolve().parents[1]
UPSTREAM = DEVICE.parent.parent / "UniXNU-upstream"
RUNTIME = UPSTREAM / "out/nuwa/ios-27.0.1-24A446/nuwa_ios27/runtime"
ADDON = RUNTIME / "gpuaddon.bin"
TRUST = RUNTIME / "owner-trust.bundle"
ADDON_BAK = RUNTIME / "gpuaddon.bin.orig-bk28"
TRUST_BAK = RUNTIME / "owner-trust.bundle.orig-bk28"
SRC_M = DEVICE / "package/userspace/NuwaBacklightMode.m"
TRUST_HELPER = UPSTREAM / "scripts/trust-append-module.py"
DYLIB_REL = "addons/NativeAdrenoMetal.bundle/NuwaBacklightMode.dylib"
DYLIB_LOAD = "@loader_path/NuwaBacklightMode.dylib"
METAL_REL = "addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal"
SSH_HOST = "macos-vm"
REMOTE_DIR = "/tmp/nuwa-backlight-mode"


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b if rem == 0 else b + b"\x00" * (8 - rem)


def parse_ngpuadd2(data: bytes) -> list[tuple[str, int, bytes]]:
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
    if magic != b"NGPUADD2" or total != len(data):
        raise SystemExit(f"Invalid NGPUADD2 header: magic={magic!r} total={total} len={len(data)}")
    entries: list[tuple[str, int, bytes]] = []
    at = 24
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        if len(body) != fsize:
            raise SystemExit(f"Size mismatch for {name}: {len(body)} != {fsize}")
        at += (packed + 7) & ~7
        entries.append((name, fmode, body))
    return entries


def write_ngpuadd2(path: pathlib.Path, entries: list[tuple[str, int, bytes]]) -> None:
    body_out = bytearray()
    for name, fmode, body in entries:
        nb = name.encode() + b"\x00"
        comp = zlib.compress(body, 9)
        body_out += struct.pack("<IIQQ", len(nb), fmode, len(body), len(comp))
        body_out += pad8(nb)
        body_out += pad8(comp)
    out = struct.pack("<8sIIQ", b"NGPUADD2", len(entries), 0, 24 + len(body_out)) + bytes(body_out)
    tmp = path.with_suffix(".bin.tmp")
    tmp.write_bytes(out)
    tmp.replace(path)


def inject_lc_load_dylib(macho: bytes, install_name: str) -> bytes:
    buf = bytearray(macho)
    magic, cputype, cpusub, filetype, ncmds, sizeofcmds, flags, res = struct.unpack_from("<IIIIIIII", buf, 0)
    if magic != 0xFEEDFACF:
        raise SystemExit(f"Expected 64-bit Mach-O, got {hex(magic)}")

    # Idempotency check & locate first section offset + existing LC_CODE_SIGNATURE
    off = 32
    first_sect = len(buf)
    cs_off = None
    cs_size = 0
    for _ in range(ncmds):
        cmd, cmdsz = struct.unpack_from("<II", buf, off)
        if cmd == 0x19:  # LC_SEGMENT_64
            nsects = struct.unpack_from("<I", buf, off + 64)[0]
            for s in range(nsects):
                soff = struct.unpack_from("<I", buf, off + 72 + s * 80 + 48)[0]
                if soff and soff < first_sect:
                    first_sect = soff
        elif cmd == 0x0C:  # LC_LOAD_DYLIB
            str_off = struct.unpack_from("<I", buf, off + 8)[0]
            cur = buf[off + str_off : off + cmdsz].split(b"\x00", 1)[0].decode()
            if cur == install_name:
                print(f"LC_LOAD_DYLIB {install_name} already present")
                return bytes(buf)
        elif cmd == 0x1D:  # LC_CODE_SIGNATURE
            cs_off, cs_size = struct.unpack_from("<II", buf, off + 8)
        off += cmdsz

    name_bytes = install_name.encode("utf-8") + b"\x00"
    cmdsize = (24 + len(name_bytes) + 7) & ~7
    if 32 + sizeofcmds + cmdsize > first_sect:
        raise SystemExit(f"Insufficient Mach-O header padding: need {cmdsize}, have {first_sect - (32 + sizeofcmds)}")

    lc = bytearray(cmdsize)
    # cmd=LC_LOAD_DYLIB(0x0C), cmdsize, name_offset=24, timestamp=2, current_version=1.0.0, compat_version=1.0.0
    struct.pack_into("<IIIIII", lc, 0, 0x0C, cmdsize, 24, 2, 0x00010000, 0x00010000)
    lc[24 : 24 + len(name_bytes)] = name_bytes
    buf[32 + sizeofcmds : 32 + sizeofcmds + cmdsize] = lc
    struct.pack_into("<II", buf, 16, ncmds + 1, sizeofcmds + cmdsize)
    print(f"Injected LC_LOAD_DYLIB ({cmdsize} B) for {install_name} (pad left: {first_sect - (32 + sizeofcmds + cmdsize)} B)")
    return bytes(buf)


def parse_cdhash(codesign_output: str) -> str:
    for line in codesign_output.splitlines():
        if line.startswith("CDHash="):
            h = line.split("=", 1)[1].strip()
            if len(h) == 40:
                return h
    raise SystemExit(f"Failed to parse CDHash from:\n{codesign_output}")


def run_ssh(cmd: str) -> str:
    proc = subprocess.run(
        ["su", "-s", "/bin/bash", "wh1stl3", "-c", f"ssh -o BatchMode=yes {SSH_HOST} {cmd!r}"],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise SystemExit(f"SSH failed ({proc.returncode}):\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}")
    return proc.stdout + proc.stderr


def run_scp_to(local: pathlib.Path, remote: str) -> None:
    subprocess.run(
        ["su", "-s", "/bin/bash", "wh1stl3", "-c", f"scp -q {local} {SSH_HOST}:{remote}"],
        check=True,
    )


def run_scp_from(remote: str, local: pathlib.Path) -> None:
    subprocess.run(
        ["su", "-s", "/bin/bash", "wh1stl3", "-c", f"scp -q {SSH_HOST}:{remote} {local}"],
        check=True,
    )


def main() -> int:
    if not ADDON_BAK.is_file():
        shutil.copyfile(ADDON, ADDON_BAK)
        print(f"Backed up {ADDON_BAK}")
    if not TRUST_BAK.is_file():
        shutil.copyfile(TRUST, TRUST_BAK)
        print(f"Backed up {TRUST_BAK}")

    entries = parse_ngpuadd2(ADDON_BAK.read_bytes())
    metal_bytes = None
    for name, _, body in entries:
        if name == METAL_REL:
            metal_bytes = body
            break
    if metal_bytes is None:
        raise SystemExit(f"Missing {METAL_REL} in {ADDON_BAK}")

    patched_metal = inject_lc_load_dylib(metal_bytes, DYLIB_LOAD)

    with tempfile.TemporaryDirectory(prefix="nuwa-blmode-") as td:
        tdir = pathlib.Path(td)
        tdir.chmod(0o777)
        local_metal = tdir / "NativeAdrenoMetal"
        local_m = tdir / "NuwaBacklightMode.m"
        local_dylib = tdir / "NuwaBacklightMode.dylib"
        local_metal.write_bytes(patched_metal)
        local_metal.chmod(0o666)
        shutil.copyfile(SRC_M, local_m)
        local_m.chmod(0o644)

        run_ssh(f"rm -rf {REMOTE_DIR} && mkdir -p {REMOTE_DIR}")
        run_scp_to(local_m, f"{REMOTE_DIR}/NuwaBacklightMode.m")
        run_scp_to(local_metal, f"{REMOTE_DIR}/NativeAdrenoMetal")

        build_cmd = (
            f"set -e; cd {REMOTE_DIR}; "
            "clang -target arm64e-apple-ios27.0 -isysroot ~/sdks/iPhoneOS27.3-ldcompat.sdk "
            "-dynamiclib -fobjc-arc -O2 -Wall -Wextra -Werror -lm "
            "-framework Foundation -Wl,-install_name,@loader_path/NuwaBacklightMode.dylib "
            "-o NuwaBacklightMode.dylib NuwaBacklightMode.m; "
            "codesign --force --sign - --pagesize 4096 --identifier org.unixnu.nuwa.BacklightMode NuwaBacklightMode.dylib; "
            "codesign --force --sign - --pagesize 4096 --identifier org.blu-sharky.NativeAdrenoMetal NativeAdrenoMetal; "
            "echo '===DYLIB==='; otool -L NuwaBacklightMode.dylib; codesign -dvvv NuwaBacklightMode.dylib 2>&1; "
            "echo '===METAL==='; otool -L NativeAdrenoMetal; codesign -dvvv NativeAdrenoMetal 2>&1"
        )
        out = run_ssh(build_cmd)
        dylib_sec = out.split("===DYLIB===", 1)[1].split("===METAL===", 1)[0]
        metal_sec = out.split("===METAL===", 1)[1]
        if DYLIB_LOAD not in metal_sec:
            raise SystemExit(f"Verification failed: {DYLIB_LOAD} missing from otool -L NativeAdrenoMetal:\n{metal_sec}")
        dylib_cdh = parse_cdhash(dylib_sec)
        metal_cdh = parse_cdhash(metal_sec)
        print(f"Signed NuwaBacklightMode.dylib CDHash={dylib_cdh}")
        print(f"Signed NativeAdrenoMetal       CDHash={metal_cdh}")

        run_scp_from(f"{REMOTE_DIR}/NuwaBacklightMode.dylib", local_dylib)
        run_scp_from(f"{REMOTE_DIR}/NativeAdrenoMetal", local_metal)

        new_entries: list[tuple[str, int, bytes]] = []
        replaced_dylib = False
        for name, fmode, body in entries:
            if name == METAL_REL:
                new_entries.append((name, 0o755, local_metal.read_bytes()))
            elif name == DYLIB_REL:
                new_entries.append((name, 0o755, local_dylib.read_bytes()))
                replaced_dylib = True
            else:
                new_entries.append((name, fmode, body))
        if not replaced_dylib:
            new_entries.append((DYLIB_REL, 0o755, local_dylib.read_bytes()))

        write_ngpuadd2(ADDON, new_entries)

        tmp_trust = TRUST.with_suffix(".bundle.tmp")
        subprocess.run(
            [sys.executable, str(TRUST_HELPER), str(TRUST_BAK), str(tmp_trust), dylib_cdh, metal_cdh],
            check=True,
        )
        tmp_trust.replace(TRUST)

        # Ensure world-readable for buildkit running as root/wh1stl3
        ADDON.chmod(0o644)
        TRUST.chmod(0o644)
        print(f"DONE gpuaddon.bin={ADDON.stat().st_size}B sha256={hashlib.sha256(ADDON.read_bytes()).hexdigest()[:16]}...")
        print(f"DONE owner-trust.bundle={TRUST.stat().st_size}B sha256={hashlib.sha256(TRUST.read_bytes()).hexdigest()[:16]}...")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
