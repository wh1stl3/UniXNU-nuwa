#!/usr/bin/env python3
"""Pack nuwa Stage 3 (24A446 arm64e 4K) Apple ID / Anisette / FairPlay decrypt artifacts into gpuaddon.bin.

- Preserves every existing bk56 entry (NativeAdrenoMetal 24d1597, air-cache.nmpack, NuwaBacklightMode,
  Wi-Fi/BT/VPU firmware, bluetoothd, wpa_supplicant) without copying Apple system binaries.
- Adds:
    bluetooth-lib/libNuwaAppleID.dylib -> /usr/lib/libNuwaAppleID.dylib
    wifi-bin/redwood_anisetted         -> /usr/libexec/redwood_anisetted
    wifi-bin/redwood_fpdec             -> /usr/libexec/redwood_fpdec
    wifi-bin/nuwa-ldid                 -> /usr/libexec/nuwa-ldid
- Adds org.unixnu.anisetted (127.0.0.1:6969, zero boot network I/O, poll(-1)) into xpc/launchd.plist,
  serializes with Apple plutil binary1, detached-signs with 4K pagesize on macos-vm, and updates
  owner-trust.bundle, runtime/inputs.json, and profiles/nuwa-ios27/profile.json.
"""
import hashlib
import json
import pathlib
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

UPSTREAM = pathlib.Path("/mnt/d/Code/PortingiOS/UniXNU-upstream")
DEVICE = pathlib.Path("/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa")
RUNTIME = UPSTREAM / "out/nuwa/ios-27.0.1-24A446/nuwa_ios27/runtime"
ADDON = RUNTIME / "gpuaddon.bin"
TRUST = RUNTIME / "owner-trust.bundle"
INPUTS_JSON = RUNTIME / "inputs.json"
PROFILE_JSON = DEVICE / "profiles/nuwa-ios27/profile.json"
TRUST_HELPER = UPSTREAM / "scripts/trust-append-module.py"
STAGE3_DIR = DEVICE / ".cache/stage3-24a446"
SSH_HOST = "macos-vm"
REMOTE_DIR = "/tmp/nuwa-stage3-xpc-bk57"
LAUNCHD_REL = "xpc/launchd.plist"
LAUNCHD_SIG_REL = "xpc/launchd.plist.sig"
LAUNCHD_JOB_KEY = "/System/Library/LaunchDaemons/org.unixnu.anisetted.plist"

PACK_MAP = [
    ("libNuwaAppleID.dylib", "bluetooth-lib/libNuwaAppleID.dylib", 0o755),
    ("redwood_anisetted", "wifi-bin/redwood_anisetted", 0o755),
    ("redwood_fpdec", "wifi-bin/redwood_fpdec", 0o755),
    ("nuwa-ldid", "wifi-bin/nuwa-ldid", 0o755),
]

ANISETTED_JOB = {
    "Label": "org.unixnu.anisetted",
    "ProgramArguments": ["/usr/libexec/redwood_anisetted"],
    "RunAtLoad": True,
    "KeepAlive": True,
    "ThrottleInterval": 5,
    "ExitTimeOut": 3,
    "EnablePressuredExit": False,
    "ProcessType": "Adaptive",
    "UserName": "root",
    "StandardOutPath": "/private/var/anisetted.log",
    "StandardErrorPath": "/private/var/anisetted.log",
    "JetsamProperties": {
        "ActiveSoftMemoryLimit": 48,
        "InactiveHardMemoryLimit": 32,
        "JetsamMemoryLimit": 48,
        "JetsamPriority": 100,
    },
}


def pad8(b: bytes) -> bytes:
    rem = len(b) & 7
    return b if rem == 0 else b + b"\x00" * (8 - rem)


def parse_ngpuadd2(data: bytes):
    magic, count, flags, total = struct.unpack_from("<8sIIQ", data, 0)
    assert magic == b"NGPUADD2" and total == len(data), f"bad header: {magic!r} {total}!={len(data)}"
    entries = []
    at = 24
    for _ in range(count):
        plen, fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at : at + plen - 1].decode()
        at += (plen + 7) & ~7
        body = zlib.decompress(data[at : at + packed])
        assert len(body) == fsize, f"size mismatch {name}"
        at += (packed + 7) & ~7
        entries.append((name, fmode, body))
    return entries


def write_ngpuadd2(path: pathlib.Path, entries):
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


def ssh_prefix():
    import os
    if os.geteuid() == 0:
        return ["su", "-s", "/bin/bash", "wh1stl3", "-c"]
    return None


def run_ssh(cmd: str) -> str:
    pfx = ssh_prefix()
    if pfx:
        import shlex
        full = pfx + [f"ssh -o BatchMode=yes {SSH_HOST} {shlex.quote(cmd)}"]
    else:
        full = ["ssh", "-o", "BatchMode=yes", SSH_HOST, cmd]
    p = subprocess.run(full, capture_output=True, text=True)
    if p.returncode != 0:
        raise SystemExit(f"SSH failed ({p.returncode}):\n{p.stdout}\n{p.stderr}")
    return p.stdout + p.stderr


def run_scp(src: str, dst: str) -> None:
    pfx = ssh_prefix()
    if pfx:
        import shlex
        full = pfx + [f"scp -q {shlex.quote(src)} {shlex.quote(dst)}"]
    else:
        full = ["scp", "-q", src, dst]
    subprocess.run(full, check=True)


def main() -> int:
    manifest = json.loads((STAGE3_DIR / "manifest.json").read_text())
    cdhashes = {item["name"]: item["cd"]["cdhash"] for item in manifest["artifacts"]}
    for local_name, _, _ in PACK_MAP:
        assert (STAGE3_DIR / local_name).is_file(), f"missing {STAGE3_DIR / local_name}"
        assert len(cdhashes[local_name]) == 40

    entries = parse_ngpuadd2(ADDON.read_bytes())
    entry_map = {n: (m, b) for n, m, b in entries}
    for must in (
        "addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal",
        "addons/NativeAdrenoMetal.bundle/air-cache.nmpack",
        "addons/NativeAdrenoMetal.bundle/NuwaBacklightMode.dylib",
        "wifi-bin/unixnu-wpa_supplicant",
        "bluetooth-lib/QcaBTType0.dylib",
        LAUNCHD_REL,
        LAUNCHD_SIG_REL,
    ):
        assert must in entry_map, f"missing existing entry: {must}"

    # Merge org.unixnu.anisetted into launchd.plist
    orig_plist = plistlib.loads(entry_map[LAUNCHD_REL][1])
    merged = plistlib.loads(entry_map[LAUNCHD_REL][1])
    jobs = merged["LaunchDaemons"]
    orig_count = len(jobs)
    for k, v in orig_plist["LaunchDaemons"].items():
        if k != LAUNCHD_JOB_KEY:
            assert jobs[k] == v
    jobs[LAUNCHD_JOB_KEY] = ANISETTED_JOB
    print(f"launchd.plist jobs: {orig_count} -> {len(jobs)} (added/updated {LAUNCHD_JOB_KEY})")

    with tempfile.TemporaryDirectory(prefix="nuwa-s3pack-") as td:
        tdir = pathlib.Path(td)
        tdir.chmod(0o777)
        xml_lp = tdir / "launchd.xml.plist"
        bin_lp = tdir / "launchd.plist"
        sig_lp = tdir / "launchd.plist.sig"
        xml_lp.write_bytes(plistlib.dumps(merged, fmt=plistlib.FMT_XML, sort_keys=False))
        xml_lp.chmod(0o644)

        run_ssh(f"rm -rf {REMOTE_DIR} && mkdir -p {REMOTE_DIR}")
        run_scp(str(xml_lp), f"{SSH_HOST}:{REMOTE_DIR}/launchd.xml.plist")
        out = run_ssh(
            f"set -e; cd {REMOTE_DIR}; "
            "plutil -convert binary1 -o launchd.plist launchd.xml.plist; "
            "codesign --force --sign - --pagesize 4096 --digest-algorithm sha256 "
            "--identifier org.unixnu.wifi.launchd-cache --detached launchd.plist.sig launchd.plist; "
            "codesign --verify --strict --detached launchd.plist.sig launchd.plist; "
            "codesign -dvvv --detached launchd.plist.sig launchd.plist 2>&1"
        )
        lp_cdhash = None
        for line in out.splitlines():
            if line.startswith("CDHash="):
                lp_cdhash = line.split("=", 1)[1].strip()
                break
        assert lp_cdhash and len(lp_cdhash) == 40, f"launchd.plist CDHash parse failed:\n{out}"
        run_scp(f"{SSH_HOST}:{REMOTE_DIR}/launchd.plist", str(bin_lp))
        run_scp(f"{SSH_HOST}:{REMOTE_DIR}/launchd.plist.sig", str(sig_lp))
        assert plistlib.loads(bin_lp.read_bytes()) == merged
        print(f"Signed launchd.plist ({bin_lp.stat().st_size} B, sig={sig_lp.stat().st_size} B) CDHash={lp_cdhash}")

        # Rebuild entries preserving order, updating launchd + adding/replacing Stage 3 binaries
        replacements = {
            LAUNCHD_REL: (0o644, bin_lp.read_bytes()),
            LAUNCHD_SIG_REL: (0o644, sig_lp.read_bytes()),
        }
        for local_name, rel_name, fmode in PACK_MAP:
            replacements[rel_name] = (fmode, (STAGE3_DIR / local_name).read_bytes())

        new_entries = []
        seen = set()
        for n, m, b in entries:
            if n in replacements:
                new_entries.append((n, replacements[n][0], replacements[n][1]))
                seen.add(n)
            else:
                new_entries.append((n, m, b))
        for n, (m, b) in replacements.items():
            if n not in seen:
                new_entries.append((n, m, b))

        write_ngpuadd2(ADDON, new_entries)

        # Append all 5 CDHashes to owner-trust.bundle
        new_hashes = [lp_cdhash] + [cdhashes[local_name] for local_name, _, _ in PACK_MAP]
        tmp_trust = TRUST.with_suffix(".bundle.tmp")
        subprocess.run([sys.executable, str(TRUST_HELPER), str(TRUST), str(tmp_trust), *new_hashes], check=True)
        tmp_trust.replace(TRUST)
        ADDON.chmod(0o644)
        TRUST.chmod(0o644)

        addon_sha = hashlib.sha256(ADDON.read_bytes()).hexdigest()
        trust_sha = hashlib.sha256(TRUST.read_bytes()).hexdigest()
        print(f"UPDATED gpuaddon.bin: entries={len(new_entries)} size={ADDON.stat().st_size} B sha256={addon_sha}")
        print(f"UPDATED owner-trust.bundle: size={TRUST.stat().st_size} B sha256={trust_sha}")

        if INPUTS_JSON.is_file():
            inp = json.loads(INPUTS_JSON.read_text())
            if isinstance(inp.get("gpu_addon"), dict):
                inp["gpu_addon"]["sha256"] = addon_sha
                inp["gpu_addon"]["bytes"] = ADDON.stat().st_size
            if isinstance(inp.get("trust_cache"), dict):
                inp["trust_cache"]["sha256"] = trust_sha
                inp["trust_cache"]["bytes"] = TRUST.stat().st_size
            INPUTS_JSON.write_text(json.dumps(inp, indent=2) + "\n")

        prof = json.loads(PROFILE_JSON.read_text())

        def patch_sha(obj):
            if isinstance(obj, dict):
                p = obj.get("path", "")
                if isinstance(p, str):
                    if p.endswith("/gpuaddon.bin") and "sha256" in obj:
                        obj["sha256"] = addon_sha
                    elif p.endswith("/owner-trust.bundle") and "sha256" in obj:
                        obj["sha256"] = trust_sha
                for v in obj.values():
                    patch_sha(v)
            elif isinstance(obj, list):
                for v in obj:
                    patch_sha(v)

        patch_sha(prof)
        PROFILE_JSON.write_text(json.dumps(prof, indent=2) + "\n")
        print("Updated runtime/inputs.json and profiles/nuwa-ios27/profile.json")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
