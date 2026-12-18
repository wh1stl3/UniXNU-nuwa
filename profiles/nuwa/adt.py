#!/usr/bin/env python3
"""Compile dts/nuwa.dts and generate the parent Apple DeviceTree (ADT)."""

import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tomllib


DEVICE = Path(__file__).resolve().parents[2]
WORKSPACE = DEVICE.parent
BASE = WORKSPACE.parent / "UniXNU"
SOC_DTS = WORKSPACE / "UniXNU-sm8550-common/dts"
OS_PROFILE = BASE / "profiles/os/ios-16.7.16-20H392/profile.toml"
BOARD_TOML = DEVICE / "board.toml"


def merge_tables(base, override):
    merged = dict(base)
    for key, value in override.items():
        if isinstance(value, dict) and isinstance(merged.get(key), dict):
            merged[key] = merge_tables(merged[key], value)
        else:
            merged[key] = value
    return merged


def build(output):
    output.mkdir(parents=True, exist_ok=True)
    dtb = output / "nuwa.dtb"
    dts = DEVICE / "dts/nuwa.dts"
    preprocessed = output / "nuwa.dts.pp"
    subprocess.run(
        ["clang", "-E", "-nostdinc", "-undef", "-x", "assembler-with-cpp",
         "-I", str(SOC_DTS), "-I", str(dts.parent), str(dts), "-o", str(preprocessed)],
        check=True,
    )
    subprocess.run(
        ["dtc", "-i", str(SOC_DTS), "-i", str(dts.parent), "-I", "dts", "-O", "dtb", "-o", str(dtb), str(preprocessed)],
        check=True,
    )

    sys.path.insert(0, str(BASE / "scripts"))
    from unixnu import devicetree as dt
    sys.path.insert(0, str(DEVICE / "scripts"))
    import nuwa_launch_context as launch_ctx

    board = tomllib.loads(BOARD_TOML.read_text(encoding="utf-8"))
    os_cfg = tomllib.loads(OS_PROFILE.read_text(encoding="utf-8"))
    override_adt = board.get("os_overrides", {}).get("ios-16.7.16-20H392", {}).get("adt", {})
    merged_adt = merge_tables(os_cfg.get("adt", {}), override_adt)
    chosen_u32 = dict(merged_adt.get("chosen", {}).get("u32", {}))
    chosen_u32.pop("chip-id", None)
    chosen_u32["display-scale"] = 3
    merged_adt["chosen"] = merge_tables(merged_adt.get("chosen", {}), {"u32": chosen_u32})
    defaults_u32 = dict(merged_adt.get("defaults", {}).get("u32", {}))
    defaults_u32["no-effaceable-storage"] = 1
    defaults_u32["sleep-disabled"] = 1
    merged_adt["defaults"] = merge_tables(merged_adt.get("defaults", {}), {"u32": defaults_u32})

    payload_cfg = dict(board.get("payload", {}))
    adt_opts = dict(payload_cfg.get("adt", {}))
    adt_opts["packed_data_ramdisk"] = True
    adt_opts["root_match_volume_uuid"] = "DADD93F8-DBBF-4B17-A1DF-0F11E64172F7"
    payload_cfg["adt"] = adt_opts
    config = {"payload": payload_cfg, "adt": merged_adt}
    unique_chip_id = os.environ.get("UNIXNU_UNIQUE_CHIP_ID", "0x4acab8db00000001")
    variant_path = DEVICE / "profiles/nuwa/variant.json"
    variant = json.loads(variant_path.read_text(encoding="utf-8")) if variant_path.is_file() else {}
    root_adt = dt.generate(dtb, config, unique_chip_id=unique_chip_id, data=True, trust=True, addon=bool(variant.get("gpu")))
    tree = launch_ctx.parse(root_adt)
    if variant:
        fixup_entries = []
        if variant.get("madgate_fixup"):
            fixup_entries.extend([
                b"dyld_shared_cache_arm64.21,637dd04,ff4304d1e9230c6dfc6f0da9f6570ea9,420000b45f0000f9009508d000400891",
                b"dyld_shared_cache_arm64.21,637dd14,f44f0fa9,c0035fd6",
            ])
        if variant.get("ls_fixup"):
            fixup_entries.extend([
                b"dyld_shared_cache_arm64.01,1c779c4,0b0b0094,1f2003d5",
                b"dyld_shared_cache_arm64.01,1bfb074,643f0394,1f2003d5",
            ])
            if not variant.get("gpu"):
                # CoreUI: skip +[CUIShapeEffectStack sharedCIContext] in
                # -[_CUIGraphicVariantVectorGlyph _createGraphicVariantImageAtScale:...]
                # so iconservicesagent does not crash in CI::GLContext::init without GPU.
                fixup_entries.append(
                    b"dyld_shared_cache_arm64.09,375dc00,e8d70294,e0031faa",
                )
        if variant.get("sb_fixup"):
            # Temporary nil-bypass for _systemAppInfo == nil in
            # -[SBApplicationController _loadApplications:remove:] (+0x6c):
            # NOP the removeObject: call. 20H392 dyld_shared_cache_arm64.21.
            fixup_entries.append(
                b"dyld_shared_cache_arm64.21,2cda72c,a51f2194,1f2003d5",
            )
            # CMCapture: skip +[BWCoreImageFilterRenderer _prewarmCoreImagePortraitFilterV1]
            # to isolate mediaserverd sig=6 on SM8550 (Item #11).
            fixup_entries.append(
                b"dyld_shared_cache_arm64.09,6a0dc44,e923b96d,c0035fd6",
            )
            # UIKitCore (20H392 dyld_shared_cache_arm64.03):
            # 1) UIKBScreenTraits idiom lookup (VA 0x18911e448, foff 0x2392448):
            #    lsl x8, x8, #1 -> mov x8, #0 so nuwa (480x1066 pt) skips the iPhone
            #    scaled-compatibility idiom downgrade loop (21/22) and stays on native
            #    UIUserInterfaceIdiomPhone (0), fixing initial keyboard right-shift and .?123.
            # 2) UIDictationController storm fixes (CommCenter disabled; ported from pubglite55@95e9c9d):
            #    - -[UIKeyboardInputModeController isDictationLanguageEnabled:] (VA 0x1890eb630): tbnz w23,#0,+0x20 -> b +0x20
            #    - -[UIDictationController init] (VA 0x1890ec1ec): cbz w0,+0x374 -> b +0x374 (return nil)
            #    - -[UIDictationController postUIKeyboardDictationAvailabilityDidChangeNotification] (VA 0x189809028): ret
            # 3) SafariShared (20H392 dyld_shared_cache_arm64.11):
            #    - ___52-[WBSHistoryServiceStore loadWithCompletionHandler:]_block_invoke (VA 0x1a2c1d6b8):
            #      bl waitForGroupOrStopCondition -> mov w0, #0 so MobileSafari main thread
            #      does not deadlock on didNavigateWithNavigationData: when Safari.History XPC is absent.
            fixup_entries.extend([
                b"dyld_shared_cache_arm64.03,2392448,08f97fd3,080080d2",
                b"dyld_shared_cache_arm64.03,235f630,17010037,08000014",
                b"dyld_shared_cache_arm64.03,23601ec,a01b0034,dd000014",
                b"dyld_shared_cache_arm64.03,2a7d028,ff0301d1,c0035fd6",
                b"dyld_shared_cache_arm64.11,6396b8,de000094,00008052",
            ])
        if fixup_entries:
            chosen = launch_ctx.find(tree, "/chosen")
            fixups = b"\0".join(fixup_entries) + b"\0"
            chosen["properties"] = [p for p in chosen["properties"] if p[0] != "text-fixups"]
            chosen["properties"].append(("text-fixups", 0, fixups))
    chosen = launch_ctx.find(tree, "/chosen")
    # Stage 3: emit 64-entry zero-filled /chosen/darwinboot-memory-outside table for DarwinBoot@59fcf5d.
    # Hard gate: NEVER emit darwinboot-memory-excluded without window-memory-excluded-ranges.patch.
    chosen["properties"] = [
        p for p in chosen["properties"]
        if p[0] not in ("darwinboot-memory-outside", "darwinboot-memory-excluded")
    ]
    chosen["properties"].append(("darwinboot-memory-outside", 0, bytes(64 * 16)))
    manifest = launch_ctx.find(tree, "/chosen/manifest-properties")
    manifest["properties"] = [p for p in manifest["properties"] if p[0] != "BNCH"]
    manifest["properties"].append(("BNCH", 0, bytes(48)))
    # Donor d22ap /product/audio + builtin-mics for VirtualAudio routing
    prod_node = launch_ctx.find(tree, "/product")
    if prod_node is not None:
        prod_node["properties"] = [p for p in prod_node["properties"] if p[0] != "builtin-mics"]
        prod_node["properties"].append(("builtin-mics", 0, struct.pack("<I", 4)))
        has_audio = any(
            any(k == "name" and v == b"audio\x00" for k, _, v in c.get("properties", []))
            for c in prod_node.get("children", [])
        )
        if not has_audio:
            prod_node.setdefault("children", []).append({
                "properties": [
                    ("name", 0, b"audio\x00"),
                    ("wireless-splitter", 0, struct.pack("<I", 1)),
                    ("supports-always-listening", 0, struct.pack("<I", 1)),
                ],
                "children": [],
            })
    # Emit AMP cluster-type ('E' for cpu0..2, 'P' for cpu3..7) directly into ADT
    # so sched_amp_cpu_init_completed() sees 2 clusters (ecore_set + pcore_set).
    cpus_node = launch_ctx.find(tree, "/cpus")
    if cpus_node is not None:
        for idx in range(8):
            cpu_node = launch_ctx.find(tree, f"/cpus/cpu{idx}")
            if cpu_node is not None:
                kind = ord("E") if idx < 3 else ord("P")
                cpu_node["properties"] = [p for p in cpu_node["properties"] if p[0] != "cluster-type"]
                cpu_node["properties"].append(("cluster-type", 0, struct.pack("<I", kind)))
    encoded = launch_ctx.encode(tree)
    # Hard post-build gate: AMP 2-cluster kernel panics in sched_amp_cpu_init_completed()
    # if cluster-type is missing from ADT.
    ct_count = encoded.count(b"cluster-type\x00")
    if ct_count != 8:
        raise RuntimeError(f"ADT cluster-type count mismatch: expected 8, got {ct_count}")
    (output / "parent.adt").write_bytes(encoded)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    build(parser.parse_args().output.resolve())


if __name__ == "__main__":
    main()
