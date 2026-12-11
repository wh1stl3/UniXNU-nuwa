#!/usr/bin/env python3
"""Prelink native.macho against 20H392 donor kernelcache using XnuPrelink."""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tomllib


DEVICE = Path(__file__).resolve().parents[2]
BASE = DEVICE.parent.parent / "UniXNU"
KERNELCACHE = DEVICE / "out/apple-inputs/kernelcache.decompressed"
OS_PROFILE = BASE / "profiles/os/ios-16.7.16-20H392/profile.toml"
BOARD_TOML = DEVICE / "board.toml"
PRELINK_TOOL = BASE / "kits/XnuPrelink/emit_prelink.py"
SCOPED_EMITTER = DEVICE / "scripts/scoped_libm_emitter.py"
FORBIDDEN_PATH_TOKENS = (
    ".bk-work",
    ".bk-cache",
    "/mnt/d/Code/PortingiOS/nuwa/.bk-",
)
WORK_DIR_BYTES = re.compile(rb"(?:^|[/\\])work-[A-Za-z0-9_.]")


def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def verify_no_temp_paths(image, forbidden=()):
    raw = image.read_bytes()
    for needle in (*FORBIDDEN_PATH_TOKENS, *forbidden):
        if needle and needle.encode() in raw:
            raise ValueError(f"prelinked Mach-O contains forbidden path bytes: {needle}")
    if WORK_DIR_BYTES.search(raw):
        raise ValueError("prelinked Mach-O contains a build work directory path")


def audit_linked_metaclass(blob, meta):
    from emit_prelink import backed_offset, exports, macho, pc_relative_target

    image = macho(blob)
    symbols = {name: va for va, names in exports(blob, image).items() for name in names}
    segments = image["segments"]
    expected = int(meta["linked_address"], 16)

    def pointer(va):
        return struct.unpack_from("<Q", blob, backed_offset(segments, va, 8, len(blob)))[0]

    pc = symbols["__ZN19NativeLegacyDisplay9MetaClassC2Ev"] + 0x10
    adrp, ldr = struct.unpack_from("<II", blob, backed_offset(segments, pc, 8, len(blob)))
    if adrp & 0x9f00001f != 0x90000002 or ldr & 0xffc003ff != 0xf9400042:
        raise SystemExit("native metaclass C2: expected ADRP/LDR into x2")
    got = pc_relative_target(adrp, pc)[0] + ((ldr >> 10) & 0xfff) * 8
    if not any(s["name"] == "__got" and s["va"] <= got <= s["va"] + s["size"] - 8
               for seg in segments for s in seg["sections"]) or pointer(got) != expected:
        raise SystemExit(f"native gMetaClass GOT at {got:#x}: expected {expected:#x}")
    if pointer(symbols["__ZN19NativeLegacyDisplay10superClassE"]) != expected:
        raise SystemExit("native superClass pointer does not name original gMetaClass")
    return got


def audit_linked_originals(blob, original, refs, *, table="__ZTV19NativeLegacyDisplay"):
    from emit_prelink import backed_offset, exports, macho, pc_relative_target

    image = macho(blob)
    segments = image["segments"]
    symbols = {name: va for va, names in exports(blob, image).items() for name in names}
    vptr = symbols[table] + 16
    text = [s for seg in segments if seg["initprot"] == 5 for s in seg["sections"]
            if s["name"] == "__text"]
    if not text:
        raise SystemExit("linked image has no executable __text")
    audited = {}
    for name, entry in original["functions"].items():
        veneer = symbols[name]
        if not any(s["va"] <= veneer <= s["va"] + s["size"] - 4 for s in text):
            raise SystemExit(f"{name}: veneer is not in executable __text")
        op, = struct.unpack_from("<I", blob, backed_offset(segments, veneer, 4, len(blob)))
        want = int(entry["linked_address"], 16)
        if op >> 26 != 5 or pc_relative_target(op, veneer)[0] != want:
            raise SystemExit(f"{name}: veneer at {veneer:#x} does not branch to {want:#x}")
        for ref in refs[name]:
            if "slot" not in ref:
                continue
            slot = ref["slot"]
            at = backed_offset(segments, vptr + slot * 8, 8, len(blob))
            if struct.unpack_from("<Q", blob, at)[0] != veneer:
                raise SystemExit(f"{table}[{slot}]: slot does not point to its own veneer")
            audited[str(slot)] = {"veneer": hex(veneer), "donor": hex(want)}
    if len(set(symbols[name] for name in original["functions"])) != len(original["functions"]):
        raise SystemExit("different original functions share a linked veneer")
    return audited


def audit_emitted_originals(blob, report, abi, family_id="com.apple.iokit.IOMobileGraphicsFamily"):
    from emit_prelink import backed_offset, macho

    meta = abi["metaclass"]
    slide = meta["collection_slide"]
    if report["slide"] != slide or family_id not in report["components"]:
        raise SystemExit("gMetaClass requires the selected family at the binding's collection slide")
    segments = macho(blob)["segments"]

    def at(va, size):
        return backed_offset(segments, va, size, len(blob))

    family = macho(blob, at(int(abi["family"]["load"], 16) + slide, 32))
    data = next(s for s in family["segments"] if s["name"] == meta["segment"])
    common = next(s for s in data["sections"] if s["name"] == meta["section"])
    parent = next(s for s in segments if s["name"] == meta["parent_segment"])
    obj = int(meta["linked_address"], 16)
    if (data["va"] + int(meta["data_offset"], 16) != obj
            or not common["va"] <= obj <= common["va"] + common["size"] - 8
            or not data["va"] <= obj <= data["va"] + data["filesize"] - 8
            or not parent["va"] <= obj <= parent["va"] + parent["filesize"] - 8
            or data["initprot"] != 3 or parent["initprot"] != 3
            or struct.unpack_from("<Q", blob, at(obj, 8))[0] != 0):
        raise SystemExit("emitted gMetaClass is not at the expected writable family storage")
    site = int(meta["getter_site"], 16) + slide
    if struct.unpack_from("<Q", blob, at(site, 8))[0] != int(meta["getter"], 16) + slide:
        raise SystemExit("emitted original gMetaClass getter pointer was not slid")

    def in_section(segment, section, outer, prot, va, size):
        child = next(s for s in family["segments"] if s["name"] == segment)
        sec = next(s for s in child["sections"] if s["name"] == section)
        parent_seg = next(s for s in segments if s["name"] == outer)
        if (child["initprot"] != prot or parent_seg["initprot"] != prot
                or not sec["va"] <= va <= sec["va"] + sec["size"] - size
                or not child["va"] <= va <= child["va"] + child["filesize"] - size
                or not parent_seg["va"] <= va <= parent_seg["va"] + parent_seg["filesize"] - size):
            raise SystemExit(f"emitted address {va:#x} outside {outer}/{segment},{section}")
        return at(va, size)

    original = abi["original_imports"]
    table = int(original["vtable_linked_address"], 16)
    table_at = in_section("__DATA_CONST", "__const", "__PLK_DATA_CONST", 1,
                          table, 16 + abi["vtable"]["slots"] * 8)
    for entry in original["functions"].values():
        target, slot = int(entry["linked_address"], 16), entry["slot"]
        in_section("__TEXT_EXEC", "__text", "__PLK_TEXT_EXEC", 5, target, 4)
        if slot is not None and struct.unpack_from("<Q", blob, table_at + 16 + slot * 8)[0] != target:
            raise SystemExit(f"emitted donor Legacy slot {slot} was not slid to {target:#x}")


def select_roots(board_cfg):
    board_roots = board_cfg["os_overrides"]["ios-16.7.16-20H392"]["kernel"]["prelink"]["roots"]
    return list(dict.fromkeys([
        *board_roots,
        "com.apple.filesystems.apfs",
        "com.apple.iokit.IOMobileGraphicsFamily",
    ]))


def build(native_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    native = native_dir / "native.macho"
    link_meta = json.loads((native_dir / "link.json").read_text())
    os_cfg = tomllib.loads(OS_PROFILE.read_text(encoding="utf-8"))
    board_cfg = tomllib.loads(BOARD_TOML.read_text(encoding="utf-8"))
    raw_slide = os_cfg["kernel"]["prelink"]["slide"]
    slide = int(raw_slide, 0) if isinstance(raw_slide, str) else int(raw_slide)
    roots = select_roots(board_cfg)

    kernel_out = output / "kernel.macho"
    report_out = output / "prelink.json"
    sys.path.insert(0, str(PRELINK_TOOL.parent))
    sys.path.insert(0, str(SCOPED_EMITTER.parent))
    import scoped_libm_emitter
    emit_prelink = scoped_libm_emitter.load(BASE)
    emitted, report = emit_prelink.emit(native.read_bytes(), KERNELCACHE.read_bytes(), roots, slide)

    disp_audit = link_meta["display_audit"]
    abi = disp_audit["abi"]
    refs = disp_audit["original_relocations"]
    audit_emitted_originals(emitted, report, abi)
    if audit_linked_metaclass(emitted, abi["metaclass"]) != disp_audit["got"]:
        raise SystemExit("prelink emission moved the native gMetaClass GOT entry")
    if audit_linked_originals(emitted, abi["original_imports"], refs) != disp_audit["slots"]:
        raise SystemExit("prelink emission changed a linked Legacy slot")

    hid_audit = link_meta["hid_audit"]
    spec = importlib.util.spec_from_file_location("nuwa_hid_abi", DEVICE / "scripts/derive-nuwa-hid-abi.py")
    hid_mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hid_mod)
    if hid_mod.audit_linked(emitted, hid_audit["hid_abi"]) != hid_audit["hid_native"]:
        raise SystemExit("prelink emission changed the linked HID ABI")
    hid_mod.audit_family(emitted, hid_audit["hid_abi"], report)

    kernel_out.write_bytes(emitted)
    verify_no_temp_paths(kernel_out)
    summary = {
        "scope": "nuwa-prelink",
        "kernel_sha256": sha256(kernel_out),
        "kernel_bytes": kernel_out.stat().st_size,
        "slide": slide,
        "roots_count": len(roots),
        "roots": roots,
        "components": sorted(report.get("components", [])),
    }
    report_out.write_text(json.dumps(summary, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.native[0].parent.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
