#!/usr/bin/env python3
"""Build NuwaAudio.driver Mach-O bundle in WSL (no macOS VM required), extract its SHA-256 CDHash,
replace NuwaAudio.driver/NuwaAudio in kernel.macho.gpuaddon, and append its CDHash to kernel.macho.trustcache."""
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
AUDIO_DIR = ROOT / "package" / "audio"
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
      - __dyld_register_func_for_add_image
      - _dladdr
      - _dlopen
      - _dlsym
      - _getpagesize
      - _mach_absolute_time
      - _mach_task_self_
      - _mach_timebase_info
      - _memcmp
      - _memcpy
      - _memset
      - _mprotect
      - _nanosleep
      - _powf
      - _pthread_create
      - _pthread_detach
      - _pthread_mutex_lock
      - _pthread_mutex_unlock
      - _sqrtf
      - _strcmp
      - _strstr
      - _vm_protect
...
"""

CF_TBD = """--- !tapi-tbd
tbd-version: 4
targets: [ arm64-ios ]
install-name: '/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation'
current-version: 1971.0.0
compatibility-version: 150.0.0
exports:
  - targets: [ arm64-ios ]
    symbols:
      - _CFEqual
      - _CFRelease
      - _CFStringCreateWithCString
...
"""


def extract_cdhash(macho_path: Path) -> str:
    data = macho_path.read_bytes()
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IIIIIIII", data, 0)
    assert magic == 0xFEEDFACF, f"Not 64-bit Mach-O: {magic:#x}"
    off = 32
    cs_off = cs_sz = 0
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == 0x1D:  # LC_CODE_SIGNATURE
            cs_off, cs_sz = struct.unpack_from("<II", data, off + 8)
            break
        off += cmdsize
    assert cs_off and cs_sz, "No LC_CODE_SIGNATURE found"
    sb = data[cs_off : cs_off + cs_sz]
    sb_magic, _, count = struct.unpack_from(">III", sb, 0)
    assert sb_magic == 0xFADE0CC0, f"Bad SuperBlob magic: {sb_magic:#x}"
    for i in range(count):
        btype, boff = struct.unpack_from(">II", sb, 12 + i * 8)
        if btype == 0:  # CSSLOT_CODEDIRECTORY
            cd_magic, cd_len = struct.unpack_from(">II", sb, boff)
            assert cd_magic == 0xFADE0C02, f"Bad CodeDirectory magic: {cd_magic:#x}"
            cd_blob = sb[boff : boff + cd_len]
            return hashlib.sha256(cd_blob).digest()[:20].hex()
    raise RuntimeError("No CodeDirectory blob found")


def pad8(b: bytes) -> bytes:
    return b + bytes((-len(b)) % 8)


def update_gpuaddon(addon_path: Path, rel_name: str, mode: int, new_body: bytes) -> None:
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
        if name == rel_name or name.endswith("NuwaAudio.driver/NuwaAudio"):
            print(f"Replacing gpuaddon entry: {name} (old {fsize} B -> new {len(new_body)} B)")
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
        cf_tbd = tdir / "CoreFoundation.tbd"
        obj = tdir / "NuwaAudioDriver.o"
        out_bin = tdir / "NuwaAudio"
        sys_tbd.write_text(LIBSYSTEM_TBD, encoding="utf-8")
        cf_tbd.write_text(CF_TBD, encoding="utf-8")

        subprocess.run(
            [
                str(LLVM / "clang"),
                "-target", "arm64-apple-ios16.0",
                "-ffreestanding",
                "-fno-stack-protector",
                "-DNUWA_NO_SDK=1",
                "-I", str(AUDIO_DIR),
                "-O2", "-fPIC", "-fvisibility=hidden",
                "-Wall", "-Wno-four-char-constants",
                "-c", str(AUDIO_DIR / "NuwaAudioDriver.c"),
                "-o", str(obj),
            ],
            check=True,
        )
        subprocess.run(
            [
                "/usr/bin/ld64.lld-14",
                "-bundle",
                "-arch", "arm64",
                "-platform_version", "ios", "16.0", "16.0",
                "-adhoc_codesign",
                "-o", str(out_bin),
                str(obj),
                str(cf_tbd),
                str(sys_tbd),
            ],
            check=True,
        )
        cdhash = extract_cdhash(out_bin)
        print(f"Built NuwaAudio ({out_bin.stat().st_size} B), CDHash={cdhash}")

        overlay_bin = OUT_DIR / "audio-overlay" / "NuwaAudio.driver" / "NuwaAudio"
        shutil.copy2(out_bin, overlay_bin)
        shutil.copy2(out_bin, OUT_DIR / "NuwaAudio")
        os.chmod(overlay_bin, 0o755)

        addon = OUT_DIR / "kernel.macho.gpuaddon"
        update_gpuaddon(
            addon,
            "System/Library/Audio/Plug-Ins/HAL/NuwaAudio.driver/NuwaAudio",
            0o755,
            out_bin.read_bytes(),
        )
        print(f"Updated {addon} ({addon.stat().st_size} B)")

        tc = OUT_DIR / "kernel.macho.trustcache"
        if bytes.fromhex(cdhash) in tc.read_bytes():
            print(f"Trustcache already contains CDHash {cdhash}, skipping append")
        else:
            tc_tmp = OUT_DIR / "kernel.macho.trustcache.tmp"
            subprocess.run(
                [sys.executable, str(TRUST_SCRIPT), str(tc), str(tc_tmp), cdhash],
                check=True,
            )
            tc_tmp.replace(tc)
            print(f"Updated {tc} ({tc.stat().st_size} B)")


if __name__ == "__main__":
    main()
