#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Provenance: uses UniXNU/drivers/DarwinBoot/Test/packed_ramdisk.py DBRDISK1 format
# and UniXNU-upstream/scripts/seed-data-grow.py APFS container resizing outputs.
"""Diff a base 2 GiB DBRDISK1 seed against grown tier seeds into NUWADLT1 data-deltas.bin."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
from typing import Optional
import zlib

PAGE = 4096
MAGIC = b"NUWADLT1"
VERSION = 1
FLAG_ZLIB = 1
REC_REPLACE = 0
REC_DELETE = 1
HEADER_FMT = "<8sII32sQ"
ENTRY_FMT = "<IIQ32sIIII"
REC_FMT = "<QQ"


def load_packed_ramdisk(repo_root: Path):
    for candidate in (
        repo_root / "drivers/DarwinBoot/Test",
        repo_root.parent.parent / "UniXNU/drivers/DarwinBoot/Test",
        repo_root / "../../UniXNU/drivers/DarwinBoot/Test",
    ):
        if (candidate / "packed_ramdisk.py").exists():
            sys.path.insert(0, str(candidate.resolve()))
            import packed_ramdisk
            return packed_ramdisk
    raise RuntimeError("packed_ramdisk.py not found")


def extract_nonzero_pages(packed_ramdisk, blob: bytes):
    logical, extents = packed_ramdisk.regions(blob)
    pages = {}
    for offset, data in extents:
        for at in range(0, len(data), PAGE):
            page = bytes(data[at : at + PAGE])
            if any(page):
                pages[(offset + at) // PAGE] = page
    return logical, pages


def shngseed2_sha256(logical: int, pages: dict) -> bytes:
    digest = hashlib.sha256()
    digest.update(b"SHNGSEED2" + struct.pack("<Q", logical))
    for idx in sorted(pages):
        digest.update(struct.pack("<Q", idx) + pages[idx])
    return digest.digest()


def build_delta_payload(base_pages: dict, target_pages: dict):
    buf = bytearray()
    count = 0
    all_indices = sorted(set(base_pages) | set(target_pages))
    replaced = 0
    deleted = 0
    for idx in all_indices:
        in_base = base_pages.get(idx)
        in_target = target_pages.get(idx)
        if in_target is None:
            buf.extend(struct.pack(REC_FMT, idx, REC_DELETE))
            count += 1
            deleted += 1
        elif in_base != in_target:
            buf.extend(struct.pack(REC_FMT, idx, REC_REPLACE))
            buf.extend(in_target)
            count += 1
            replaced += 1
    return bytes(buf), count, replaced, deleted


def reconstruct_pages(base_pages: dict, raw_delta: bytes, page_count: int) -> dict:
    out = dict(base_pages)
    pos = 0
    parsed = 0
    while pos < len(raw_delta):
        if pos + 16 > len(raw_delta):
            raise ValueError("Truncated delta record header")
        idx, flags = struct.unpack_from(REC_FMT, raw_delta, pos)
        pos += 16
        if flags == REC_REPLACE:
            if pos + PAGE > len(raw_delta):
                raise ValueError("Truncated delta page payload")
            out[idx] = raw_delta[pos : pos + PAGE]
            pos += PAGE
        elif flags == REC_DELETE:
            out.pop(idx, None)
        else:
            raise ValueError(f"Unknown delta record flags: {flags}")
        parsed += 1
    if parsed != page_count or pos != len(raw_delta):
        raise ValueError(f"Delta record count mismatch: parsed={parsed} expected={page_count}")
    return out


def parse_tier_spec(spec: str):
    m = re.fullmatch(r"(\d+):(.+)", spec)
    if m:
        return int(m.group(1)), Path(m.group(2))
    path = Path(spec)
    m = re.search(r"(\d+)g", path.name, re.IGNORECASE)
    if not m:
        raise ValueError(f"Cannot infer GiB from {path}; use GIB:PATH")
    return int(m.group(1)), path


def build_bundle(base_path: Path, tier_specs, out_bin: Path, out_json: Optional[Path]):
    packed_ramdisk = load_packed_ramdisk(Path(__file__).resolve().parents[1])
    base_blob = base_path.read_bytes()
    base_meta, _ = packed_ramdisk.inspect(base_path)
    base_logical, base_pages = extract_nonzero_pages(packed_ramdisk, base_blob)
    base_sha256 = bytes.fromhex(base_meta["sha256"])

    tiers = [parse_tier_spec(s) for s in tier_specs]
    tiers.sort(key=lambda item: item[0], reverse=True)

    header_size = struct.calcsize(HEADER_FMT)
    entry_size = struct.calcsize(ENTRY_FMT)
    payload_cursor = header_size + len(tiers) * entry_size

    entries_bytes = bytearray()
    payloads_bytes = bytearray()
    report_tiers = []

    for gib, path in tiers:
        t_blob = path.read_bytes()
        t_meta, _ = packed_ramdisk.inspect(path)
        t_logical, t_pages = extract_nonzero_pages(packed_ramdisk, t_blob)
        if t_logical != gib * (1024 ** 3):
            raise ValueError(f"{path}: logical={t_logical} != {gib} GiB")
        target_sha256 = bytes.fromhex(t_meta["sha256"])
        if shngseed2_sha256(t_logical, t_pages) != target_sha256:
            raise ValueError(f"{path}: SHNGSEED2 digest mismatch")

        raw_delta, page_count, replaced, deleted = build_delta_payload(base_pages, t_pages)
        comp_delta = zlib.compress(raw_delta, level=9)

        # Round-trip sanity check in memory before writing.
        rebuilt = reconstruct_pages(base_pages, zlib.decompress(comp_delta), page_count)
        if rebuilt != t_pages or shngseed2_sha256(t_logical, rebuilt) != target_sha256:
            raise ValueError(f"{path}: in-memory round-trip mismatch")

        entries_bytes.extend(
            struct.pack(
                ENTRY_FMT,
                gib,
                FLAG_ZLIB,
                t_logical,
                target_sha256,
                payload_cursor,
                len(comp_delta),
                len(raw_delta),
                page_count,
            )
        )
        payloads_bytes.extend(comp_delta)
        payload_cursor += len(comp_delta)
        report_tiers.append(
            {
                "gib": gib,
                "logical_bytes": t_logical,
                "target_seed_sha256": target_sha256.hex(),
                "nonzero_pages": len(t_pages),
                "delta_records": page_count,
                "replaced_pages": replaced,
                "deleted_pages": deleted,
                "raw_bytes": len(raw_delta),
                "compressed_bytes": len(comp_delta),
            }
        )

    bundle = bytearray()
    bundle.extend(struct.pack(HEADER_FMT, MAGIC, VERSION, len(tiers), base_sha256, 0))
    bundle.extend(entries_bytes)
    bundle.extend(payloads_bytes)

    out_bin.parent.mkdir(parents=True, exist_ok=True)
    out_bin.write_bytes(bytes(bundle))
    bundle_sha256 = hashlib.sha256(bundle).hexdigest()
    report = {
        "format": "NUWADLT1",
        "version": VERSION,
        "base_seed_bytes": base_logical,
        "base_seed_sha256": base_sha256.hex(),
        "base_nonzero_pages": len(base_pages),
        "bundle_bytes": len(bundle),
        "bundle_sha256": bundle_sha256,
        "tiers": report_tiers,
    }
    if out_json is not None:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", type=Path, required=True)
    parser.add_argument("--tier", action="append", required=True, help="GIB:PATH or PATH with <N>g")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--json", type=Path, default=None)
    args = parser.parse_args()
    report = build_bundle(args.base, args.tier, args.output, args.json)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
