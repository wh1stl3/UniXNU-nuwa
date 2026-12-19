#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build and stage the iOS 16.7.16 (20H392) userland AppSync suite for nuwa.

Adapted from UniXNU-upstream/scripts/appsync/macho.py and
pubglite55-UniXNU-nuwa/scripts/build-appsync.py (BSD-2-Clause-Patent).
Compiles UniXNUAppSync.dylib and unixnu-appinst (package/appsync/, GPL-3.0-or-later)
on macos-vm for arm64 (non-PAC) iOS 16 with 4 KiB code signatures, re-routes
Foundation in 20H392 installd, MobileInstallationHelperService, and SpringBoard
to /usr/lib/UniXNUAppSync.dylib while preserving original identifiers and
entitlements, packs all 5 binaries into kernel.macho.gpuaddon, and appends their
SHA-256 CDHashes to kernel.macho.trustcache.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import platform
import plistlib
import posixpath
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from patch_nuwa_ios16_bluetoothd import extract_cdhash_sha256_20, update_gpuaddon

ROOT = Path(__file__).resolve().parent.parent
APPSYNC_SRC = ROOT / "package" / "appsync"
OUT_DIR = ROOT / "out" / "gpu-ios16-20261214"
TRUST_SCRIPT = ROOT.parent.parent / "UniXNU" / "scripts" / "trust-append-module.py"

DYLIB_PATH = "/usr/lib/UniXNUAppSync.dylib"
FOUNDATION = b"/System/Library/Frameworks/Foundation.framework/Foundation"

DEFAULT_INPUTS = {
    "installd": Path("/var/tmp/bins-20h392/installd"),
    "helper": Path("/var/tmp/bins-20h392/MobileInstallationHelperService"),
    "springboard": ROOT.parent / "out" / "bins-20h392" / "SpringBoard",
}

EXPECTED_SHA256_PREFIX = {
    "installd": "a4c8fe2b03bfa58a",
    "helper": "e457accd64db6683",
    "springboard": "ea835980610a9559",
}

ADDON_TARGETS = {
    "installd": "appsync/libexec/installd",
    "helper": "appsync/helper/com.apple.MobileInstallationHelperService",
    "springboard": "appsync/springboard/SpringBoard",
}


def patch_foundation_dylib(data: bytes, name: str, expected_prefix: str) -> bytes:
    """Replace Foundation LC_LOAD_DYLIB with adapter path in arm64 (non-PAC) Mach-O."""
    digest = hashlib.sha256(data).hexdigest()
    if not digest.startswith(expected_prefix):
        raise ValueError(f"OS executable SHA-256 {digest[:16]} != expected {expected_prefix}")
    if len(data) < 32:
        raise ValueError("truncated Mach-O header")
    magic, cpu, subtype, kind, count, size = struct.unpack_from("<6I", data)
    if (magic, cpu, subtype, kind) != (0xFEEDFACF, 0x100000C, 0, 2):
        raise ValueError(f"expected arm64 MH_EXECUTE (subtype=0), got {(magic, cpu, subtype, kind)!r}")
    end = 32 + size
    if end > len(data):
        raise ValueError("truncated load commands")
    at = 32
    replacements: list[tuple[int, int]] = []
    target_bytes = name.encode("ascii") + b"\x00"
    for _ in range(count):
        if at + 8 > end:
            raise ValueError("truncated load command")
        command, length = struct.unpack_from("<II", data, at)
        if length < 8 or length % 8 or at + length > end:
            raise ValueError("invalid load command size")
        if command in (0xC, 0x80000018, 0x8000001F, 0x80000023):
            if length < 24:
                raise ValueError("truncated LC_LOAD_DYLIB")
            offset = struct.unpack_from("<I", data, at + 8)[0]
            if not 24 <= offset < length:
                raise ValueError("invalid dependency name offset")
            dep = data[at + offset : at + length].split(b"\x00", 1)[0]
            if dep == name.encode("ascii"):
                raise ValueError("adapter dependency already present")
            if dep == FOUNDATION:
                if command != 0xC:
                    raise ValueError("Foundation is not a required LC_LOAD_DYLIB")
                replacements.append((at + offset, length - offset))
        at += length
    if at != end:
        raise ValueError("load command count differs from sizeofcmds")
    if len(replacements) != 1:
        raise ValueError(f"expected 1 Foundation dependency, found {len(replacements)}")
    start, slot_len = replacements[0]
    if len(target_bytes) > slot_len:
        raise ValueError(f"adapter path ({len(target_bytes)} B) exceeds slot ({slot_len} B)")
    out = bytearray(data)
    out[start : start + slot_len] = target_bytes.ljust(slot_len, b"\x00")
    return bytes(out)


def build_and_sign_on_macos(
    patched_bins: dict[str, bytes],
    orig_paths: dict[str, Path],
    out_dir: Path,
    ssh_host: str,
    sdk_path: str,
) -> dict[str, bytes]:
    use_win_ssh = (os.name == "nt") or ("microsoft" in platform.release().lower() and shutil.which("ssh.exe"))
    ssh = "ssh.exe" if use_win_ssh else "ssh"
    scp = "scp.exe" if use_win_ssh else "scp"

    def to_scp(p: Path) -> str:
        s = str(p.resolve())
        if use_win_ssh and os.name != "nt" and s.startswith("/mnt/") and len(s) > 6:
            return f"{s[5].upper()}:{s[6:].replace('/', chr(92))}"
        return s

    rdir = f"/tmp/nuwa-appsync-{os.getpid()}"
    subprocess.check_call([ssh, "-o", "BatchMode=yes", ssh_host, f"mkdir -p {rdir}/src {rdir}/out"])
    results: dict[str, bytes] = {}
    try:
        for fname in ("NuwaAppSync.m", "Signing.h", "Signing.m", "appinst.m"):
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(APPSYNC_SRC / fname), f"{ssh_host}:{rdir}/src/{fname}"])
        subprocess.check_call([ssh, "-o", "BatchMode=yes", ssh_host, f"mkdir -p {rdir}/src/IPAInstaller {rdir}/out/IPAInstaller.app"])
        for fname in ("main.m", "Info.plist"):
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(APPSYNC_SRC / "IPAInstaller" / fname), f"{ssh_host}:{rdir}/src/IPAInstaller/{fname}"])

        appinst_ent = out_dir / "appinst-entitlements.plist"
        appinst_ent.write_bytes(plistlib.dumps({
            "application-identifier": "org.unixnu.appinst",
            "platform-application": True,
            "com.apple.private.mobileinstall.allowedSPI": ["Install", "InstallForLaunchServices"],
            "com.apple.security.exception.mach-lookup.global-name": ["com.apple.mobile.installd"],
            "com.apple.lsapplicationworkspace.rebuildappdatabases": True,
            "com.apple.private.coreservices.canmaplsdatabase": True,
        }))
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(appinst_ent), f"{ssh_host}:{rdir}/appinst-ent.plist"])

        ipainst_ent = out_dir / "ipainstaller-entitlements.plist"
        ipainst_ent.write_bytes(plistlib.dumps({
            "application-identifier": "org.unixnu.ipainstaller",
            "platform-application": True,
            "com.apple.private.mobileinstall.allowedSPI": ["Install", "InstallForLaunchServices"],
            "com.apple.security.exception.mach-lookup.global-name": ["com.apple.mobile.installd"],
            "com.apple.private.security.no-sandbox": True,
        }))
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(ipainst_ent), f"{ssh_host}:{rdir}/ipainst-ent.plist"])

        for key in ("installd", "helper", "springboard"):
            p_orig = out_dir / f"{key}.orig"
            p_orig.write_bytes(orig_paths[key].read_bytes())
            p_pat = out_dir / f"{key}.patched"
            p_pat.write_bytes(patched_bins[key])
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(p_orig), f"{ssh_host}:{rdir}/{key}.orig"])
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(p_pat), f"{ssh_host}:{rdir}/{key}.patched"])

        lp_orig = OUT_DIR / "wifi-overlay" / "launchd.plist"
        lps_orig = OUT_DIR / "wifi-overlay" / "launchd.plist.sig"
        lp_data = plistlib.loads(lp_orig.read_bytes())
        ld = lp_data.setdefault("LaunchDaemons", {})
        ld["/System/Library/LaunchDaemons/org.unixnu.appinstd.plist"] = {
            "Label": "org.unixnu.appinstd",
            "ProgramArguments": ["/usr/libexec/unixnu-appinst", "--daemon", "18444"],
            "RunAtLoad": True,
            "KeepAlive": {"PathState": {"/usr/libexec/unixnu-appinst": True}},
            "ThrottleInterval": 5,
            "UserName": "root",
            "Umask": 0o77,
            "ProcessType": "Background",
        }
        lp_new = out_dir / "launchd.plist.new"
        lp_new.write_bytes(plistlib.dumps(lp_data, fmt=plistlib.FMT_BINARY))
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(lp_orig), f"{ssh_host}:{rdir}/launchd.plist.orig"])
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(lps_orig), f"{ssh_host}:{rdir}/launchd.plist.orig.sig"])
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(lp_new), f"{ssh_host}:{rdir}/out/launchd.plist"])

        remote_script = f"""#!/bin/bash
set -euo pipefail
SDK="{sdk_path}"
FLAGS=(-target arm64-apple-ios16.0 -miphoneos-version-min=16.0 -isysroot "$SDK" -fobjc-arc -O2 -Wall -Wextra -Werror -I"{rdir}/src" -framework Foundation)

xcrun clang "${{FLAGS[@]}}" -dynamiclib "{rdir}/src/NuwaAppSync.m" "{rdir}/src/Signing.m" \\
  -install_name {DYLIB_PATH} -Wl,-reexport_framework,Foundation \\
  -Wl,-compatibility_version,300.0.0 -Wl,-current_version,1979.104.5 \\
  -o "{rdir}/out/UniXNUAppSync.dylib"
codesign --force --sign - --pagesize 4096 --digest-algorithm sha256 --timestamp=none \\
  --identifier org.unixnu.appsync "{rdir}/out/UniXNUAppSync.dylib"
codesign --verify --strict "{rdir}/out/UniXNUAppSync.dylib"

xcrun clang "${{FLAGS[@]}}" "{rdir}/src/appinst.m" -o "{rdir}/out/unixnu-appinst"
codesign --force --sign - --pagesize 4096 --digest-algorithm sha256 --timestamp=none \\
  --identifier org.unixnu.appinst --entitlements "{rdir}/appinst-ent.plist" "{rdir}/out/unixnu-appinst"
codesign --verify --strict "{rdir}/out/unixnu-appinst"

cp "{rdir}/src/IPAInstaller/Info.plist" "{rdir}/out/IPAInstaller.app/Info.plist"
python3 - << 'ICONPY'
import struct, zlib
w, h = 120, 120
row = bytes([0]) + bytes([0x0A, 0x84, 0xFF]) * w
raw = row * h
def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
png = bytes([0x89, 80, 78, 71, 13, 10, 26, 10]) + chunk(b"IHDR", struct.pack(">2I5B", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
open("{rdir}/out/IPAInstaller.app/AppIcon60x60@2x.png", "wb").write(png)
ICONPY
xcrun clang -target arm64-apple-ios16.0 -miphoneos-version-min=16.0 -isysroot "$SDK" \\
  -fobjc-arc -O2 -Wall -Wextra -Werror -framework UIKit -framework Foundation -framework UniformTypeIdentifiers -lz \\
  "{rdir}/src/IPAInstaller/main.m" -o "{rdir}/out/IPAInstaller.app/IPAInstaller"
codesign --force --sign - --pagesize 4096 --digest-algorithm sha256 --timestamp=none \\
  --identifier org.unixnu.ipainstaller --entitlements "{rdir}/ipainst-ent.plist" "{rdir}/out/IPAInstaller.app"
codesign --verify --deep --strict "{rdir}/out/IPAInstaller.app"

python3 - << 'PY'
import plistlib, re, subprocess

for key in ("installd", "helper", "springboard"):
    orig = f"{rdir}/{{key}}.orig"
    pat = f"{rdir}/out/{{key}}"
    subprocess.check_call(["cp", f"{rdir}/{{key}}.patched", pat])
    subprocess.check_call(["chmod", "0755", pat])
    ent_raw = subprocess.check_output(["codesign", "-d", "--entitlements", ":-", orig], stderr=subprocess.DEVNULL)
    idx = ent_raw.find(b"<?xml")
    if idx < 0:
        idx = ent_raw.find(b"<plist")
    assert idx >= 0, f"no entitlements plist in {{key}}"
    ent_plist = ent_raw[idx:]
    ent_file = f"{rdir}/{{key}}.ent.plist"
    open(ent_file, "wb").write(ent_plist)
    orig_info = subprocess.check_output(["codesign", "-d", "--verbose=4", orig], stderr=subprocess.STDOUT, text=True)
    ident = re.search(r"^Identifier=(.+)$", orig_info, re.M).group(1)
    subprocess.check_call([
        "codesign", "--force", "--sign", "-", "--pagesize", "4096",
        "--digest-algorithm", "sha256", "--timestamp=none",
        "--preserve-metadata=identifier,entitlements,flags",
        "--identifier", ident, "--entitlements", ent_file, pat
    ])
    subprocess.check_call(["codesign", "--verify", "--strict", pat])
    new_info = subprocess.check_output(["codesign", "-d", "--verbose=4", pat], stderr=subprocess.STDOUT, text=True)
    assert re.search(r"^Identifier=(.+)$", new_info, re.M).group(1) == ident
    new_ent = subprocess.check_output(["codesign", "-d", "--entitlements", ":-", pat], stderr=subprocess.DEVNULL)
    nidx = new_ent.find(b"<?xml")
    if nidx < 0:
        nidx = new_ent.find(b"<plist")
    assert plistlib.loads(new_ent[nidx:]) == plistlib.loads(ent_plist), f"entitlements mismatch for {{key}}"
    print(f"Verified {{key}}: identifier={{ident}}, size={{len(open(pat,'rb').read())}}")

lp_info = subprocess.check_output(
    ["codesign", "-d", "--verbose=4", "--detached", f"{rdir}/launchd.plist.orig.sig", f"{rdir}/launchd.plist.orig"],
    stderr=subprocess.STDOUT, text=True
)
lp_ident = re.search(r"^Identifier=(.+)$", lp_info, re.M).group(1)
subprocess.check_call([
    "codesign", "--force", "--sign", "-", "--detached", f"{rdir}/out/launchd.plist.sig",
    "--pagesize", "4096", "--digest-algorithm", "sha256", "--timestamp=none",
    "-i", lp_ident, f"{rdir}/out/launchd.plist"
])
subprocess.check_call([
    "codesign", "--verify", "--strict", "--detached", f"{rdir}/out/launchd.plist.sig",
    f"{rdir}/out/launchd.plist"
])
print(f"Verified launchd.plist: identifier={{lp_ident}}, sig_size={{len(open(f'{rdir}/out/launchd.plist.sig','rb').read())}}")
PY
"""
        sh_local = out_dir / "build.sh"
        sh_local.write_bytes(remote_script.encode("utf-8"))
        subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(sh_local), f"{ssh_host}:{rdir}/build.sh"])
        subprocess.check_call([ssh, "-o", "BatchMode=yes", ssh_host, f"bash {rdir}/build.sh"])

        for name in ("UniXNUAppSync.dylib", "unixnu-appinst", "installd", "helper", "springboard", "launchd.plist", "launchd.plist.sig"):
            local_out = out_dir / f"{name}.signed"
            subprocess.check_call([scp, "-o", "BatchMode=yes", f"{ssh_host}:{rdir}/out/{name}", to_scp(local_out)])
            results[name] = local_out.read_bytes()
        for rel in ("IPAInstaller", "Info.plist", "AppIcon60x60@2x.png", "_CodeSignature/CodeResources"):
            local_out = out_dir / f"ipainst_{rel.replace('/', '_')}"
            subprocess.check_call([scp, "-o", "BatchMode=yes", f"{ssh_host}:{rdir}/out/IPAInstaller.app/{rel}", to_scp(local_out)])
            results[f"IPAInstaller.app/{rel}"] = local_out.read_bytes()
    finally:
        subprocess.run([ssh, "-o", "BatchMode=yes", ssh_host, f"rm -rf {rdir}"], check=False)
    return results


def extract_detached_cdhash_sha256_20(sig_blob: bytes) -> bytes:
    """Extract 20-byte SHA-256 CDHash from a detached Apple SuperBlob (0xFADE0CC0)."""
    magic, length, count = struct.unpack_from(">3I", sig_blob, 0)
    if magic != 0xFADE0CC0 or length > len(sig_blob):
        raise ValueError(f"unexpected SuperBlob header: magic={magic:#x}")
    for i in range(count):
        slot, off = struct.unpack_from(">2I", sig_blob, 12 + i * 8)
        if slot == 0:
            cd_magic, cd_len = struct.unpack_from(">2I", sig_blob, off)
            if cd_magic != 0xFADE0C02:
                raise ValueError(f"unexpected CodeDirectory magic: {cd_magic:#x}")
            return hashlib.sha256(sig_blob[off : off + cd_len]).digest()[:20]
    raise ValueError("CodeDirectory slot 0 not found in detached signature")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--installd", type=Path, default=DEFAULT_INPUTS["installd"])
    ap.add_argument("--helper", type=Path, default=DEFAULT_INPUTS["helper"])
    ap.add_argument("--springboard", type=Path, default=DEFAULT_INPUTS["springboard"])
    ap.add_argument("--ssh-host", default="macos-vm")
    ap.add_argument("--sdk-path", default="/Users/wh1stl3/sdks/iPhoneOS16.5.sdk")
    args = ap.parse_args()

    orig_paths = {"installd": args.installd, "helper": args.helper, "springboard": args.springboard}
    patched_bins = {
        key: patch_foundation_dylib(orig_paths[key].read_bytes(), DYLIB_PATH, EXPECTED_SHA256_PREFIX[key])
        for key in ("installd", "helper", "springboard")
    }

    tmp_base = Path("/mnt/c/Users/Administrator/AppData/Local/Temp")
    with tempfile.TemporaryDirectory(dir=tmp_base if tmp_base.is_dir() else None) as td:
        signed = build_and_sign_on_macos(patched_bins, orig_paths, Path(td), args.ssh_host, args.sdk_path)

    addon_path = OUT_DIR / "kernel.macho.gpuaddon"
    trust_path = OUT_DIR / "kernel.macho.trustcache"
    for p in (addon_path, trust_path):
        bak = p.with_suffix(p.suffix + ".pre-appsync.bak")
        if not bak.exists():
            shutil.copyfile(p, bak)

    ldid_path = OUT_DIR / "appsync-ldid" / "libunixnu-ldid.dylib"
    if not ldid_path.is_file():
        raise FileNotFoundError(f"Missing {ldid_path}; run scripts/build_nuwa_ios16_ldid.py first")
    ldid_bytes = ldid_path.read_bytes()

    entries = [
        ("appsync/lib/UniXNUAppSync.dylib", 0o755, signed["UniXNUAppSync.dylib"]),
        ("appsync/lib/libunixnu-ldid.dylib", 0o755, ldid_bytes),
        ("appsync/libexec/unixnu-appinst", 0o755, signed["unixnu-appinst"]),
        (ADDON_TARGETS["installd"], 0o755, signed["installd"]),
        (ADDON_TARGETS["helper"], 0o755, signed["helper"]),
        (ADDON_TARGETS["springboard"], 0o755, signed["springboard"]),
        ("appsync/applications/IPAInstaller.app/IPAInstaller", 0o755, signed["IPAInstaller.app/IPAInstaller"]),
        ("appsync/applications/IPAInstaller.app/Info.plist", 0o644, signed["IPAInstaller.app/Info.plist"]),
        ("appsync/applications/IPAInstaller.app/AppIcon60x60@2x.png", 0o644, signed["IPAInstaller.app/AppIcon60x60@2x.png"]),
        ("appsync/applications/IPAInstaller.app/_CodeSignature/CodeResources", 0o644, signed["IPAInstaller.app/_CodeSignature/CodeResources"]),
        ("xpc/launchd.plist", 0o644, signed["launchd.plist"]),
        ("xpc/launchd.plist.sig", 0o644, signed["launchd.plist.sig"]),
    ]
    cdhashes: list[str] = []
    for rel, mode, body in entries:
        update_gpuaddon(addon_path, rel, mode, body)
        if rel == "xpc/launchd.plist" or (rel.startswith("appsync/applications/") and not rel.endswith("/IPAInstaller")):
            continue
        if rel == "xpc/launchd.plist.sig":
            cdh = extract_detached_cdhash_sha256_20(body).hex()
        else:
            cdh = extract_cdhash_sha256_20(body).hex()
        cdhashes.append(cdh)
        print(f"CDHash {rel}: {cdh} ({len(body)} B)")

    trust_tmp = trust_path.with_suffix(".trustcache.tmp")
    subprocess.run(["python3", str(TRUST_SCRIPT), str(trust_path), str(trust_tmp), *cdhashes], check=True)
    trust_tmp.replace(trust_path)

    print(f"ADDON_SHA256={hashlib.sha256(addon_path.read_bytes()).hexdigest()}")
    print(f"TRUST_SHA256={hashlib.sha256(trust_path.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
