#!/usr/bin/env python3
"""Stage nuwa 4 KiB-signed unixnu-wpa_supplicant 2.12 + overlaid 20H392 launchd.plist into kernel.macho.gpuaddon & kernel.macho.trustcache."""
import hashlib
import plistlib
import struct
import subprocess
import sys
import zlib
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
OUT_DIR = DEVICE / "out/gpu-ios16-20261214"
WIFI_OVERLAY = OUT_DIR / "wifi-overlay"
ADDON = OUT_DIR / "kernel.macho.gpuaddon"
TRUST = OUT_DIR / "kernel.macho.trustcache"
TRUST_SCRIPT = DEVICE / "scripts/build_nuwa_audio_hal.py"


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b if rem == 0 else b + b"\x00" * (8 - rem)


def update_gpuaddon_many(addon_path: Path, replacements: list[tuple[str, int, bytes]]) -> None:
    data = addon_path.read_bytes()
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
    assert magic == b"NGPUADD2", f"unexpected magic {magic!r}"
    rep_map = {k: (m, b) for k, m, b in replacements}
    files: list[tuple[str, int, bytes]] = []
    seen: set[str] = set()
    at = 24
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        assert len(body) == fsize
        at += (packed + 7) & ~7
        if name in rep_map:
            m, b = rep_map[name]
            print(f"Replacing gpuaddon entry: {name} ({fsize} -> {len(b)} B)")
            files.append((name, m, b))
            seen.add(name)
        else:
            files.append((name, fmode, body))
    for k, m, b in replacements:
        if k not in seen:
            print(f"Adding gpuaddon entry: {k} ({len(b)} B, mode={oct(m)})")
            files.append((k, m, b))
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


def append_trustcache_cdhashes(tc_path: Path, cdhashes: list[str]) -> None:
    raw = tc_path.read_bytes()
    missing = [h for h in cdhashes if bytes.fromhex(h) not in raw]
    if not missing:
        print("All CDHashes already present in trustcache")
        return
    # Parse TRUST_SCRIPT to find the exact trustcache append helper path
    import re
    m = re.search(r'TRUST_SCRIPT\s*=\s*(.+)', TRUST_SCRIPT.read_text())
    # Fallback: find scripts/*trust* or append directly via UniXNU trustcache helper
    helper = None
    for cand in [
        DEVICE.parent.parent / "UniXNU/scripts/trust-append-module.py",
        DEVICE / "scripts/trust-append-module.py",
    ]:
        if cand.is_file():
            helper = cand
            break
    if helper is None:
        # Read exact line from build_nuwa_audio_hal.py
        for line in TRUST_SCRIPT.read_text().splitlines():
            if "TRUST_SCRIPT" in line and "=" in line:
                print("build_nuwa_audio_hal.py TRUST_SCRIPT:", line)
        raise SystemExit("trustcache append helper not found")
    cur = tc_path
    for h in missing:
        tmp = tc_path.with_suffix(".tc.tmp")
        subprocess.run([sys.executable, str(helper), str(cur), str(tmp), h], check=True)
        tmp.replace(tc_path)
        print(f"Appended CDHash {h} to {tc_path}")


def main() -> None:
    sup = WIFI_OVERLAY / "unixnu-wpa_supplicant"
    lp = WIFI_OVERLAY / "launchd.plist"
    lps = WIFI_OVERLAY / "launchd.plist.sig"
    assert sup.is_file() and lp.is_file() and lps.is_file(), "missing staged wifi-overlay files"

    conf_bytes = b"# Networks arrive from the native Wi-Fi control channel.\nap_scan=1\n"
    job_bytes = plistlib.dumps({
        "Label": "org.unixnu.wifi.supplicant",
        "ProgramArguments": [
            "/usr/libexec/unixnu-wpa_supplicant",
            "-Dsheng", "-ien0",
            "-c/private/var/ngpu/etc/wifi/wpa_supplicant.conf",
            "-q", "-s",
        ],
        "RunAtLoad": True,
        "KeepAlive": True,
        "ThrottleInterval": 3,
        "UserName": "root",
        "Umask": 0o77,
        "ProcessType": "Interactive",
    })

    update_gpuaddon_many(ADDON, [
        ("wifi-bin/unixnu-wpa_supplicant", 0o755, sup.read_bytes()),
        ("etc/wifi/wpa_supplicant.conf", 0o644, conf_bytes),
        ("daemons/org.unixnu.wifi.supplicant.plist", 0o644, job_bytes),
        ("xpc/launchd.plist", 0o644, lp.read_bytes()),
        ("xpc/launchd.plist.sig", 0o644, lps.read_bytes()),
    ])

    append_trustcache_cdhashes(TRUST, [
        "6770de77c0c3a342b3e1d6bd1ec7071df27cdd0a",
        "8c155a06a8048de527beb1bcbdd3ee5da9a46d6c",
    ])
    print("GPU_ADDON_SHA256 =", hashlib.sha256(ADDON.read_bytes()).hexdigest())
    print("GPU_TRUSTCACHE_SHA256 =", hashlib.sha256(TRUST.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
