#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Deterministic single-entry assembler for nuwa rootfs overlay (NGPUADD2 + owner-trust.bundle).

Reads profiles/nuwa-ios18/overlay-manifest.json and assembles from clean local
per-subsystem directories (.cache/overlays/{gpu-nativemetal,wireless,video,camera,system}/).
Never mutates a previous gpuaddon.bin in place; fails loudly if any required entry is
missing or if air-cache.nmpack is empty.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

MAGIC = b"NGPUADD2"
HDR_FMT = "<8sIIQ"
ENTRY_FMT = "<IIQQ"
TRUST_HDR_FMT = "<I"


def macho_cdhash_4k(raw: bytes) -> bytes:
    if len(raw) < 32 or struct.unpack_from("<I", raw, 0)[0] != 0xFEEDFACF:
        raise ValueError("Not a 64-bit Mach-O binary")
    ncmds = struct.unpack_from("<I", raw, 16)[0]
    off = 32
    cs_off = cs_sz = 0
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", raw, off)
        if cmd == 0x1D:  # LC_CODE_SIGNATURE
            cs_off, cs_sz = struct.unpack_from("<II", raw, off + 8)
            break
        off += cmdsize
    if not cs_off or not cs_sz:
        raise ValueError("Missing LC_CODE_SIGNATURE")
    sb = raw[cs_off : cs_off + cs_sz]
    sb_magic, _, sb_cnt = struct.unpack_from(">III", sb, 0)
    if sb_magic != 0xFADE0CC0:
        raise ValueError(f"Bad SuperBlob magic {sb_magic:#x}")
    for i in range(sb_cnt):
        stype, soff = struct.unpack_from(">II", sb, 12 + i * 8)
        if stype == 0:  # CSSLOT_CODEDIRECTORY
            cmagic, clen = struct.unpack_from(">II", sb, soff)
            if cmagic != 0xFADE0C02:
                raise ValueError(f"Bad CodeDirectory magic {cmagic:#x}")
            return hashlib.sha256(sb[soff : soff + clen]).digest()[:20]
    raise ValueError("No CodeDirectory slot found")


def pack_ngpuadd2(flags: int, entries: list[tuple[str, int, int, bytes]]) -> bytes:
    body = bytearray()
    for target, fmode, fsize, payload in entries:
        nb = target.encode("utf-8") + b"\0"
        body += struct.pack(ENTRY_FMT, len(nb), fmode, fsize, len(payload))
        body += nb + b"\0" * ((-len(nb)) & 7)
        body += payload + b"\0" * ((-len(payload)) & 7)
    total = struct.calcsize(HDR_FMT) + len(body)
    return struct.pack(HDR_FMT, MAGIC, len(entries), flags, total) + bytes(body)


def verify_ngpuadd2(data: bytes) -> list[str]:
    magic, count, _, total = struct.unpack_from(HDR_FMT, data, 0)
    if magic != MAGIC or total != len(data):
        raise ValueError(f"Invalid NGPUADD2 header: magic={magic!r} total={total} len={len(data)}")
    at = struct.calcsize(HDR_FMT)
    names: list[str] = []
    for _ in range(count):
        plen, _, _, packed = struct.unpack_from(ENTRY_FMT, data, at)
        at += struct.calcsize(ENTRY_FMT)
        names.append(data[at : at + plen - 1].decode("utf-8"))
        at += (plen + 7) & ~7
        at += (packed + 7) & ~7
    if at != total:
        raise ValueError(f"NGPUADD2 trailing bytes: {at} != {total}")
    return names


def assemble_trust_bundle(base_trust_bytes: bytes, cdhashes: list[bytes]) -> bytes:
    # Preserve base trust bundle layout; verify every required CDHash is present (append if missing).
    out = bytearray(base_trust_bytes)
    missing = [h for h in cdhashes if h not in out]
    if missing:
        raise RuntimeError(
            "Base owner-trust.bundle is missing required CDHash(es): "
            + ", ".join(h.hex() for h in missing)
            + " (update trust cache builder with these hashes)"
        )
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--manifest",
        default="profiles/nuwa-ios18/overlay-manifest.json",
        help="Declarative overlay manifest JSON",
    )
    ap.add_argument(
        "--source-root",
        default=".cache/overlays",
        help="Local per-subsystem overlay source directory",
    )
    ap.add_argument(
        "--base-trust",
        default=".cache/overlays/base-owner-trust.bundle",
        help="Base owner-trust.bundle containing Apple/system trust caches",
    )
    ap.add_argument(
        "--output-addon",
        default=".cache/ios18-runtime/gpuaddon.bin",
        help="Output NGPUADD2 gpuaddon.bin path",
    )
    ap.add_argument(
        "--output-trust",
        default=".cache/ios18-runtime/owner-trust.bundle",
        help="Output owner-trust.bundle path",
    )
    ap.add_argument("--dry-run", action="store_true", help="Validate manifest & sources only")
    args = ap.parse_args()

    manifest_path = Path(args.manifest)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("format") != "NGPUADD2":
        raise SystemExit(f"Unsupported manifest format: {manifest.get('format')!r}")

    src_root = Path(args.source_root)
    base_trust_path = Path(args.base_trust)
    if not base_trust_path.is_file():
        raise SystemExit(f"Missing base trust bundle: {base_trust_path}")

    entries_spec = manifest.get("entries", [])
    if not entries_spec:
        raise SystemExit("Manifest has no entries")

    packed_entries: list[tuple[str, int, int, bytes]] = []
    cdhashes: list[bytes] = []
    seen_targets: set[str] = set()
    air_cache_bytes = 0

    for item in entries_spec:
        target = item["target"]
        if target in seen_targets:
            raise SystemExit(f"Duplicate target in manifest: {target}")
        seen_targets.add(target)

        subsys = item["subsystem"]
        rel = item["source"]
        src_path = src_root / subsys / rel
        if not src_path.is_file():
            if item.get("required", True):
                raise SystemExit(f"Missing required overlay asset [{subsys}]: {src_path}")
            continue

        raw = src_path.read_bytes()
        expected_sha = item.get("sha256")
        if expected_sha:
            got_sha = hashlib.sha256(raw).hexdigest()
            if got_sha != expected_sha:
                raise SystemExit(f"SHA-256 mismatch for {src_path}: got={got_sha} expect={expected_sha}")

        if target.endswith("air-cache.nmpack"):
            air_cache_bytes = len(raw)
            if air_cache_bytes == 0:
                raise SystemExit("air-cache.nmpack is empty!")

        if item.get("sign_cdhash", False):
            cdh = macho_cdhash_4k(raw)
            expected_cdh = item.get("cdhash")
            if expected_cdh and cdh.hex() != expected_cdh:
                raise SystemExit(f"CDHash mismatch for {src_path}: got={cdh.hex()} expect={expected_cdh}")
            cdhashes.append(cdh)

        fmode = int(item.get("mode", 420))
        payload = zlib.compress(raw, 9)
        packed_entries.append((target, fmode, len(raw), payload))

    if air_cache_bytes == 0:
        raise SystemExit("Manifest is missing required air-cache.nmpack")

    addon_bytes = pack_ngpuadd2(int(manifest.get("flags", 0)), packed_entries)
    verified_names = verify_ngpuadd2(addon_bytes)
    trust_bytes = assemble_trust_bundle(base_trust_path.read_bytes(), cdhashes)

    print(
        f"OVERLAY_OK entries={len(verified_names)} mach_o_cdhashes={len(cdhashes)} "
        f"air_cache={air_cache_bytes} addon_bytes={len(addon_bytes)} trust_bytes={len(trust_bytes)}"
    )
    if args.dry_run:
        return 0

    out_addon = Path(args.output_addon)
    out_trust = Path(args.output_trust)
    out_addon.parent.mkdir(parents=True, exist_ok=True)
    out_trust.parent.mkdir(parents=True, exist_ok=True)
    out_addon.write_bytes(addon_bytes)
    out_trust.write_bytes(trust_bytes)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
