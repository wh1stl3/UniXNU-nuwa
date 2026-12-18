#!/usr/bin/env python3
"""Stage UniXNU/NativeMetal (zero-Vulkan) or restore AdrenoMetal into kernel.macho.gpuaddon & kernel.macho.trustcache.

Preserves 100% of unixnu-wpa_supplicant 2.12, 20H392 launchd.plist overlay, NuwaAudio.driver, and all valid CDHashes.
Supports one-click rollback via `--mode adrenometal`.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
OUT_DIR = DEVICE / "out/gpu-ios16-20261214"
ADDON = OUT_DIR / "kernel.macho.gpuaddon"
TRUST = OUT_DIR / "kernel.macho.trustcache"
BACKUP = DEVICE / ".bk-cache/adrenometal-backup-0fae086"
NM_OUT = DEVICE / ".bk-cache/nativemetal-work/out-ios16"
TRUST_HELPER = DEVICE.parent.parent / "UniXNU/scripts/trust-append-module.py"

REQUIRED_PRESERVED = (
    "wifi-bin/unixnu-wpa_supplicant",
    "xpc/launchd.plist",
    "xpc/launchd.plist.sig",
    "daemons/org.unixnu.wifi.supplicant.plist",
    "audio/NuwaAudio.driver/NuwaAudio",
)


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b if rem == 0 else b + b"\x00" * (8 - rem)


def parse_ngpuadd2(path: Path) -> list[tuple[str, int, bytes]]:
    data = path.read_bytes()
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
    if magic != b"NGPUADD2":
        raise SystemExit(f"Unexpected gpuaddon magic: {magic!r}")
    if total != len(data):
        raise SystemExit(f"gpuaddon size mismatch: header={total} actual={len(data)}")
    entries: list[tuple[str, int, bytes]] = []
    at = 24
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        if len(body) != fsize:
            raise SystemExit(f"Decompressed size mismatch for {name}: {len(body)} != {fsize}")
        at += (packed + 7) & ~7
        entries.append((name, fmode, body))
    return entries


def write_ngpuadd2(path: Path, entries: list[tuple[str, int, bytes]]) -> None:
    body_out = bytearray()
    for name, fmode, body in entries:
        nb = name.encode() + b"\x00"
        comp = zlib.compress(body, 9)
        body_out += struct.pack("<IIQQ", len(nb), fmode, len(body), len(comp))
        body_out += pad8(nb)
        body_out += pad8(comp)
    out = struct.pack("<8sIIQ", b"NGPUADD2", len(entries), 0, 24 + len(body_out)) + bytes(body_out)
    tmp = path.with_suffix(".gpuaddon.tmp")
    tmp.write_bytes(out)
    tmp.replace(path)


def verify_gates(addon_path: Path, trust_path: Path, expected_cdhash: str | None) -> None:
    entries = parse_ngpuadd2(addon_path)
    names = {n for n, _, _ in entries}
    for req in REQUIRED_PRESERVED:
        if req not in names:
            raise SystemExit(f"NGPUADD2 gate FAILED: missing preserved entry {req}")
    if "addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal" not in names:
        raise SystemExit("NGPUADD2 gate FAILED: missing NativeAdrenoMetal binary")
    tc = trust_path.read_bytes()
    if expected_cdhash and bytes.fromhex(expected_cdhash) not in tc:
        raise SystemExit(f"ValidTrustCaches gate FAILED: CDHash {expected_cdhash} absent")
    # Verify Wi-Fi supplicant & launchd.plist CDHashes remain in trustcache
    for h in (
        "6770de77c0c3a342b3e1d6bd1ec7071df27cdd0a",
        "8c155a06a8048de527beb1bcbdd3ee5da9a46d6c",
    ):
        if bytes.fromhex(h) not in tc:
            raise SystemExit(f"ValidTrustCaches gate FAILED: preserved Wi-Fi CDHash {h} missing")
    print(
        f"GATES PASS: NGPUADD2 entries={len(entries)} size={addon_path.stat().st_size} "
        f"sha256={hashlib.sha256(addon_path.read_bytes()).hexdigest()[:16]}... "
        f"trustcache={trust_path.stat().st_size} B",
        flush=True,
    )


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=("nativemetal", "adrenometal"), required=True)
    args = ap.parse_args()

    if args.mode == "adrenometal":
        if not (BACKUP / "kernel.macho.gpuaddon").is_file():
            raise SystemExit(f"Backup missing: {BACKUP}")
        shutil.copyfile(BACKUP / "kernel.macho.gpuaddon", ADDON)
        shutil.copyfile(BACKUP / "kernel.macho.trustcache", TRUST)
        verify_gates(ADDON, TRUST, None)
        print("Restored AdrenoMetal 0fae086 gpuaddon + trustcache.")
        return 0

    # Stage NativeMetal from NM_OUT on top of clean 0fae086 backup
    bundle = NM_OUT / "NativeAdrenoMetal.bundle"
    trust_json = json.loads((NM_OUT / "trust.json").read_text())
    cdhash = trust_json["NativeAdrenoMetal"]["cdhash"]

    base_addon = BACKUP / "kernel.macho.gpuaddon"
    base_trust = BACKUP / "kernel.macho.trustcache"
    if not base_addon.is_file() or not base_trust.is_file():
        raise SystemExit(f"Backup missing at {BACKUP}; refusing to overwrite live addon")

    entries = parse_ngpuadd2(base_addon)
    replacements = {
        "addons/NativeAdrenoMetal.bundle/Info.plist": (0o644, (bundle / "Info.plist").read_bytes()),
        "addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal": (0o755, (bundle / "NativeAdrenoMetal").read_bytes()),
        "addons/NativeAdrenoMetal.bundle/_CodeSignature/CodeResources": (
            0o644,
            (bundle / "_CodeSignature/CodeResources").read_bytes(),
        ),
        "addons/NativeAdrenoMetal.bundle/gpu-build.json": (0o644, (bundle / "gpu-build.json").read_bytes()),
    }
    air_pack = bundle / "air-cache.nmpack"
    if air_pack.is_file():
        replacements["addons/NativeAdrenoMetal.bundle/air-cache.nmpack"] = (0o644, air_pack.read_bytes())
        print(f"Adding NativeMetal precompiled air-cache.nmpack ({air_pack.stat().st_size} B)")
    drop = {"addons/NativeAdrenoMetal.bundle/libvulkan_freedreno.dylib"}

    new_entries: list[tuple[str, int, bytes]] = []
    seen: set[str] = set()
    for name, fmode, body in entries:
        if name in drop:
            print(f"Dropping unused Vulkan Turnip dylib: {name} ({len(body)} B)")
            continue
        if name in replacements:
            nm_mode, nm_body = replacements[name]
            print(f"Replacing {name}: {len(body)} -> {len(nm_body)} B")
            new_entries.append((name, nm_mode, nm_body))
            seen.add(name)
        else:
            new_entries.append((name, fmode, body))
    for name, (nm_mode, nm_body) in replacements.items():
        if name not in seen:
            new_entries.append((name, nm_mode, nm_body))

    write_ngpuadd2(ADDON, new_entries)

    # Append NativeMetal CDHash to trustcache (starting from clean backup so no bloat)
    shutil.copyfile(base_trust, TRUST)
    if bytes.fromhex(cdhash) not in TRUST.read_bytes():
        tmp = TRUST.with_suffix(".tc.tmp")
        subprocess.run(
            [sys.executable, str(TRUST_HELPER), str(TRUST), str(tmp), cdhash],
            check=True,
        )
        tmp.replace(TRUST)
        print(f"Appended NativeMetal CDHash {cdhash} to trustcache")

    verify_gates(ADDON, TRUST, cdhash)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
