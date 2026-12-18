#!/usr/bin/env python3
"""Single-pass real kernel link + STABS strip (-S) producing native.macho."""

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile


DEVICE = Path(__file__).resolve().parents[2]
BASE = DEVICE.parent.parent / "UniXNU"
TOOL = Path("/opt/unixnu-linux")
CLANGXX = TOOL / "CommandLineTools/usr/bin/clang++"
NM = TOOL / "CommandLineTools/usr/bin/nm"


def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def stage_external(groups, root):
    ext = root / "external"
    ext.mkdir(parents=True, exist_ok=True)
    staged = {}
    for group, paths in groups.items():
        group_dir = ext / group
        items = []
        for path in paths:
            if path.suffix in (".a", ".o"):
                group_dir.mkdir(parents=True, exist_ok=True)
                target = group_dir / path.name
                if not target.exists():
                    try:
                        os.link(path, target)
                    except OSError:
                        shutil.copyfile(path, target)
                items.append(target)
            else:
                items.append(path)
        staged[group] = items
    return staged


FORBIDDEN_PATH_TOKENS = (
    ".bk-work",
    ".bk-cache",
    "/mnt/d/Code/PortingiOS/nuwa/.bk-",
)
WORK_DIR_BYTES = re.compile(rb"(?:^|[/\\])work-[A-Za-z0-9_.]")
WORK_DIR_TEXT = re.compile(r"(?:^|[/\\])work-[A-Za-z0-9_.]")


def verify_no_temp_paths(image, forbidden=(), nm_bin=NM, env=None):
    raw = image.read_bytes()
    for needle in (*FORBIDDEN_PATH_TOKENS, *forbidden):
        if needle and needle.encode() in raw:
            raise ValueError(f"linked Mach-O contains forbidden path bytes: {needle}")
    if WORK_DIR_BYTES.search(raw):
        raise ValueError("linked Mach-O contains a build work directory path")
    nm_out = subprocess.check_output([str(nm_bin), "-pa", str(image)], env=env, text=True)
    for line in nm_out.splitlines():
        if "OSO" in line.split():
            for needle in (*FORBIDDEN_PATH_TOKENS, *forbidden):
                if needle and needle in line:
                    raise ValueError(f"nm -pa OSO entry contains forbidden path {needle!r}: {line}")
            if WORK_DIR_TEXT.search(line):
                raise ValueError(f"nm -pa OSO entry contains a build work directory path: {line}")


def build(xnu_dir, archives_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    work = (output / "work").resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    root = work / "inputs"
    root.mkdir()

    with tarfile.open(xnu_dir / "xnu-objects.tar", "r:") as tf:
        tf.extractall(root / "xnu", filter="data")
    with tarfile.open(archives_dir / "archives.tar", "r:") as tf:
        tf.extractall(work / "archives", filter="data")

    archives_manifest = json.loads((archives_dir / "archives.json").read_text())
    waitchain_rel = archives_manifest.get("waitchain_objects", [])
    waitchain_map = {}
    waitchain_extra = []
    if waitchain_rel:
        for rel in waitchain_rel:
            dst_obj = root / rel
            dst_obj.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(work / "archives" / rel, dst_obj)
            if dst_obj.name == "NuwaWaitchain.o":
                waitchain_extra.append(dst_obj)
            else:
                waitchain_map[f"objects/osfmk/DEVELOPMENT/{dst_obj.name}"] = dst_obj

    filelist_src = (xnu_dir / "link.filelist").read_text().splitlines()
    if waitchain_map:
        missing = sorted(set(waitchain_map) - set(filelist_src))
        if missing:
            raise ValueError(f"link.filelist missing expected waitchain targets: {missing}")
    filelist_lines = [str(waitchain_map.get(line, root / "xnu" / line)) for line in filelist_src]
    filelist_lines.extend(str(p) for p in waitchain_extra)
    filelist_dst = work / "link.filelist"
    filelist_dst.write_text("".join(line + "\n" for line in filelist_lines))

    meta = root / "xnu/metadata"
    native = output / "native.macho"
    linkmap = output / "native-link.map"

    force_load_archives = [
        "libArmDTPlatform.a",
        "libArmCpu.a",
        "libBootProgress.a",
        "libNativeLegacyDisplay.a",
        "libShengUfs.a",
        "libNativeRamBlock.a",
        "libNuwaPlatformPower.a",
        "libAppleKeyStoreState.a",
        "libNuwaHidStandin.a",
        "libNuwaSupport.a",
        "libNuwaBattery.a",
        "libNuwaAdsp.a",
        "libNuwaSpeaker.a",
        "libNuwaWifi.a",
        "libNuwaCamera.a",
        "libNuwaBaseband.a",
        "libNuwaHaptics.a",
        "libNuwaFlash.a",
        "libNuwaVideo.a",
        "libNuwaBluetooth.a",
        "libNuwaBacklight.a",
        "libNuwaTouch.a",
        "libNuwaSoftwareAES.a",
    ]
    if archives_manifest.get("variant", {}).get("gpu"):
        force_load_archives.extend([
            "libArmSmmu4K.a",
            "libAdrenoPM4.a",
            "libAdrenoFirmware.a",
            "libSm8550Platform.a",
            "libAdreno740.a",
            "libNativeGOPPresenter.a",
            "libNuwaGpuProbe.a",
        ])
    plain_archives = (
        "libfirehose_kernel.a",
        "libcorecrypto_kernel_noasm-namespaced.a",
    )
    staged_ext = stage_external(
        {
            "plain": [work / "archives" / name for name in plain_archives],
            "force_load": [work / "archives" / name for name in force_load_archives],
        },
        root,
    )

    argv = [
        str(CLANGXX),
        "-target", "arm64-apple-ios16.0",
        "-nostdlib", "-fapple-kext",
        "-Wl,-e,__start",
        "-Wl,-sectalign,__TEXT,__text,0x1000",
        "-Wl,-sectalign,__DATA,__common,0x1000",
        "-Wl,-sectalign,__DATA,__bss,0x1000",
        "-Wl,-sectcreate,__PRELINK_TEXT,__text,/dev/null",
        "-Wl,-segprot,__PRELINK_TEXT,r-x,r-x",
        "-Wl,-sectcreate,__PRELINK_INFO,__info,/dev/null",
        "-Wl,-new_linker",
        "-Wl,-pagezero_size,0x0",
        "-Wl,-version_load_command",
        "-Wl,-function_starts",
        "-Wl,-headerpad,152",
        "-arch", "arm64",
        "-Wl,-pie", "-Wl,-static",
        "-Wl,-segaddr,__PRELINK_TEXT,0xfffffff004004000",
        "-Wl,-image_base,0xfffffff007004000",
        "-Wl,-rename_section,__HIB,__text,__TEXT_EXEC,__hib_text",
        "-Wl,-rename_section,__HIB,__const,__DATA_CONST,__hib_const",
        "-Wl,-rename_section,__HIB,__cstring,__DATA_CONST,__hib_const",
        "-Wl,-rename_section,__HIB,__literal8,__DATA_CONST,__hib_const",
        "-Wl,-rename_section,__HIB,__literal16,__DATA_CONST,__hib_const",
        "-Wl,-rename_segment,__HIB,__HIBDATA",
        "-Wl,-sectalign,__DATA,__const,0x4000",
        "-Wl,-sectalign,__DATA,__percpu,0x4000",
        "-Wl,-sectalign,__DATA,__data,0x4000",
        "-Wl,-rename_section,__DATA,__mod_init_func,__DATA_CONST,__mod_init_func",
        "-Wl,-rename_section,__DATA,__mod_term_func,__DATA_CONST,__mod_term_func",
        "-Wl,-rename_section,__DATA,__auth_ptr,__DATA_CONST,__auth_ptr",
        "-Wl,-rename_section,__DATA,__auth_got,__DATA_CONST,__auth_got",
        "-Wl,-rename_section,__DATA,__const,__DATA_CONST,__const",
        "-Wl,-segprot,__DATA_CONST,r--,r--",
        "-Wl,-rename_section,__KLD,__const,__KLDDATA,__const",
        "-Wl,-rename_section,__KLD,__cstring,__KLDDATA,__cstring",
        "-Wl,-segprot,__KLDDATA,rw-,rw-",
        "-Wl,-segprot,__KLD,r-x,r-x",
        "-Wl,-rename_section,__TEXT,__text,__TEXT_EXEC,__text",
        "-Wl,-rename_section,__TEXT,__stubs,__TEXT_EXEC,__stubs",
        "-Wl,-sectcreate,__PLK_TEXT_EXEC,__text,/dev/null",
        "-Wl,-sectcreate,__PRELINK_DATA,__data,/dev/null",
        "-Wl,-sectcreate,__PLK_DATA_CONST,__data,/dev/null",
        "-Wl,-sectcreate,__PLK_LLVM_COV,__llvm_covmap,/dev/null",
        "-Wl,-sectcreate,__PLK_LINKEDIT,__data,/dev/null",
        "-Wl,-rename_section,__PPLDATA,__const,__PPLDATA_CONST,__const",
        "-Wl,-segment_order,__TEXT:__DATA_CONST:__LINKEDIT:__TEXT_EXEC:__TEXT_BOOT_EXEC:__KLD:__PPLTEXT:__PPLTRAMP:__PPLDATA_CONST:__LASTDATA_CONST:__LAST:__PPLDATA:__KLDDATA:__DATA:__HIBDATA:__BOOTDATA",
        "-Wl,-segprot,__TEXT,r--,r--",
        "-Wl,-segprot,__TEXT_EXEC,r-x,r-x",
        "-Wl,-segprot,__TEXT_BOOT_EXEC,r-x,r-x",
        "-Wl,-segprot,__PPLTEXT,r-x,r-x",
        "-Wl,-segprot,__PPLTRAMP,r-x,r-x",
        "-Wl,-segprot,__PPLDATA_CONST,r--,r--",
        "-Wl,-segprot,__LASTDATA_CONST,r--,r--",
        "-Wl,-segprot,__LAST,r-x,r-x",
        "-miphoneos-version-min=16.0",
        "-DXNU_TARGET_OS_IOS",
        f"-Wl,-oso_prefix,{root}/",
        f"-Wl,-alias_list,{meta / 'all-alias.exp'}",
        f"-Wl,-sectcreate,__LINKINFO,__symbolsets,{meta / 'symbolsets.plist'}",
        "-Wl,-segprot,__LINKINFO,r--,r--",
        "-filelist", str(filelist_dst),
        str(meta / "version.o"),
        str(meta / "nonlto.o"),
        "-o", str(native),
        f"-Wl,-map,{linkmap}",
        *(str(path) for path in staged_ext["plain"]),
        *(f"-Wl,-force_load,{path}" for path in staged_ext["force_load"]),
        str(meta / "lastkerneldataconst.o"),
        str(meta / "lastkernelconstructor.o"),
        "-Wl,-ignore_optimization_hints",
        "-Wl,-S",
    ]
    env = dict(
        os.environ,
        PATH=f"{TOOL}/CommandLineTools/usr/bin:{TOOL}/bin:/usr/local/bin:/usr/bin:/bin",
        LC_ALL="C",
        TZ="UTC",
        CROSS_CLANG=str(TOOL / "llvm/bin/clang"),
        DARWIN_TRIPLE="arm64-apple-ios16.0",
    )
    subprocess.run(argv, env=env, check=True)
    verify_no_temp_paths(native, (str(root), str(work)), env=env)

    display_abi = archives_manifest["display_abi"]
    display_refs = archives_manifest["display_original_relocations"]
    hid_abi = archives_manifest["hid_abi"]

    prelink_dir = str(BASE / "kits/XnuPrelink")
    if prelink_dir not in sys.path:
        sys.path.insert(0, prelink_dir)
    from emit_prelink import backed_offset, exports, macho, pc_relative_target

    native_bytes = native.read_bytes()
    image = macho(native_bytes)
    symbols = {name: va for va, names in exports(native_bytes, image).items() for name in names}
    segments = image["segments"]

    def pointer(va):
        return struct.unpack_from("<Q", native_bytes, backed_offset(segments, va, 8, len(native_bytes)))[0]

    meta = display_abi["metaclass"]
    expected_meta = int(meta["linked_address"], 16)
    pc = symbols["__ZN19NativeLegacyDisplay9MetaClassC2Ev"] + 0x10
    adrp, ldr = struct.unpack_from("<II", native_bytes, backed_offset(segments, pc, 8, len(native_bytes)))
    if adrp & 0x9f00001f != 0x90000002 or ldr & 0xffc003ff != 0xf9400042:
        raise SystemExit("native metaclass C2: expected ADRP/LDR into x2")
    got = pc_relative_target(adrp, pc)[0] + ((ldr >> 10) & 0xfff) * 8
    if not any(s["name"] == "__got" and s["va"] <= got <= s["va"] + s["size"] - 8
               for seg in segments for s in seg["sections"]) or pointer(got) != expected_meta:
        raise SystemExit(f"native gMetaClass GOT at {got:#x}: expected {expected_meta:#x}")
    if pointer(symbols["__ZN19NativeLegacyDisplay10superClassE"]) != expected_meta:
        raise SystemExit("native superClass pointer does not name original gMetaClass")

    original = display_abi["original_imports"]
    vptr = symbols["__ZTV19NativeLegacyDisplay"] + 16
    text_secs = [s for seg in segments if seg["initprot"] == 5 for s in seg["sections"] if s["name"] == "__text"]
    if not text_secs:
        raise SystemExit("linked image has no executable __text")
    slots = {}
    for name, entry in original["functions"].items():
        veneer = symbols[name]
        if not any(s["va"] <= veneer <= s["va"] + s["size"] - 4 for s in text_secs):
            raise SystemExit(f"{name}: veneer is not in executable __text")
        op, = struct.unpack_from("<I", native_bytes, backed_offset(segments, veneer, 4, len(native_bytes)))
        want = int(entry["linked_address"], 16)
        if op >> 26 != 5 or pc_relative_target(op, veneer)[0] != want:
            raise SystemExit(f"{name}: veneer at {veneer:#x} does not branch to {want:#x}")
        for ref in display_refs[name]:
            if "slot" not in ref:
                continue
            slot = ref["slot"]
            at = backed_offset(segments, vptr + slot * 8, 8, len(native_bytes))
            if struct.unpack_from("<Q", native_bytes, at)[0] != veneer:
                raise SystemExit(f"__ZTV19NativeLegacyDisplay[{slot}]: slot does not point to its own veneer")
            slots[str(slot)] = {"veneer": hex(veneer), "donor": hex(want)}
    if len(set(symbols[name] for name in original["functions"])) != len(original["functions"]):
        raise SystemExit("different original functions share a linked veneer")

    spec = importlib.util.spec_from_file_location("nuwa_hid_abi", DEVICE / "scripts/derive-nuwa-hid-abi.py")
    hid_mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hid_mod)
    hid_native = hid_mod.audit_linked(native_bytes, hid_abi)

    record = {
        "scope": "nuwa-kernel-link",
        "native_sha256": sha256(native),
        "native_bytes": native.stat().st_size,
        "map_sha256": sha256(linkmap),
        "display_audit": {
            "got": got,
            "slots": slots,
            "abi": display_abi,
            "original_relocations": display_refs,
        },
        "hid_audit": {
            "hid_native": hid_native,
            "hid_abi": hid_abi,
        },
    }
    (output / "link.json").write_text(json.dumps(record, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xnu", type=Path, nargs="+", required=True)
    parser.add_argument("--archives", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.xnu[0].parent.resolve(), args.archives[0].parent.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
