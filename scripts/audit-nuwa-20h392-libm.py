#!/usr/bin/env python3
"""Read-only 20H392 Libm closure and candidate pool evidence."""
import hashlib
import json
import struct
import sys
import tomllib
from pathlib import Path

base = Path("/mnt/d/Code/PortingiOS/UniXNU")
for filename, expected in {
    "native_prelink.py": "a2da7ea8a4431f6c26418ecab9be718c0fbd2f0aa2334ba8d32c2270d2ac81dc",
    "emit_prelink.py": "c3eddb81759dd4511c2f77a6fc3f2cf22282f29bd3688ded7855599d98405439",
}.items():
    if hashlib.sha256((base / "kits/XnuPrelink" / filename).read_bytes()).hexdigest() != expected:
        raise ValueError(f"Tool input changed: {filename}")
sys.path.insert(0, str(base / "kits/XnuPrelink"))
from native_prelink import backed_offset, macho, unserialize_xml
from emit_prelink import pc_relative_target

data = (base / "out/ipsw/20H392/kernelcache.decompressed").read_bytes()
digest = hashlib.sha256(data).hexdigest()
if digest != "2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221":
    raise ValueError("20H392 donor hash differs")
parent = macho(data)["segments"]
info = next(s for s in parent if s["name"] == "__PRELINK_INFO")
off = backed_offset(parent, info["va"], info["filesize"], len(data))
metadata = unserialize_xml(data[off:off + info["filesize"]])
entries = {e["CFBundleIdentifier"]: e for e in metadata["_PrelinkInfoDictionary"]}
names = ["com.apple.iokit.IOMobileGraphicsFamily", "com.apple.iokit.IOAVFamily", "com.apple.kec.Libm"]
for a, b in zip(names, names[1:]):
    if b not in entries[a]["OSBundleLibraries"]:
        raise ValueError(f"Missing dependency edge {a} -> {b}")
for name in names:
    e = entries[name]
    print(json.dumps({"module": name, "version": e["CFBundleVersion"],
                      "load": hex(e["_PrelinkExecutableLoadAddr"]),
                      "dependencies": e["OSBundleLibraries"]}, sort_keys=True))
board = tomllib.loads((Path(__file__).resolve().parents[1] / "board.toml").read_text())
roots = board["os_overrides"]["ios-16.7.16-20H392"]["kernel"]["prelink"]["roots"]
def closure(seeds):
    seen, missing, pending = set(), set(), list(seeds)
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        if name not in entries:
            missing.add(name)
            continue
        pending.extend(entries[name].get("OSBundleLibraries", {}))
    return seen, missing
before, missing_before = closure(roots)
after, missing_after = closure(roots + [names[0]])
if missing_after or after - before != set(names):
    raise ValueError("Unexpected donor metadata closure")
print(json.dumps({"baseline_closure_count": len(before), "display_closure_count": len(after),
                  "added": sorted(after - before), "missing_before": sorted(missing_before),
                  "missing_after": sorted(missing_after)}))

e = entries[names[-1]]
module = macho(data, backed_offset(parent, e["_PrelinkExecutableLoadAddr"], 32, len(data)))
text = next(s for s in module["segments"] if s["name"] == "__TEXT_EXEC")
at = backed_offset(parent, text["va"], text["filesize"], len(data))
blob = data[at:at + text["filesize"]]
# Candidate bounds from the previously recorded RET / next function evidence;
# the hash and references below are independently recomputed from this donor.
start, end = 0xfffffff005b8c054, 0xfffffff005b8c51c
lo, hi = start - text["va"], end - text["va"]
pool = blob[lo:hi]
if (len(pool) != 1224 or hashlib.sha256(pool).hexdigest() !=
        "12d22dca8e3a79e476ab128f73e28f630bf902d5189ed1d5317589930c0c8622" or
        blob[lo-4:lo] != bytes.fromhex("c0035fd6") or
        blob[hi:hi+12] != bytes.fromhex("00000000fd7bbfa9fd030091") or blob.count(pool) != 1):
    raise ValueError("Candidate identity or boundaries differ")
print(json.dumps({"text_va": hex(text["va"]), "text_size": text["filesize"],
                  "start": hex(start), "end_exclusive": hex(end), "size": len(pool),
                  "prefix": pool[:16].hex(), "sha256": hashlib.sha256(pool).hexdigest(),
                  "previous": blob[lo-4:lo].hex(), "following": blob[hi:hi+12].hex(),
                  "occurrences": blob.count(pool)}))
refs = []
for i in range(0, len(blob) - 3, 4):
    if lo <= i < hi:
        continue
    word, = struct.unpack_from("<I", blob, i)
    target = pc_relative_target(word, text["va"] + i)
    if target and not target[1] and start <= target[0] < end:
        refs.append({"pc": hex(text["va"] + i), "word": hex(word), "target": hex(target[0])})
print(json.dumps({"libm_pc_relative_references_or_branches_into_candidate": refs}))
