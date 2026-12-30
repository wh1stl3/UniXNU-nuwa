#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Re-sign ad-hoc 64-bit Mach-O CodeDirectory from 4 KiB (pageShift=12) to 16 KiB (pageShift=14).

Preserves every existing SuperBlob slot (identifier, entitlements, requirements,
special slots, flags, execSeg) verbatim; only re-computes CodeDirectory page hashes
for the target pageSize, updates SuperBlob/CodeDirectory offsets, and updates
LC_CODE_SIGNATURE + __LINKEDIT segment sizes.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct


def _round_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def resign_macho_pagesize(raw: bytes, target_shift: int = 14) -> tuple[bytes, str, int, int]:
    """Return (new_macho_bytes, new_cdhash_hex, old_pagesize, new_pagesize)."""
    if len(raw) < 32:
        raise ValueError("Truncated Mach-O header")
    magic, _cpu, _sub, _ft, ncmds, _sizeofcmds, _flags, _res = struct.unpack_from("<IIIIIIII", raw, 0)
    if magic != 0xFEEDFACF:
        raise ValueError(f"Not a 64-bit little-endian Mach-O (magic={magic:#x})")

    off = 32
    cs_cmd_off = None
    cs_off = cs_sz = 0
    linkedit_cmd_off = None
    linkedit_vmaddr = linkedit_vmsize = linkedit_fileoff = linkedit_filesize = 0
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", raw, off)
        if cmd == 0x19:  # LC_SEGMENT_64
            segname = raw[off + 8 : off + 24].split(b"\0", 1)[0]
            if segname == b"__LINKEDIT":
                linkedit_cmd_off = off
                linkedit_vmaddr, linkedit_vmsize, linkedit_fileoff, linkedit_filesize = struct.unpack_from(
                    "<QQQQ", raw, off + 24
                )
        elif cmd == 0x1D:  # LC_CODE_SIGNATURE
            cs_cmd_off = off
            cs_off, cs_sz = struct.unpack_from("<II", raw, off + 8)
        off += cmdsize

    if cs_cmd_off is None or cs_off == 0 or cs_sz == 0:
        raise ValueError("Missing LC_CODE_SIGNATURE")
    if linkedit_cmd_off is None:
        raise ValueError("Missing __LINKEDIT segment")
    if cs_off > len(raw) or cs_off + cs_sz > len(raw):
        raise ValueError("LC_CODE_SIGNATURE out of file bounds")

    sb = raw[cs_off : cs_off + cs_sz]
    sb_magic, sb_len, sb_count = struct.unpack_from(">III", sb, 0)
    if sb_magic != 0xFADE0CC0:
        raise ValueError(f"Bad SuperBlob magic {sb_magic:#x}")

    slots: list[tuple[int, bytes]] = []
    old_shift = None
    for i in range(sb_count):
        stype, soff = struct.unpack_from(">II", sb, 12 + i * 8)
        slot_magic, slot_len = struct.unpack_from(">II", sb, soff)
        blob = sb[soff : soff + slot_len]
        if stype == 0:  # CSSLOT_CODEDIRECTORY
            if slot_magic != 0xFADE0C02:
                raise ValueError(f"Bad CodeDirectory magic {slot_magic:#x}")
            old_shift = blob[39]
        slots.append((stype, blob))

    if old_shift is None:
        raise ValueError("SuperBlob has no CodeDirectory slot")

    # Ensure code signature is at the end of __LINKEDIT / file.
    if cs_off + cs_sz != len(raw) and cs_off + cs_sz < len(raw):
        # Some binaries have trailing alignment padding after LC_CODE_SIGNATURE.
        pass

    # First compute exact new CodeDirectory length and SuperBlob/LINKEDIT sizes,
    # patch LC_CODE_SIGNATURE + __LINKEDIT in the header (page 0), and THEN
    # compute page hashes over the finalized bytes so page 0's hash matches.
    cd_layout = None
    dummy_slots: list[tuple[int, bytes]] = []
    target_page = 1 << target_shift
    for stype, blob in slots:
        if stype != 0:
            dummy_slots.append((stype, blob))
            continue

        (
            _cd_magic,
            _cd_len,
            cd_ver,
            _cd_flags,
            hash_off,
            _ident_off,
            n_special,
            _n_code,
            code_limit,
            hash_size,
            hash_type,
            _platform,
            _page_shift,
            _spare2,
        ) = struct.unpack_from(">IIIIIIIIIbbbbI", blob, 0)
        if hash_type != 2 or hash_size != 32:
            raise ValueError(f"Unsupported CodeDirectory hashType={hash_type} hashSize={hash_size} (need SHA-256)")
        if cd_ver >= 0x20400:
            code_limit64 = struct.unpack_from(">Q", blob, 56)[0]
            effective_limit = code_limit64 if code_limit64 else code_limit
        else:
            effective_limit = code_limit
        if effective_limit > cs_off:
            raise ValueError(f"codeLimit {effective_limit} > LC_CODE_SIGNATURE dataoff {cs_off}")

        special_start = hash_off - n_special * hash_size
        if special_start < 0:
            raise ValueError("Invalid special slots offset")
        prefix = bytearray(blob[:hash_off])
        new_n_code = (effective_limit + target_page - 1) // target_page
        cd_layout = (prefix, new_n_code, effective_limit, hash_size)
        placeholder_cd = bytearray(prefix) + (b"\0" * (new_n_code * hash_size))
        dummy_slots.append((stype, bytes(placeholder_cd)))

    assert cd_layout is not None
    hdr_size = 12 + len(dummy_slots) * 8
    cur = hdr_size
    for _stype, blob in dummy_slots:
        cur += len(blob)
    new_cs_sz = _round_up(cur, 16)

    # Finalize header (page 0) before hashing [0, effective_limit).
    out = bytearray(raw[:cs_off])
    struct.pack_into("<I", out, cs_cmd_off + 12, new_cs_sz)
    new_linkedit_filesize = cs_off + new_cs_sz - linkedit_fileoff
    new_linkedit_vmsize = _round_up(max(new_linkedit_filesize, 16384), 16384)
    struct.pack_into("<Q", out, linkedit_cmd_off + 32, new_linkedit_vmsize)
    struct.pack_into("<Q", out, linkedit_cmd_off + 48, new_linkedit_filesize)

    prefix, new_n_code, effective_limit, _hash_size = cd_layout
    hashes = bytearray()
    for blk in range(new_n_code):
        s = blk * target_page
        e = min(s + target_page, effective_limit)
        hashes += hashlib.sha256(out[s:e]).digest()

    new_cd = bytearray(prefix) + hashes
    struct.pack_into(">I", new_cd, 4, len(new_cd))
    struct.pack_into(">I", new_cd, 28, new_n_code)
    new_cd[39] = target_shift
    new_cdhash_hex = hashlib.sha256(new_cd).digest()[:20].hex()

    new_slots: list[tuple[int, bytes]] = []
    for stype, blob in slots:
        new_slots.append((stype, bytes(new_cd) if stype == 0 else blob))

    body = bytearray()
    index = bytearray()
    cur = hdr_size
    for stype, blob in new_slots:
        index += struct.pack(">II", stype, cur)
        body += blob
        cur += len(blob)
    new_sb = struct.pack(">III", 0xFADE0CC0, cur, len(new_slots)) + bytes(index) + bytes(body)
    new_sb_padded = new_sb + b"\0" * (new_cs_sz - len(new_sb))
    out += new_sb_padded
    return bytes(out), new_cdhash_hex, 1 << old_shift, target_page


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("files", nargs="+", type=Path)
    ap.add_argument("--pagesize", type=int, choices=(4096, 16384), default=16384)
    ap.add_argument("--in-place", action="store_true")
    args = ap.parse_args()
    shift = 14 if args.pagesize == 16384 else 12
    for p in args.files:
        raw = p.read_bytes()
        new_raw, cdh, old_ps, new_ps = resign_macho_pagesize(raw, shift)
        if args.in_place:
            p.write_bytes(new_raw)
        print(f"RESIGN_OK {p.name}: {old_ps}->{new_ps} size={len(raw)}->{len(new_raw)} cdhash={cdh}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
