#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage verified WCN7850 Wi-Fi firmware, QCA BT firmware, signed 24A446 BT userland,
and vpu30_4v.mbn into gpuaddon.bin (NGPUADD2) and owner-trust.bundle.

Preserves existing entries (including NuwaBacklightMode.dylib v2 and NativeAdrenoMetal).
Reads firmware strictly from .cache/firmware/ (never committed to Git).
"""
from __future__ import annotations

import hashlib
import json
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
TRUST_HELPER = UPSTREAM / "scripts/trust-append-module.py"
FW_ROOT = DEVICE / ".cache/firmware"
SSH_HOST = "macos-vm"
REMOTE_BT = "/tmp/nuwa-bt-out"

PINNED_FW = [
    ("firmware/ath12k/WCN7850/hw2.0/amss.bin", FW_ROOT / "ath12k/WCN7850/hw2.0/amss.bin",
     "43aadfd3df887f27de74020273aee484bac6a31dd53068f91baf2a9b094d6a68", 0o644),
    ("firmware/ath12k/WCN7850/hw2.0/m3.bin", FW_ROOT / "ath12k/WCN7850/hw2.0/m3.bin",
     "0e72f44df7defc269fe92dcea25d4d409046c04b77d41c510c52879b3dfc1055", 0o644),
    ("firmware/ath12k/WCN7850/hw2.0/board-2.bin", FW_ROOT / "ath12k/WCN7850/hw2.0/board-2.bin",
     "6a98237c743d864773a547e81e23f0c6dc721dcd7331926bee7381e2152e00fd", 0o644),
    ("firmware/qca/hmtbtfw20.tlv", FW_ROOT / "qca/hmtbtfw20.tlv",
     "e757354efe4af4260b47ca98da9023e8d90120f3652e836dfb2b72c5d9fb2720", 0o644),
    ("firmware/qca/hmtnv20.bin", FW_ROOT / "qca/hmtnv20.bin",
     "8c54ce84da45b71d8d5ec4063cd3d508a4083e0dd0dfb9e11fb7baed383a51e4", 0o644),
    ("firmware/qcom/sm8550/sheng/vpu30_4v.mbn", FW_ROOT / "qcom/sm8550/sheng/vpu30_4v.mbn",
     "56c41b7b28694d261af67db40fa64a6f7076709171876fcc3abf0ce411506edb", 0o644),
]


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


def upsert(entries: list[tuple[str, int, bytes]], name: str, mode: int, data: bytes) -> None:
    for i, (k, _, _) in enumerate(entries):
        if k == name:
            entries[i] = (name, mode, data)
            return
    entries.append((name, mode, data))


def main() -> None:
    bak_a = RUNTIME / "gpuaddon.bin.orig-bk30"
    bak_t = RUNTIME / "owner-trust.bundle.orig-bk30"
    if not bak_a.exists():
        shutil.copy2(ADDON, bak_a)
    if not bak_t.exists():
        shutil.copy2(TRUST, bak_t)

    entries = parse_ngpuadd2(ADDON.read_bytes())
    print(f"Loaded {len(entries)} existing NGPUADD2 entries")

    for rel, src, want_sha, mode in PINNED_FW:
        body = src.read_bytes()
        got = hashlib.sha256(body).hexdigest()
        if got != want_sha:
            raise SystemExit(f"SHA256 mismatch for {rel}: got {got}, want {want_sha}")
        upsert(entries, rel, mode, body)
        print(f"Staged {rel} ({len(body)} B)")

    cdhashes: list[str] = []
    with tempfile.TemporaryDirectory(prefix="nuwa-2b-bt-") as td:
        tdir = pathlib.Path(td)
        tdir.chmod(0o777)
        # Fetch built 24A446 BT userland from macos-vm
        subprocess.run(
            ["su", "-", "wh1stl3", "-c",
             f"scp -r {SSH_HOST}:{REMOTE_BT}/bin {SSH_HOST}:{REMOTE_BT}/lib {SSH_HOST}:{REMOTE_BT}/report.json {tdir}/"],
            check=True,
        )
        rep = json.loads((tdir / "report.json").read_text())
        marker = json.dumps(
            {
                "native_input_sha256": "cfd94854d0a2efd3ca4a2de6e55349f43fd0d274a4b8bfa9937f29d9f7208cb1",
                "files": {k: v["sha256"] for k, v in rep["files"].items()},
            },
            sort_keys=True,
        ).encode() + b"\n"

        for src_rel, dst_rel, mode in (
            ("bin/BlueTool", "bluetooth-bin/BlueTool", 0o755),
            ("bin/bluetoothd", "bluetooth-bin/bluetoothd", 0o755),
            ("lib/QcaBTType0.dylib", "bluetooth-lib/QcaBTType0.dylib", 0o755),
        ):
            data = (tdir / src_rel).read_bytes()
            upsert(entries, dst_rel, mode, data)
            h = rep["files"][src_rel]["cdhash"]
            cdhashes.append(h)
            print(f"Staged {dst_rel} ({len(data)} B, CDHash={h})")
        upsert(entries, "bluetooth-bin/QcaBluetooth.runtime", 0o644, marker)
        print(f"Staged bluetooth-bin/QcaBluetooth.runtime ({len(marker)} B)")

    write_ngpuadd2(ADDON, entries)

    # Append missing CDHashes to owner-trust.bundle
    tc_raw = TRUST.read_bytes()
    missing = [h for h in cdhashes if bytes.fromhex(h) not in tc_raw]
    for h in missing:
        tmp = TRUST.with_suffix(".bundle.tmp")
        subprocess.run([sys.executable, str(TRUST_HELPER), str(TRUST), str(tmp), h], check=True)
        tmp.replace(TRUST)
        print(f"Appended CDHash {h} to owner-trust.bundle")
    if not missing:
        print("All BT CDHashes already present in owner-trust.bundle")

    print(f"DONE entries={len(entries)}")
    print(f"gpuaddon.bin       size={ADDON.stat().st_size} sha256={hashlib.sha256(ADDON.read_bytes()).hexdigest()}")
    print(f"owner-trust.bundle size={TRUST.stat().st_size} sha256={hashlib.sha256(TRUST.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
