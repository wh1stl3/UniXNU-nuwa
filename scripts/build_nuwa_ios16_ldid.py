#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build 4 KiB-signed /usr/lib/libunixnu-ldid.dylib for nuwa iOS 16 (20H392) on macos-vm.

Adapted from UniXNU-upstream/scripts/appsync/signer.py (BSD-2-Clause-Patent) using
pinned Procursus ldid + libplist + OpenSSL sources and ldid-library.cpp (AGPL-3.0-or-later).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UPSTREAM_APPSYNC = ROOT.parent.parent / "UniXNU-upstream" / "scripts" / "appsync"
DEFAULT_OUTPUT = ROOT / "out" / "gpu-ios16-20261214" / "appsync-ldid" / "libunixnu-ldid.dylib"

REMOTE_BUILD = r"""#!/usr/bin/env python3
from __future__ import annotations
import concurrent.futures
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

work_in = Path(sys.argv[1])
sdk = sys.argv[2]
out_dylib = Path(sys.argv[3])
sources_json = json.loads((work_in / "signer-sources.json").read_text())

LIBRARY = "libunixnu-ldid.dylib"
INSTALL_NAME = "/usr/lib/" + LIBRARY
EXPORT = "_unixnu_ldid_sign_bundle"
TARGET = "arm64-apple-ios16.0"

OPENSSL_CONFIG = '''my %targets = (
    "unixnu-ios" => {
        inherit_from     => [ "ios-common" ],
        cflags           => add("-fno-common -miphoneos-version-min=16.0"),
        lib_cppflags     => add("-DL_ENDIAN"),
        bn_ops           => "SIXTY_FOUR_BIT_LONG RC4_CHAR",
    },
);
'''

def sha(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()

def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, **kwargs)

cache = Path.home() / ".cache" / "nuwa-appsync-signer"
cache.mkdir(parents=True, exist_ok=True)
identity = dict(
    sources=sources_json,
    wrapper=sha(work_in / "ldid-library.cpp"),
    ldid_patch=sha(work_in / "ldid-adhoc.patch"),
    sdk=sdk,
    target=TARGET,
    compiler=subprocess.check_output(["xcrun", "clang", "--version"], text=True),
)
key = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:16]
dest = cache / key
cached_lib = dest / LIBRARY
report = dest / "build.json"

if report.is_file() and cached_lib.is_file() and json.loads(report.read_text()).get("sha256") == sha(cached_lib):
    out_dylib.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(cached_lib, out_dylib)
    out_dylib.chmod(0o755)
    print(f"CACHED {out_dylib} ({out_dylib.stat().st_size} B)")
    sys.exit(0)

archives = cache / "sources"
archives.mkdir(exist_ok=True)

def fetch(item):
    name, record = item
    archive = archives / (record["directory"] + ".tar.gz")
    if not archive.is_file():
        with urllib.request.urlopen(record["url"], timeout=120) as resp:
            data = resp.read()
        if hashlib.sha256(data).hexdigest() != record["sha256"]:
            raise ValueError(f"source archive digest mismatch: {name}")
        archive.write_bytes(data)
    if sha(archive) != record["sha256"]:
        raise ValueError(f"source archive digest mismatch: {name}")
    return name, archive

with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
    fetched = dict(pool.map(fetch, sources_json.items()))

dest.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(prefix="build-", dir=dest) as tmp:
    work = Path(tmp)
    sources = {}
    for name, archive in fetched.items():
        with tarfile.open(archive) as tar:
            tar.extractall(work)
        sources[name] = work / sources_json[name]["directory"]

    flags = ["-target", TARGET, "-miphoneos-version-min=16.0", "-isysroot", sdk, "-O2"]
    crypto_key = hashlib.sha256(
        json.dumps([sources_json["openssl"], sdk, TARGET, OPENSSL_CONFIG, identity["compiler"]]).encode()
    ).hexdigest()[:16]
    crypto = cache / ("crypto-" + crypto_key)
    crypto_rec = crypto / "sha256"
    if not (crypto_rec.is_file() and (crypto / "libcrypto.a").is_file() and crypto_rec.read_text() == sha(crypto / "libcrypto.a")):
        bdir = work / "crypto"
        bdir.mkdir()
        conf = bdir / "unixnu-ios.conf"
        conf.write_text(OPENSSL_CONFIG)
        env = dict(os.environ, CC="xcrun clang", CFLAGS=" ".join(flags), AR="xcrun ar", RANLIB="xcrun ranlib")
        run("perl", sources["openssl"] / "Configure", f"--config={conf}", "unixnu-ios",
            "no-shared", "no-tests", "no-apps", "no-asm", "no-module", "no-engine",
            f"--prefix={bdir / 'install'}", cwd=bdir, env=env)
        run("make", f"-j{min(os.cpu_count() or 4, 8)}", "build_libs", cwd=bdir, env=env)
        crypto.mkdir(exist_ok=True)
        shutil.copytree(sources["openssl"] / "include", crypto / "include", dirs_exist_ok=True)
        shutil.copytree(bdir / "include", crypto / "include", dirs_exist_ok=True)
        shutil.copyfile(bdir / "libcrypto.a", crypto / "libcrypto.a")
        crypto_rec.write_text(sha(crypto / "libcrypto.a"))

    plist = sources["libplist"]
    cfg = work / "config.h"
    cfg.write_text("\n".join("#define " + n + " 1" for n in (
        "HAVE_STRDUP", "HAVE_STRNDUP", "HAVE_STRERROR", "HAVE_GMTIME_R", "HAVE_LOCALTIME_R",
        "HAVE_TIMEGM", "HAVE_STRPTIME", "HAVE_MEMMEM", "HAVE_TM_TM_GMTOFF", "HAVE_TM_TM_ZONE",
        "__LITTLE_ENDIAN__")) + '\n#define PACKAGE_VERSION "2.7.0"\n')
    objs = []
    for src in sorted((plist / "src").glob("*.c")) + sorted((plist / "libcnary").glob("*.c")):
        obj = work / (src.stem + ".o")
        run("xcrun", "clang", *flags, "-DHAVE_CONFIG_H", "-DLIBPLIST_STATIC", "-I", work,
            "-I", plist / "include", "-I", plist / "src", "-I", plist / "libcnary/include", "-c", src, "-o", obj)
        objs.append(obj)
    run("xcrun", "ar", "rcs", work / "libplist.a", *objs)

    ldid = sources["ldid"]
    run("patch", "-p1", "-i", work_in / "ldid-adhoc.patch", cwd=ldid)
    run("xcrun", "clang++", *flags, "-std=c++11", "-fvisibility=hidden", '-DLDID_VERSION="UniXNU-af86971"',
        "-I", ldid, "-I", crypto / "include", "-I", plist / "include",
        "-c", work_in / "ldid-library.cpp", "-o", work / "ldid-library.o")
    run("xcrun", "clang++", *flags, "-dynamiclib", work / "ldid-library.o", crypto / "libcrypto.a",
        work / "libplist.a", "-install_name", INSTALL_NAME, f"-Wl,-exported_symbol,{EXPORT}",
        "-Wl,-dead_strip", "-o", work / LIBRARY)
    exported = subprocess.check_output(["xcrun", "nm", "-gU", "-j", str(work / LIBRARY)], text=True).split()
    if exported != [EXPORT]:
        raise ValueError(f"signer library exports more than {EXPORT}: {exported}")
    run("xcrun", "strip", "-x", work / LIBRARY)
    run("codesign", "--force", "--sign", "-", "--pagesize", "4096", "--digest-algorithm", "sha256",
        "--timestamp=none", "--identifier", "org.unixnu.ldid", work / LIBRARY)
    run("codesign", "--verify", "--strict", work / LIBRARY)

    shutil.copyfile(work / LIBRARY, cached_lib)
    cached_lib.chmod(0o755)
    # Keep relinkable objects for LGPL/AGPL compliance
    shutil.copyfile(work / "libplist.a", dest / "libplist.a")
    shutil.copyfile(work / "ldid-library.o", dest / "ldid-library.o")
    shutil.copyfile(crypto / "libcrypto.a", dest / "libcrypto.a")
    report.write_text(json.dumps(dict(identity, sha256=sha(cached_lib)), indent=2) + "\n")

out_dylib.parent.mkdir(parents=True, exist_ok=True)
shutil.copyfile(cached_lib, out_dylib)
out_dylib.chmod(0o755)
print(f"BUILT {out_dylib} ({out_dylib.stat().st_size} B)")
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    ap.add_argument("--ssh-host", default="macos-vm")
    ap.add_argument("--sdk-path", default="/Users/wh1stl3/sdks/iPhoneOS16.5.sdk")
    args = ap.parse_args()

    use_win_ssh = (os.name == "nt") or ("microsoft" in platform.release().lower() and shutil.which("ssh.exe"))
    ssh = "ssh.exe" if use_win_ssh else "ssh"
    scp = "scp.exe" if use_win_ssh else "scp"

    def to_scp(p: Path) -> str:
        s = str(p.resolve())
        if use_win_ssh and os.name != "nt" and s.startswith("/mnt/") and len(s) > 6:
            return f"{s[5].upper()}:{s[6:].replace('/', chr(92))}"
        return s

    rdir = f"/tmp/nuwa-ldid-{os.getpid()}"
    subprocess.check_call([ssh, "-o", "BatchMode=yes", args.ssh_host, f"mkdir -p {rdir}"])
    tmp_base = Path("/mnt/c/Users/Administrator/AppData/Local/Temp")
    try:
        with tempfile.TemporaryDirectory(dir=tmp_base if tmp_base.is_dir() else None) as td:
            tdp = Path(td)
            script = tdp / "build_ldid.py"
            script.write_text(REMOTE_BUILD, encoding="utf-8")
            for f in ("signer-sources.json", "ldid-library.cpp", "ldid-adhoc.patch"):
                subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(UPSTREAM_APPSYNC / f), f"{args.ssh_host}:{rdir}/{f}"])
            subprocess.check_call([scp, "-o", "BatchMode=yes", to_scp(script), f"{args.ssh_host}:{rdir}/build_ldid.py"])
            subprocess.check_call([ssh, "-o", "BatchMode=yes", args.ssh_host,
                                   f"python3 {rdir}/build_ldid.py {rdir} {args.sdk_path} {rdir}/libunixnu-ldid.dylib"])
            args.output.parent.mkdir(parents=True, exist_ok=True)
            subprocess.check_call([scp, "-o", "BatchMode=yes", f"{args.ssh_host}:{rdir}/libunixnu-ldid.dylib", to_scp(args.output)])
    finally:
        subprocess.run([ssh, "-o", "BatchMode=yes", args.ssh_host, f"rm -rf {rdir}"], check=False)

    data = args.output.read_bytes()
    zsize = len(zlib.compress(data, 9))
    print(f"libunixnu-ldid.dylib: raw={len(data)} B, zlib={zsize} B, sha256={hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
