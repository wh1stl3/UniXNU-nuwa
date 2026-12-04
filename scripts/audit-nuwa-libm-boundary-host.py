#!/usr/bin/env python3
"""Bounded, read-only candidate page and Mach-O metadata inventory."""
import json
import runpy
import struct
from pathlib import Path

g = runpy.run_path(str(Path(__file__).with_name("audit-nuwa-20h392-libm.py")))
data, parent, entries = g["data"], g["parent"], g["entries"]
macho, backed = g["macho"], g["backed_offset"]
start, end = g["start"], g["end"]
e = entries["com.apple.kec.Libm"]
header = backed(parent, e["_PrelinkExecutableLoadAddr"], 32, len(data))
module = macho(data, header)
print("module_header", hex(header))
for label, image in (("parent", macho(data)), ("libm", module)):
    print(label, "commands", [(hex(c), hex(o), hex(n)) for c, o, n in image["commands"]])
    for cmd, off, size in image["commands"]:
        if cmd == 0x29:
            print(label, "LC_DATA_IN_CODE", struct.unpack_from("<II", data, off + 8))
        if cmd == 0x26:
            print(label, "LC_FUNCTION_STARTS", tuple(hex(x) for x in struct.unpack_from("<II", data, off + 8)),
                  "not interpreted as data-in-code coverage")
    for seg in image["segments"]:
        if seg["va"] <= start and end <= seg["va"] + seg["filesize"]:
            print(label, "containing_segment", seg)
            for section in seg["sections"]:
                if section["va"] < end and start < section["va"] + section["size"]:
                    print(label, "overlapping_section", section)
off = backed(parent, start, end - start, len(data))
print("candidate_file_offsets", hex(off), hex(off + end - start))
selected, interfaces, todo = set(), set(), list(g["roots"]) + [g["names"][0]]
while todo:
    name = todo.pop()
    if name in selected or name in interfaces:
        continue
    entry = entries[name]
    if entry.get("OSKernelResource") is True:
        interfaces.add(name)
    else:
        selected.add(name)
        todo.extend(entry.get("OSBundleLibraries") or {})
adrps, indirect = [], []
for name in sorted(selected):
    entry = entries[name]
    if not entry.get("_PrelinkExecutableLoadAddr") or not entry.get("_PrelinkExecutableSize"):
        continue
    mod = macho(data, backed(parent, entry["_PrelinkExecutableLoadAddr"], 32, len(data)))
    for seg in mod["segments"]:
        if seg["name"] != "__TEXT_EXEC" or not seg["filesize"]:
            continue
        at = backed(parent, seg["va"], seg["filesize"], len(data))
        for i in range(0, seg["filesize"] - 3, 4):
            pc = seg["va"] + i
            if name == "com.apple.kec.Libm" and start <= pc < end:
                continue
            word, = struct.unpack_from("<I", data, at + i)
            if word & 0x9f000000 == 0x90000000:
                imm = ((word >> 29) & 3) | (((word >> 5) & 0x7ffff) << 2)
                imm = (imm ^ (1 << 20)) - (1 << 20)
                target = ((pc & ~4095) + (imm << 12)) & ((1 << 64) - 1)
                if target == start & ~4095:
                    adrps.append((name, hex(pc), hex(word), "x" + str(word & 31)))
            if name == "com.apple.kec.Libm" and word & 0xfffffc1f in (0xd61f0000, 0xd63f0000):
                indirect.append((hex(pc), hex(word), "x" + str((word >> 5) & 31)))
print("candidate_page_adrp", json.dumps(adrps))
print("libm_br_blr", json.dumps(indirect))
packed = g["metadata"]["_PrelinkLinkKASLROffsets"]
count, = struct.unpack_from("<I", packed)
relocs = set(struct.unpack_from(f"<{count}I", packed, 4))
base = next(s["va"] for s in parent if s["name"] == "__PRELINK_TEXT")
for slot in (0xfffffff007a3d488, 0xfffffff007a3d490):
    pos = backed(parent, slot, 8, len(data))
    value, = struct.unpack_from("<Q", data, pos)
    print("indirect_slot", hex(slot), "file", hex(pos), "initial", hex(value),
          "packed_relocation", slot - base in relocs)
