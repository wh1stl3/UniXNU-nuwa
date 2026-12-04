#!/usr/bin/env python3
"""Read-only bounded Libm entry inventory; no prelink emission."""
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
    assert hashlib.sha256((base / "kits/XnuPrelink" / filename).read_bytes()).hexdigest() == expected
sys.path.insert(0, str(base / "kits/XnuPrelink"))
from native_prelink import backed_offset, exports, macho, unserialize_xml
from emit_prelink import pc_relative_target

donor = (base / "out/ipsw/20H392/kernelcache.decompressed").read_bytes()
native_path = Path("/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-display-ignore-loh-02/HOST-ONLY-display-native.unstripped")
native = native_path.read_bytes()
for label, data, expected in (
    ("donor", donor, "2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221"),
    ("native", native, "c690783526424828e23aae3e279f0db0b0141bb60af21a98233c13162b9a7c1c"),
):
    digest = hashlib.sha256(data).hexdigest()
    if digest != expected:
        raise ValueError(f"{label} hash mismatch: {digest}")
    print(label, digest)
parent = macho(donor)["segments"]
info = next(s for s in parent if s["name"] == "__PRELINK_INFO")
offset = backed_offset(parent, info["va"], info["filesize"], len(donor))
metadata = unserialize_xml(donor[offset:offset + info["filesize"]])
entries = {e["CFBundleIdentifier"]: e for e in metadata["_PrelinkInfoDictionary"]}
roots = tomllib.loads((Path(__file__).resolve().parents[1] / "board.toml").read_text())["os_overrides"]["ios-16.7.16-20H392"]["kernel"]["prelink"]["roots"]
pending = list(roots) + ["com.apple.iokit.IOMobileGraphicsFamily"]
selected = set()
while pending:
    name = pending.pop()
    if name in selected:
        continue
    selected.add(name)
    entry = entries[name]
    if not entry.get("OSKernelResource"):
        pending.extend(entry.get("OSBundleLibraries", {}))
modules = {}
for name in selected:
    entry = entries[name]
    if not entry.get("OSKernelResource") and entry.get("_PrelinkExecutableSize"):
        at = backed_offset(parent, entry["_PrelinkExecutableLoadAddr"], 32, len(donor))
        modules[name] = macho(donor, at)
libm_name = "com.apple.kec.Libm"
libm = modules[libm_name]
for name in ("com.apple.iokit.IOMobileGraphicsFamily", "com.apple.iokit.IOAVFamily", libm_name):
    entry = entries[name]
    print("metadata", json.dumps({"id": name, "version": entry["CFBundleVersion"], "libraries": entry.get("OSBundleLibraries", {}), "kmod": hex(entry["_PrelinkKmodInfo"])}))
segments = [s for s in libm["segments"] if s["name"] != "__LINKEDIT" and s["size"]]
symbols = exports(donor, macho(donor))
def target(va):
    return any(s["va"] <= va < s["va"] + s["size"] for s in segments)
def describe(va):
    return {"target": hex(va), "symbols": symbols.get(va, [])}
print("libm_segments", json.dumps([(s["name"], hex(s["va"]), hex(s["size"])) for s in segments]))
print("libm_exports", json.dumps({hex(k): v for k, v in symbols.items() if target(k)}, sort_keys=True))
print("libm_module_exports", json.dumps({hex(k): v for k, v in exports(donor, libm).items() if target(k)}, sort_keys=True))
packed = metadata["_PrelinkLinkKASLROffsets"]
stubs = {}
count, = struct.unpack_from("<I", packed)
offsets = struct.unpack_from(f"<{count}I", packed, 4)
assert len(packed) == 4 + count * 4 and len(set(offsets)) == count
start = next(s["va"] for s in parent if s["name"] == "__PRELINK_TEXT")
for name, mod in sorted(modules.items()):
    if name == libm_name:
        continue
    for seg in mod["segments"]:
        if seg["name"] == "__LINKEDIT":
            continue
        for rel in offsets:
            site = start + rel
            if seg["va"] <= site and site + 8 <= seg["va"] + seg["filesize"]:
                value, = struct.unpack_from("<Q", donor, backed_offset(parent, site, 8, len(donor)))
                if target(value):
                    print("pointer", json.dumps({"owner": name, "site": hex(site), **describe(value)}))
        if seg["name"] == "__TEXT_EXEC":
            at = backed_offset(parent, seg["va"], seg["filesize"], len(donor))
            for i in range(0, seg["filesize"] - 3, 4):
                pc = seg["va"] + i
                word, = struct.unpack_from("<I", donor, at + i)
                decoded = pc_relative_target(word, pc)
                if decoded and target(decoded[0]):
                    print("pc_relative", json.dumps({"owner": name, "site": hex(pc), "word": hex(word), "decoder_page": decoded[1], **describe(decoded[0])}))
                if name == "com.apple.iokit.IOAVFamily" and decoded and decoded[1] and decoded[0] == 0xfffffff006dd3000 and i + 12 <= seg["filesize"]:
                    words = struct.unpack_from("<3I", donor, at + i)
                    ldr = words[1]
                    if ldr & 0xffc003ff == 0xf9400210 and words[2] == 0xd61f0200:
                        slot = decoded[0] + ((ldr >> 10) & 0xfff) * 8
                        if slot in (0xfffffff006dd3890, 0xfffffff006dd38a0):
                            stubs[pc] = slot
                            print("stub", hex(pc), hex(slot), *(hex(w) for w in words))
ioav_text = next(s for s in modules["com.apple.iokit.IOAVFamily"]["segments"] if s["name"] == "__TEXT_EXEC")
at = backed_offset(parent, ioav_text["va"], ioav_text["filesize"], len(donor))
for i in range(0, ioav_text["filesize"] - 3, 4):
    pc = ioav_text["va"] + i
    word, = struct.unpack_from("<I", donor, at + i)
    decoded = pc_relative_target(word, pc)
    if decoded and decoded[0] in stubs:
        print("stub_reference", hex(pc), hex(word), hex(decoded[0]))
for va in (0xfffffff005b8e1c0, 0xfffffff005b8b068):
    at = backed_offset(parent, va, 32, len(donor))
    print("entry_words", hex(va), *(hex(w) for w in struct.unpack_from("<8I", donor, at)))
native_image = macho(native)
for seg in native_image["segments"]:
    if seg["name"] != "__TEXT_EXEC":
        continue
    for i in range(0, seg["filesize"] - 3, 4):
        pc = seg["va"] + i
        word, = struct.unpack_from("<I", native, seg["fileoff"] + i)
        decoded = pc_relative_target(word, pc)
        if decoded and (target(decoded[0]) or target(decoded[0] + 0x1000000)):
            print("native_pc_relative", hex(pc), hex(word), hex(decoded[0]), decoded[1])
print("selected", len(selected), "executable_modules", len(modules))
