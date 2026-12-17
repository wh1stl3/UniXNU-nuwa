#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Provenance: APFS B-tree scanner & validation adapted from
# Denis0x00-UniXNU-j716f/scripts/extract-j716f-primelist.py (BSD-2-Clause-Patent),
# extended with on-demand UDIF chunk reading for compressed iOS 16 IPSW RootFS DMGs.
"""Extract, validate, and optionally pack ios16-20H392.primelist for AdrenoMetal."""

from __future__ import annotations

import argparse
import bisect
import bz2
from collections import OrderedDict
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import zlib

AGX_DRIVER_PREFIX = "/System/Library/Extensions/AGXMetal"
CRYPTEX_OS_PREFIX = "/System/Cryptexes/OS"
LZFSE_BIN = Path("/opt/unixnu-linux/bin/lzfse")


def is_valid_metallib_path(path: str) -> bool:
    return (
        path.startswith("/")
        and path.endswith(".metallib")
        and "\n" not in path
        and "\r" not in path
        and ".." not in path.split("/")
    )


def is_apple_agx_driver_library(path: str) -> bool:
    return path.startswith(AGX_DRIVER_PREFIX) or path.startswith(CRYPTEX_OS_PREFIX + AGX_DRIVER_PREFIX)


class UdifRandomReader:
    """Read-only random-access file wrapper over a UDIF (.dmg) image with LRU chunk cache."""

    def __init__(self, path: Path, cache_chunks: int = 128) -> None:
        self._fp = path.open("rb")
        self._fp.seek(-512, 2)
        trailer = self._fp.read(512)
        if trailer[:4] != b"koly":
            raise ValueError(f"{path} is not a UDIF (koly) image")
        fork, = struct.unpack_from(">Q", trailer, 24)
        xml_off, xml_len = struct.unpack_from(">QQ", trailer, 216)
        self._fp.seek(xml_off)
        meta = plistlib.loads(self._fp.read(xml_len))
        chunks = []
        for table in meta["resource-fork"]["blkx"]:
            raw = table["Data"]
            first, = struct.unpack_from(">Q", raw, 8)
            base, = struct.unpack_from(">Q", raw, 24)
            count, = struct.unpack_from(">I", raw, 200)
            for i in range(count):
                kind, _rsv, sector, length, offset, stored = struct.unpack_from(">IIQQQQ", raw, 204 + i * 40)
                if kind in (0x7FFFFFFE, 0xFFFFFFFF) or length == 0:
                    continue
                chunks.append(((first + sector) * 512, length * 512, kind, fork + base + offset, stored))
        chunks.sort(key=lambda c: c[0])
        self._chunks = chunks
        self._starts = [c[0] for c in chunks]
        self._pos = 0
        self._cache: OrderedDict[int, bytes] = OrderedDict()
        self._cache_limit = cache_chunks

    def close(self) -> None:
        self._fp.close()

    def __enter__(self) -> "UdifRandomReader":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def seek(self, offset: int, whence: int = 0) -> int:
        if whence != 0:
            raise ValueError("only SEEK_SET supported")
        self._pos = offset
        return self._pos

    def _decode_chunk(self, idx: int) -> bytes:
        cached = self._cache.get(idx)
        if cached is not None:
            self._cache.move_to_end(idx)
            return cached
        _start, length, kind, src_off, stored = self._chunks[idx]
        if kind in (0, 2):
            data = b"\x00" * length
        elif kind == 1:
            self._fp.seek(src_off)
            data = self._fp.read(length)
        elif kind == 0x80000005:
            self._fp.seek(src_off)
            data = zlib.decompress(self._fp.read(stored))
        elif kind == 0x80000006:
            self._fp.seek(src_off)
            data = bz2.decompress(self._fp.read(stored))
        elif kind == 0x80000007:
            self._fp.seek(src_off)
            raw = self._fp.read(stored)
            proc = subprocess.run([str(LZFSE_BIN), "-decode"], input=raw, capture_output=True, check=True)
            data = proc.stdout
        else:
            raise ValueError(f"Unsupported UDIF chunk kind 0x{kind:x}")
        if len(data) != length:
            raise ValueError(f"UDIF chunk {idx} decoded {len(data)} != {length}")
        self._cache[idx] = data
        if len(self._cache) > self._cache_limit:
            self._cache.popitem(last=False)
        return data

    def read(self, n: int) -> bytes:
        out = bytearray()
        rem = n
        while rem > 0:
            idx = bisect.bisect_right(self._starts, self._pos) - 1
            if idx < 0:
                break
            start, length, *_ = self._chunks[idx]
            if self._pos >= start + length:
                break
            chunk = self._decode_chunk(idx)
            off = self._pos - start
            take = min(rem, length - off)
            out.extend(chunk[off : off + take])
            self._pos += take
            rem -= take
        return bytes(out)


def _find_apfs_offset(f) -> int:
    f.seek(0)
    hdr = f.read(4096)
    if len(hdr) >= 36 and hdr[32:36] == b"NXSB":
        return 0
    for sec in (512, 4096):
        f.seek(sec)
        g = f.read(sec)
        if len(g) >= 92 and g[:8] == b"EFI PART":
            pe_lba = struct.unpack_from("<Q", g, 72)[0]
            pe_num = struct.unpack_from("<I", g, 80)[0]
            pe_sz = struct.unpack_from("<I", g, 84)[0]
            f.seek(pe_lba * sec)
            entries = f.read(pe_num * pe_sz)
            for i in range(pe_num):
                e = entries[i * pe_sz : (i + 1) * pe_sz]
                if len(e) < 40 or all(b == 0 for b in e[:16]):
                    continue
                off = struct.unpack_from("<Q", e, 32)[0] * sec
                f.seek(off + 32)
                if f.read(4) == b"NXSB":
                    return off
    raise ValueError("No APFS container (NXSB) found in image")


def scan_apfs_reader(f, *, runtime_prefix: str = "") -> list[str]:
    prefix = runtime_prefix.rstrip("/")
    found: set[str] = set()
    base = _find_apfs_offset(f)

    def read_raw(off: int, n: int) -> bytes:
        f.seek(base + off)
        return f.read(n)

    b0 = read_raw(0, 4096)
    bs = struct.unpack_from("<I", b0, 36)[0]
    if bs < 4096 or (bs & (bs - 1)) != 0:
        raise ValueError(f"Unsupported APFS block size {bs}")

    def read_blk(paddr: int) -> bytes:
        return read_raw(paddr * bs, bs)

    xp_blocks = struct.unpack_from("<I", b0, 104)[0]
    xp_base = struct.unpack_from("<Q", b0, 112)[0]
    best_xid = struct.unpack_from("<Q", b0, 16)[0]
    best_nx = b0
    if xp_blocks and not (xp_blocks & 0x80000000):
        for i in range(xp_blocks):
            blk = read_blk(xp_base + i)
            if len(blk) == bs and blk[32:36] == b"NXSB":
                xid = struct.unpack_from("<Q", blk, 16)[0]
                if xid >= best_xid:
                    best_xid = xid
                    best_nx = blk

    nx_omap_oid = struct.unpack_from("<Q", best_nx, 160)[0]
    fs_oids = [oid for oid in struct.unpack_from("<100Q", best_nx, 184) if oid != 0]

    def load_omap(omap_paddr: int) -> dict[int, int]:
        tree_paddr = struct.unpack_from("<Q", read_blk(omap_paddr), 48)[0]
        mapping: dict[int, tuple[int, int]] = {}
        stack = [tree_paddr]
        while stack:
            blk = read_blk(stack.pop())
            flags, _level, nkeys = struct.unpack_from("<HHI", blk, 32)
            toc_off, toc_len = struct.unpack_from("<HH", blk, 40)
            is_root, is_leaf = bool(flags & 1), bool(flags & 2)
            ks = 56 + toc_off + toc_len
            ve = bs - (40 if is_root else 0)
            for i in range(nkeys):
                koff, voff = struct.unpack_from("<HH", blk, 56 + toc_off + i * 4)
                k = blk[ks + koff : ks + koff + 16]
                v = blk[ve - voff : ve - voff + (16 if is_leaf else 8)]
                if is_leaf:
                    oid, xid = struct.unpack_from("<QQ", k, 0)
                    _fl, _sz, pa = struct.unpack_from("<IIQ", v, 0)
                    prev = mapping.get(oid)
                    if prev is None or xid >= prev[0]:
                        mapping[oid] = (xid, pa)
                else:
                    stack.append(struct.unpack_from("<Q", v, 0)[0])
        return {oid: pa for oid, (_xid, pa) in mapping.items()}

    nx_omap = load_omap(nx_omap_oid)
    for fs_oid in fs_oids:
        vol_pa = nx_omap.get(fs_oid)
        if not vol_pa:
            continue
        vol = read_blk(vol_pa)
        if vol[32:36] != b"APSB":
            continue
        vol_omap = load_omap(struct.unpack_from("<Q", vol, 128)[0])
        children: dict[int, list[tuple[str, int, int]]] = {}
        for _oid, pa in vol_omap.items():
            blk = read_blk(pa)
            if len(blk) != bs:
                continue
            flags, level, nkeys = struct.unpack_from("<HHI", blk, 32)
            if not (flags & 0x2) or (flags & 0x4) or level != 0 or nkeys == 0 or nkeys > 1024:
                continue
            toc_off, toc_len = struct.unpack_from("<HH", blk, 40)
            ks = 56 + toc_off + toc_len
            if ks >= bs:
                continue
            ve = bs - (40 if (flags & 1) else 0)
            for i in range(nkeys):
                if 56 + toc_off + (i + 1) * 8 > bs:
                    break
                koff, klen, voff, vlen = struct.unpack_from("<HHHH", blk, 56 + toc_off + i * 8)
                if ks + koff + klen > bs or ve - voff < 0 or ve - voff + vlen > bs:
                    continue
                k = blk[ks + koff : ks + koff + klen]
                v = blk[ve - voff : ve - voff + vlen]
                if len(k) < 12 or len(v) < 18:
                    continue
                ot = struct.unpack_from("<Q", k, 0)[0]
                if ((ot >> 60) & 0xF) != 9:
                    continue
                pino = ot & ((1 << 60) - 1)
                nlen = struct.unpack_from("<I", k, 8)[0] & 0x3FF
                if 12 + nlen > len(k):
                    continue
                name = k[12 : 12 + nlen].rstrip(b"\x00").decode("utf-8", "replace")
                cino, _added, dflags = struct.unpack_from("<QQH", v, 0)
                children.setdefault(pino, []).append((name, cino, dflags & 0xF))

        walk = [(2, "")]
        while walk:
            ino, rel = walk.pop()
            for name, cino, dtype in children.get(ino, ()):
                if rel == "" and name in (".Trashes", ".Spotlight-V100", ".fseventsd"):
                    continue
                if rel == "System/Library/Templates/Data" and name in ("private", "Users"):
                    continue
                child_rel = f"{rel}/{name}" if rel else name
                if dtype == 4:
                    walk.append((cino, child_rel))
                elif dtype in (8, 10) and name.endswith(".metallib"):
                    r = child_rel
                    tmpl = "System/Library/Templates/Data/"
                    if not prefix and r.startswith(tmpl):
                        r = r[len(tmpl) :]
                    target = f"{prefix}/{r}"
                    if is_valid_metallib_path(target):
                        found.add(target)
    return sorted(found)


def is_udif(path: Path) -> bool:
    with path.open("rb") as f:
        f.seek(0, 2)
        if f.tell() < 512:
            return False
        f.seek(-512, 2)
        return f.read(4) == b"koly"


def scan_image(path: Path, *, runtime_prefix: str = "") -> list[str]:
    if is_udif(path):
        with UdifRandomReader(path) as reader:
            return scan_apfs_reader(reader, runtime_prefix=runtime_prefix)
    with path.open("rb") as f:
        return scan_apfs_reader(f, runtime_prefix=runtime_prefix)


def pack_gpuaddon_entry(addon_path: Path, rel_name: str, mode: int, new_body: bytes) -> None:
    data = addon_path.read_bytes()
    assert data[:8] == b"NGPUADD2", "Not an NGPUADD2 addon"
    count = struct.unpack_from("<I", data, 8)[0]
    at = 24
    files = []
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
            files.append((name, mode, new_body))
            replaced = True
        else:
            files.append((name, fmode, body))
    if not replaced:
        files.append((rel_name, mode, new_body))
    body_out = bytearray()
    for name, fmode, body in files:
        nb = name.encode() + b"\x00"
        comp = zlib.compress(body, 9)
        body_out += struct.pack("<IIQQ", len(nb), fmode, len(body), len(comp))
        body_out += nb + bytes((-len(nb)) % 8)
        body_out += comp + bytes((-len(comp)) % 8)
    out = struct.pack("<8sIIQ", b"NGPUADD2", len(files), 0, 24 + len(body_out)) + bytes(body_out)
    tmp = addon_path.with_suffix(".gpuaddon.tmp")
    tmp.write_bytes(out)
    tmp.replace(addon_path)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--os-image", type=Path, required=True, help="iOS RootFS raw APFS or UDIF .dmg")
    ap.add_argument("--out", type=Path, required=True, help="Output primelist path (LF-only)")
    ap.add_argument("--pack-gpuaddon", type=Path, help="Optional NGPUADD2 gpuaddon to pack addons/NativeAdrenoMetal.primelist into")
    args = ap.parse_args()

    paths = [p for p in scan_image(args.os_image) if not is_apple_agx_driver_library(p)]
    if not paths:
        raise SystemExit("No .metallib files found")
    payload = ("\n".join(sorted(set(paths))) + "\n").encode("utf-8")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(payload)
    print(f"extract-nuwa-primelist: wrote {args.out} ({len(paths)} libraries, {len(payload)} bytes)")
    if args.pack_gpuaddon is not None:
        pack_gpuaddon_entry(args.pack_gpuaddon, "addons/NativeAdrenoMetal.primelist", 0o644, payload)
        import hashlib
        print(f"extract-nuwa-primelist: packed into {args.pack_gpuaddon} sha256={hashlib.sha256(args.pack_gpuaddon.read_bytes()).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
