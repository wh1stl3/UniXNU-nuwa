#!/usr/bin/env python3
"""Re-sign a decrypted iOS .ipa or .app with 4 KiB pages on macos-vm for nuwa AppSync.

Usage:
  python3 scripts/resign_ipa_4k.py input.ipa output-4k.ipa [--ssh-host macos-vm]
"""
from __future__ import annotations

import argparse
import os
import platform
import posixpath
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REMOTE_HELPER = r"""#!/usr/bin/env python3
from __future__ import annotations
import os, plistlib, shutil, subprocess, sys, tempfile, zipfile
from pathlib import Path

in_path = Path(sys.argv[1])
out_path = Path(sys.argv[2])

def sign_one(target: Path, ent_file: Path | None = None) -> None:
    cmd = ["codesign", "--force", "--sign", "-", "--pagesize", "4096", "--timestamp=none"]
    if ent_file and ent_file.is_file():
        cmd += ["--entitlements", str(ent_file)]
    cmd.append(str(target))
    subprocess.check_call(cmd)

def extract_entitlements(target: Path, dst: Path) -> Path | None:
    r = subprocess.run(["codesign", "-d", "--entitlements", ":-", str(target)],
                       capture_output=True)
    if r.returncode == 0 and b"<plist" in r.stdout:
        dst.write_bytes(r.stdout[r.stdout.index(b"<plist"):] if not r.stdout.startswith(b"<?xml") else r.stdout)
        return dst
    return None

def resign_app_bundle(app_dir: Path, work: Path) -> None:
    # Remove obsolete provisioning profile & signature
    for stale in (app_dir / "embedded.mobileprovision", app_dir / "_CodeSignature"):
        if stale.is_dir():
            shutil.rmtree(stale)
        elif stale.exists():
            stale.unlink()
    # Recursively sign nested dylibs, frameworks, appexes bottom-up
    nested = []
    for root, dirs, files in os.walk(app_dir):
        rp = Path(root)
        for fn in files:
            p = rp / fn
            if p.suffix == ".dylib" and not p.is_symlink():
                nested.append((len(p.parts), p))
        for dn in dirs:
            p = rp / dn
            if p.suffix in (".framework", ".appex", ".plugin", ".xpc") and not p.is_symlink():
                nested.append((len(p.parts), p))
    for _, target in sorted(nested, key=lambda x: -x[0]):
        ent = extract_entitlements(target, work / f"ent_{abs(hash(str(target)))}.plist")
        sign_one(target, ent)
    ent = extract_entitlements(app_dir, work / "ent_main.plist")
    sign_one(app_dir, ent)
    subprocess.check_call(["codesign", "--verify", "--deep", "--strict", str(app_dir)])

with tempfile.TemporaryDirectory(prefix="nuwa_resign4k_") as td:
    work = Path(td)
    unpack = work / "unpack"
    unpack.mkdir()
    subprocess.check_call(["unzip", "-q", str(in_path), "-d", str(unpack)])
    payload = unpack / "Payload"
    apps = list(payload.glob("*.app")) if payload.is_dir() else []
    if not apps:
        raise SystemExit("No Payload/*.app found in IPA")
    for app in apps:
        resign_app_bundle(app, work)
    subprocess.check_call(["zip", "-qry", str(out_path), "Payload"], cwd=str(unpack))
print(f"RESIGN_4K_OK apps={[a.name for a in apps]} out={out_path}")
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input_ipa", type=Path)
    ap.add_argument("output_ipa", type=Path)
    ap.add_argument("--ssh-host", default="macos-vm")
    args = ap.parse_args()

    if not args.input_ipa.is_file():
        raise SystemExit(f"Input not found: {args.input_ipa}")

    use_win_ssh = (os.name == "nt") or ("microsoft" in platform.release().lower() and shutil.which("ssh.exe"))
    ssh = "ssh.exe" if use_win_ssh else "ssh"
    scp = "scp.exe" if use_win_ssh else "scp"
    def to_scp_src(p: Path) -> str:
        s = str(p.resolve())
        if use_win_ssh and os.name != "nt" and s.startswith("/mnt/") and len(s) > 6:
            return f"{s[5].upper()}:{s[6:].replace('/', chr(92))}"
        return s
    remote_dir = f"/tmp/nuwa-resign-{os.getpid()}"
    remote_helper = posixpath.join(remote_dir, "helper.py")
    remote_in = posixpath.join(remote_dir, "in.ipa")
    remote_out = posixpath.join(remote_dir, "out.ipa")

    args.output_ipa.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output_ipa.parent) as td:
        helper_local = Path(td) / "helper.py"
        helper_local.write_text(REMOTE_HELPER, encoding="utf-8", newline="\n")
        subprocess.check_call([ssh, "-o", "BatchMode=yes", args.ssh_host, f"mkdir -p {remote_dir}"])
        try:
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp_src(helper_local), f"{args.ssh_host}:{remote_helper}"])
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp_src(args.input_ipa), f"{args.ssh_host}:{remote_in}"])
            subprocess.check_call([
                ssh, "-o", "BatchMode=yes", args.ssh_host,
                f"python3 {remote_helper} {remote_in} {remote_out}",
            ])
            args.output_ipa.parent.mkdir(parents=True, exist_ok=True)
            subprocess.check_call([scp, "-o", "BatchMode=yes", f"{args.ssh_host}:{remote_out}", to_scp_src(args.output_ipa)])
        finally:
            subprocess.run([ssh, "-o", "BatchMode=yes", args.ssh_host, f"rm -rf {remote_dir}"], check=False)
    print(f"Wrote 4 KiB-signed IPA -> {args.output_ipa} ({args.output_ipa.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
