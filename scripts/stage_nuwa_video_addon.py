#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage verified sheng vpu30_4v.mbn into kernel.macho.gpuaddon (NGPUADD2)."""
import hashlib
import shutil
import struct
import zlib
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
ADDON = DEVICE / "out/gpu-ios16-20261214/kernel.macho.gpuaddon"
FW_SRC = DEVICE / ".cache/firmware/qcom/sm8550/sheng/vpu30_4v.mbn"
FW_SHA256 = "56c41b7b28694d261af67db40fa64a6f7076709171876fcc3abf0ce411506edb"
FW_ENTRY = "firmware/qcom/sm8550/sheng/vpu30_4v.mbn"


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b if rem == 0 else b + b"\x00" * (8 - rem)


def main() -> None:
    fw_bytes = FW_SRC.read_bytes()
    actual = hashlib.sha256(fw_bytes).hexdigest()
    if actual != FW_SHA256:
        raise SystemExit(f"vpu30_4v.mbn sha256 mismatch: {actual} != {FW_SHA256}")

    bak = ADDON.with_suffix(".gpuaddon.pre_vpu.bak")
    if not bak.exists():
        shutil.copy2(ADDON, bak)

    data = ADDON.read_bytes()
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
    assert magic == b"NGPUADD2" and flags == 0 and total == len(data)
    files: list[tuple[str, int, bytes]] = []
    seen = False
    at = 24
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        assert len(body) == fsize
        at += (packed + 7) & ~7
        if name == FW_ENTRY:
            files.append((name, 0o644, fw_bytes))
            seen = True
        else:
            files.append((name, fmode, body))
    if not seen:
        files.append((FW_ENTRY, 0o644, fw_bytes))

    body_out = bytearray()
    for name, fmode, body in files:
        nb = name.encode() + b"\x00"
        comp = zlib.compress(body, 9)
        body_out += struct.pack("<IIQQ", len(nb), fmode, len(body), len(comp))
        body_out += pad8(nb)
        body_out += pad8(comp)
    out = struct.pack("<8sIIQ", b"NGPUADD2", len(files), 0, 24 + len(body_out)) + bytes(body_out)
    tmp = ADDON.with_suffix(".gpuaddon.tmp")
    tmp.write_bytes(out)
    tmp.replace(ADDON)
    new_sha = hashlib.sha256(out).hexdigest()
    print(f"staged {FW_ENTRY} ({len(fw_bytes)} B); entries={len(files)} size={len(out)} sha256={new_sha}")


if __name__ == "__main__":
    main()
