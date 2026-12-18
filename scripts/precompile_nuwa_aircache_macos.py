#!/usr/bin/env python3
import hashlib
import json
import os
import subprocess
import sys
import zlib
from pathlib import Path

ROOT = Path.home() / "nuwa-nativemetal-ios16"
METALLIBS = ROOT / "metallibs"
MANIFEST = ROOT / "manifest-20h392.json"
STAGE = ROOT / "air-cache-stage"
PACK_OUT = ROOT / "out" / "air-cache.nmpack"
REPORT = ROOT / "precompile_report.json"
NM_TOOLS = ROOT / "UniXNU-NativeMetal" / "cpp" / "air-to-nir" / "tools"
MESA_SRC = Path.home() / "nuwa-gpu-ios16" / ".cache" / "mesa-work"
MESA_BLD = ROOT / "mesa-host"

entries = []
for p in sorted(METALLIBS.rglob("*.metallib")):
    if not p.is_file():
        continue
    data = p.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    rel = p.relative_to(ROOT).as_posix()
    entries.append({
        "path": "/" + p.relative_to(METALLIBS).as_posix(),
        "sha256": sha,
        "cas_relpath": rel,
        "bytes": len(data),
    })

MANIFEST.write_text(json.dumps({"entries": entries}, indent=2))
print(f"Manifest written: {len(entries)} metallibs -> {MANIFEST}")

cmd = [
    sys.executable,
    str(NM_TOOLS / "precompile_corpus.py"),
    "--manifest", str(MANIFEST),
    "--cache-dir", str(STAGE),
    "--report-json", str(REPORT),
    "--mesa-src", str(MESA_SRC),
    "--mesa-build", str(MESA_BLD),
    "--chip", "a740",
]
print("Running:", " ".join(cmd))
rc = subprocess.call(cmd)
print(f"precompile_corpus rc={rc}")

pack_cmd = [
    sys.executable,
    str(NM_TOOLS / "pack_air_cache.py"),
    "--stage-dir", str(STAGE),
    "--out", str(PACK_OUT),
]
subprocess.check_call(pack_cmd)
raw = PACK_OUT.read_bytes()
z = zlib.compress(raw, 6)
print(f"PACK_SUMMARY raw={len(raw)} ({len(raw)/1048576:.2f} MiB) zlib={len(z)} ({len(z)/1048576:.2f} MiB)")
