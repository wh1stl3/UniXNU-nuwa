#!/usr/bin/env python3
"""Read-only donor slot location and local instruction evidence."""
import struct
from pathlib import Path

# Reuse the pinned donor and parser setup without repeating the old inventories.
source = Path(__file__).with_name("audit-nuwa-20h392-libm.py")
g = {"__file__": str(source)}
exec(compile("".join(source.read_text().splitlines(keepends=True)[:29]), str(source), "exec"), g)
data, parent, entries = g["data"], g["parent"], g["entries"]
backed, macho = g["backed_offset"], g["macho"]
slots = (0xfffffff007a3d488, 0xfffffff007a3d490)
mod = macho(data, backed(parent, entries["com.apple.kec.Libm"]["_PrelinkExecutableLoadAddr"], 32, len(data)))
packed = g["metadata"]["_PrelinkLinkKASLROffsets"]
count, = struct.unpack_from("<I", packed)
relocs = struct.unpack_from(f"<{count}I", packed, 4)
base = next(s["va"] for s in parent if s["name"] == "__PRELINK_TEXT")
for slot, initial in zip(slots, (0xfffffff005b8b000, 0xfffffff005b8b008)):
    off = backed(parent, slot, 8, len(data))
    assert struct.unpack_from("<Q", data, off)[0] == initial
    assert relocs.count(slot - base) == 1
    for label, segments in (("parent", parent), ("libm", mod["segments"])):
        for seg in segments:
            if seg["va"] <= slot and slot + 8 <= seg["va"] + seg["filesize"]:
                assert seg["name"] == ("__PRELINK_DATA" if label == "parent" else "__DATA")
                assert (seg["initprot"], seg["maxprot"]) == (3, 3)
                print(hex(slot), label, "segment", seg["name"],
                      "va", hex(seg["va"]), "fileoff", hex(seg["fileoff"]),
                      "file", hex(off), "initprot", seg["initprot"],
                      "maxprot", seg["maxprot"])
                for sec in seg["sections"]:
                    if sec["va"] <= slot and slot + 8 <= sec["va"] + sec["size"]:
                        print(" section", sec)
    print(" donor_initial", hex(initial), "packed_relocation_count", 1)
for pc, words in ((0xfffffff005b8e97c, (0xf000f568, 0x91122108, 0xf9400102, 0xb4000042, 0xd61f0040)),
                  (0xfffffff005b8e9c8, (0xf000f568, 0x91124108, 0xf9400102, 0xb4000042, 0xd61f0040))):
    actual = struct.unpack_from("<5I", data, backed(parent, pc, 20, len(data)))
    assert actual == words, hex(pc)
    print(" entry", hex(pc), "words", *(hex(w) for w in actual))
for target in (0xfffffff005b8b000, 0xfffffff005b8b008):
    words = struct.unpack_from("<2I", data, backed(parent, target, 8, len(data)))
    assert words == (0x52800000, 0xd65f03c0)
    print(" initial_target", hex(target), "mov w0,0; ret")
