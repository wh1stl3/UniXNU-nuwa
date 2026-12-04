#!/usr/bin/env python3
"""Isolated donor-closure observations; no output image or production change."""
from collections import Counter
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import struct

g = runpy.run_path(str(Path(__file__).with_name("audit-nuwa-20h392-libm.py")))
data, parent, entries = g["data"], g["parent"], g["entries"]
backed_offset, macho = g["backed_offset"], g["macho"]
metadata, roots = g["metadata"], g["roots"]
start, end = g["start"], g["end"]
import emit_prelink as emitter
import native_prelink

cli = argparse.ArgumentParser()
cli.add_argument("--native", type=Path)
args = cli.parse_args()

# Mirror plan's treatment of OSKernelResource, unlike plain metadata traversal.
selected, interfaces, pending = set(), set(), list(roots) + [g["names"][0]]
while pending:
    name = pending.pop()
    if name in selected or name in interfaces:
        continue
    e = entries[name]
    if e.get("OSKernelResource") is True:
        interfaces.add(name)
    else:
        selected.add(name)
        pending.extend(e.get("OSBundleLibraries") or {})
modules = {}
for name in sorted(selected):
    e = entries[name]
    if e.get("_PrelinkExecutableLoadAddr") is not None and e.get("_PrelinkExecutableSize"):
        modules[name] = macho(data, backed_offset(parent, e["_PrelinkExecutableLoadAddr"], 32, len(data)))
print(json.dumps({"selected_modules": len(modules), "codeless": sorted(selected - modules.keys()),
                  "interfaces": sorted(interfaces)}))

def inventory(raw):
    try:
        result = emitter.instruction_inventory(raw, parent, modules)
        return {"result": "accepted", "inventory": result}
    except ValueError as exc:
        return {"result": "refused", "error": str(exc)}

official = inventory(data)
print(json.dumps({"official_unchanged": official}))

# This fingerprint is installed in memory solely for a diagnostic comparison.
# It is never written to a tool, config, or image and does not approve a pool.
old = emitter.MATH_LITERAL_POOLS
emitter.MATH_LITERAL_POOLS = old + ((g["pool"][:16].hex(), len(g["pool"]),
                                     hashlib.sha256(g["pool"]).hexdigest()),)
candidate = inventory(data)
print(json.dumps({"candidate_simulation": candidate}))
changed_code = bytearray(data)
struct.pack_into("<I", changed_code, g["at"], 0x15ffffff)
unrelated = inventory(changed_code)
expected_code_site = hex(g["text"]["va"])
if unrelated["result"] != "refused" or expected_code_site not in unrelated["error"]:
    raise ValueError("Unrelated code branch not refused at injected site")
print(json.dumps({"unrelated_code_branch_mutation": unrelated}))
for offset in (g["at"] + g["lo"], g["at"] + g["hi"] - 1):
    changed = bytearray(data)
    changed[offset] ^= 1
    result = inventory(changed)
    if result["result"] != "refused":
        raise ValueError("Modified candidate was not refused")
    print(json.dumps({"candidate_byte_mutation_offset": hex(offset), "result": result}))

# The selected-module instruction scan omits only pools that the pinned scanner
# identifies by complete digest, plus the candidate in this in-memory experiment.
known = []
patterns = [(bytes.fromhex("982f8a42"), 256, emitter.SHA256_K_DIGEST, 0),
            (bytes.fromhex("0001000100010001"), 528, emitter.VECTOR_REPEAT_DIGEST, 64),
            (bytes(range(32, 24, -1)), 40, emitter.ADLER32_VECTOR_DIGEST, 0)]
patterns += [(bytes.fromhex(p), n, h, 0) for p, n, h in emitter.MATH_LITERAL_POOLS]
for name, mod in modules.items():
    for seg in mod["segments"]:
        if seg["name"] != "__TEXT_EXEC" or not seg["filesize"]:
            continue
        off = backed_offset(parent, seg["va"], seg["filesize"], len(data))
        blob = data[off:off + seg["filesize"]]
        for prefix, size, digest, prefix_offset in patterns:
            pos = 0
            while (pos := blob.find(prefix, pos)) >= 0:
                begin = pos - prefix_offset
                if begin >= 0 and begin % 4 == 0 and hashlib.sha256(blob[begin:begin+size]).hexdigest() == digest:
                    known.append((name, seg["va"] + begin, seg["va"] + begin + size))
                pos += 4
refs, branches = [], []
for name, mod in modules.items():
    for seg in mod["segments"]:
        if seg["name"] != "__TEXT_EXEC" or not seg["filesize"]:
            continue
        off = backed_offset(parent, seg["va"], seg["filesize"], len(data))
        for i in range(0, seg["filesize"] - 3, 4):
            pc = seg["va"] + i
            if any(n == name and lo <= pc < hi for n, lo, hi in known):
                continue
            word, = struct.unpack_from("<I", data, off + i)
            decoded = emitter.pc_relative_target(word, pc)
            if not decoded or decoded[1] or not start <= decoded[0] < end:
                continue
            item = {"module": name, "pc": hex(pc), "word": hex(word), "target": hex(decoded[0])}
            branch = (word & 0x7c000000 == 0x14000000 or word & 0xff000010 == 0x54000000 or
                      word & 0x7e000000 in (0x34000000, 0x36000000))
            (branches if branch else refs).append(item)
packed = metadata["_PrelinkLinkKASLROffsets"]
count, = struct.unpack_from("<I", packed)
if len(packed) != 4 + count * 4:
    raise ValueError("Invalid relocation table")
offsets = struct.unpack_from(f"<{count}I", packed, 4)
if len(offsets) != len(set(offsets)):
    raise ValueError("Duplicate relocation sites")
base = next(s["va"] for s in parent if s["name"] == "__PRELINK_TEXT")
hits = []
for offset in offsets:
    site = base + offset
    pos = backed_offset(parent, site, 8, len(data))
    target, = struct.unpack_from("<Q", data, pos)
    if start <= target < end:
        hits.append({"site": hex(site), "target": hex(target)})
print(json.dumps({"known_ranges": len(known), "candidate_data_refs": len(refs),
                  "reference_modules": dict(Counter(x["module"] for x in refs)),
                  "candidate_direct_branches": branches, "relocation_table_entries": count,
                  "relocation_targets_into_candidate_all_modules": hits,
                  "limitations": "ADRP dataflow, indirect branches, non-relocation pointers not qualified"}))
if args.native:
    native = args.native.read_bytes()
    digest = hashlib.sha256(native).hexdigest()
    if digest != "4a5bf5cc4f6920409b09fdf11eea21389b52b490e247515ab07ffdd38a7f8aa2":
        raise ValueError("Native kernel input hash differs")
    try:
        plan = native_prelink.plan(native, data, roots + [g["names"][0]], -0x1000000)
    except ValueError as exc:
        print(json.dumps({"native_sha256": digest, "plan": "refused", "error": str(exc)}))
    else:
        owners = [(s["va"], s["va"] + s["size"], name)
                  for name, mod in modules.items() for s in mod["segments"]
                  if s["size"] and s["name"] != "__LINKEDIT"]
        added = set(g["names"])
        edges = Counter()
        for binding in plan["bindings"]:
            source = binding["module"]
            if binding["kind"] == "component":
                dest = next(name for lo, hi, name in owners if lo <= binding["target"] < hi)
            else:
                dest = "native-kernel"
            if source in added or dest in added:
                edges[(source, dest)] += 1
        print(json.dumps({"native_sha256": digest, "plan": "accepted",
                          "pointer_counts": plan["pointer_counts"], "binding_count": len(plan["bindings"]),
                          "added_module_binding_edges": [
                              {"from": a, "to": b, "count": count}
                              for (a, b), count in sorted(edges.items())],
                          "abi_qualified": plan["abi_qualified"], "loadable": plan["loadable"]}))
        emitter.MATH_LITERAL_POOLS = old
        try:
            emitter.emit(native, data, roots + [g["names"][0]], -0x1000000)
        except ValueError as exc:
            print(json.dumps({"unmodified_emit": "refused", "error": str(exc)}))
        else:
            raise ValueError("Unexpectedly emitted image with unmodified scanner")
