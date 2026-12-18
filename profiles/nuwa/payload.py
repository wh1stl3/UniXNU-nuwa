#!/usr/bin/env python3
"""Build 64 MiB FAT32 payload.img with CHMH-rebound ADT, trustcache, seed, and unixnu.toml."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tomllib


DEVICE = Path(__file__).resolve().parents[2]
BOARD_TOML = DEVICE / "board.toml"
VARIANT_JSON = DEVICE / "profiles/nuwa/variant.json"
TRUSTCACHE = DEVICE / "out/ios16-system-trust-bundle-20261115-r1/kernel.macho.trustcache"
GPU_TRUSTCACHE = DEVICE / "out/gpu-ios16-20261214/kernel.macho.trustcache"
GPU_ADDON = DEVICE / "out/gpu-ios16-20261214/kernel.macho.gpuaddon"
GPU_PROFILES = {
    "nativemetal": {
        "trustcache_sha256": "eacacead91d8806d719258a35ebf4a51d848a2d059ba9529c802dfa16c9912d1",
        "addon_sha256": "338b0ee0400fd0fa7fcbacb4494c373d5a79e31702ba467c28df7f65b016c7b6",
    },
    "adrenometal": {
        "trustcache_sha256": "9b7ed7211b8f1106fef9f0d4747c3463af16778663dd69a5ce3120b01491638f",
        "addon_sha256": "89a27e6970993f0debb7eae324ef9da208944f36cd15c3ae8eda36462ffa7875",
    },
}
GPU_DRIVER_MODE = os.environ.get("NUWA_GPU_DRIVER", "nativemetal")
if GPU_DRIVER_MODE not in GPU_PROFILES:
    raise ValueError(f"invalid NUWA_GPU_DRIVER: {GPU_DRIVER_MODE!r}")
GPU_TRUSTCACHE_SHA256 = GPU_PROFILES[GPU_DRIVER_MODE]["trustcache_sha256"]
GPU_ADDON_SHA256 = GPU_PROFILES[GPU_DRIVER_MODE]["addon_sha256"]
SEED_PROFILES = {
    "default": {
        "path": DEVICE / "out/apple-inputs/scratch-data.img",
        "sha256": "2744980ab4627f18539e10996500788132e2345134fcb99c64bd4c6286415cb3",
    },
    "skip_setup": {
        "path": DEVICE / "out/apple-inputs/scratch-data-skip-setup-20h392.img",
        "sha256": "364f8cdc3f23fd3c4069d7d27cd7dff21b90b6580e359d82c726e3c206388877",
    },
}
SEED = SEED_PROFILES["default"]["path"]
PAYLOAD_MIB = 64
EPOCH = 315532800


def load_variant(path=VARIANT_JSON):
    cfg = json.loads(Path(path).read_text(encoding="utf-8"))
    expected_keys = {"battery", "data_layer", "data_persist", "data_reset", "diag_banner", "diag_sb", "gpu", "halt_hold", "hid_kf", "hid_rpt", "ls_fixup", "madgate_fixup", "sb_fixup", "seed_profile", "smp_cpus", "touch_stage", "usb_debug"}
    if not isinstance(cfg, dict) or set(cfg) != expected_keys:
        raise ValueError(f"variant.json must have exact keys {sorted(expected_keys)}: {cfg!r}")
    if cfg["data_layer"] not in ("retained", "candidate"):
        raise ValueError(f"invalid data_layer in variant.json: {cfg['data_layer']!r}")
    for key in ("battery", "data_persist", "data_reset", "diag_banner", "diag_sb", "gpu", "halt_hold", "hid_kf", "hid_rpt", "ls_fixup", "madgate_fixup", "sb_fixup", "usb_debug"):
        if type(cfg[key]) is not bool:
            raise ValueError(f"{key} in variant.json must be boolean: {cfg[key]!r}")
    if type(cfg["touch_stage"]) is not int or not (0 <= cfg["touch_stage"] <= 4):
        raise ValueError(f"touch_stage in variant.json must be 0..4: {cfg['touch_stage']!r}")
    if type(cfg["smp_cpus"]) is not int or not (0 <= cfg["smp_cpus"] <= 8):
        raise ValueError(f"smp_cpus in variant.json must be 0..8: {cfg['smp_cpus']!r}")
    if cfg["seed_profile"] not in SEED_PROFILES:
        raise ValueError(f"invalid seed_profile in variant.json: {cfg['seed_profile']!r}")
    return cfg


def build_boot_args(variant):
    tokens = [
        "-v", "serial=3", "native-ufs-root=1", "native-ufs-lun=0", "nuwa-pmgr=2",
        "rd=uuid", "boot-uuid=DADD93F8-DBBF-4B17-A1DF-0F11E64172F7",
        "boot-progress=2", "aks=1", "disable-watchdogd=1",
    ]
    if variant.get("diag_banner", True):
        tokens.append("boot-progress-scale=3")
    if not variant.get("smp_cpus"):
        tokens.append("build-tag=nuwa")
    if variant["data_persist"]:
        tokens.append("sheng-data-persist=2")
    if not variant.get("gpu"):
        tokens.append("sheng-log-reserve=1024")
    tokens.extend([
        "offline-mobile-graphics-load=1", "offline-legacy-register=1",
        "offline-legacy-gop=1", "offline-legacy-pm=1",
        "offline-legacy-phase=4", "offline-legacy-validate=1",
        "offline-legacy-transfer=1", "offline-legacy-cpu-present=1",
        "nuwa-lite=1" if variant.get("gpu") else "nuwa-lite=2",
    ])
    if variant["battery"]:
        tokens.append("nuwa-battery=1")
    if variant["diag_sb"]:
        tokens.append("banner-compact=0")
        if not variant.get("gpu"):
            tokens.append("nuwa-waitchain=1")
    if variant["hid_kf"]:
        tokens.append("nuwa-hid-kf=1")
    if variant["hid_rpt"]:
        tokens.append("nuwa-hid-rpt=1")
    if variant["touch_stage"]:
        tokens.append(f"nuwa-touch={variant['touch_stage']}")
    if variant.get("smp_cpus"):
        tokens.extend(["smp=1", "armcpu-spi-ipi=1", "armcpu-self-ipi=1", f"cpus={variant['smp_cpus']}"])
        if not variant.get("diag_sb") and not variant.get("data_reset"):
            tokens.append("armcpu-psci-idle=2")
    if variant.get("gpu"):
        tokens.extend(["nuwa-gpu-probe=5", "nuwa-gpu-addon=1", "nuwa-no-lc=1", "fb-gpu=1", "vsync=120"])
        if not variant.get("diag_banner", True):
            tokens.append("dpu-scanout=2")
    if not variant.get("diag_sb") and not variant.get("data_reset"):
        tokens.append("payload-disk-outside=0")
    if variant["data_reset"]:
        tokens.append("sheng-data-reset=1")
    args = " ".join(tokens)
    if len(args.encode("ascii")) >= 608:
        raise ValueError(f"BOOT_ARGS exceeds 8796 command-line limit (608): {len(args)}")
    return args


BOOT_ARGS = build_boot_args(load_variant())


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def chmh_digest(kernel, loader, trust, args_bytes, parent_adt):
    out = bytearray(b"Nuwa.HostBootSetIdentity.v1\0")
    for label, data in (
        (b"kernel", kernel),
        (b"loader", loader),
        (b"trust", trust),
        (b"args", args_bytes),
        (b"parent-adt", parent_adt),
    ):
        out.extend(bytes([len(label)]) + label + hashlib.sha256(data).digest())
    return hashlib.sha384(bytes(out)).digest()


def embed_chmh(parent_adt, digest):
    sys.path.insert(0, str(DEVICE / "scripts"))
    import nuwa_launch_context as C

    tree = C.parse(parent_adt)
    chosen = C.find(tree, "/chosen")
    chosen["properties"] = [p for p in chosen["properties"] if p[0] != "boot-manifest-hash"]
    chosen["properties"].append(("boot-manifest-hash", 0, digest))
    return C.encode(tree)


def build(prelink_dir, adt_dir, firmware_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    work = output / "work"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    variant = load_variant()
    seed_cfg = SEED_PROFILES[variant["seed_profile"]]
    kernel_bytes = (prelink_dir / "kernel.macho").read_bytes()
    parent_adt_bytes = (adt_dir / "parent.adt").read_bytes()
    loader_bytes = (firmware_dir / "boot-loader.img").read_bytes()
    gpu_addon_bytes = None
    if variant.get("gpu"):
        trust_bytes = GPU_TRUSTCACHE.read_bytes()
        if sha256_bytes(trust_bytes) != GPU_TRUSTCACHE_SHA256:
            raise ValueError(f"gpu trustcache sha256 mismatch: {sha256_bytes(trust_bytes)} != {GPU_TRUSTCACHE_SHA256}")
        # Mirror DarwinBoot.c ValidTrustCaches() so malformed trustcache never reaches flash
        if len(trust_bytes) < 8:
            raise ValueError("gpu trustcache too small")
        tc_count = struct.unpack_from("<I", trust_bytes, 0)[0]
        if not (1 <= tc_count <= 128) or len(trust_bytes) < 4 + 4 * tc_count:
            raise ValueError(f"gpu trustcache invalid module count: {tc_count}")
        tc_offs = list(struct.unpack_from(f"<{tc_count}I", trust_bytes, 4))
        for idx, off in enumerate(tc_offs):
            if (off & 3) != 0 or off >= len(trust_bytes):
                raise ValueError(f"gpu trustcache module {idx} bad offset {off}")
        gpu_addon_bytes = GPU_ADDON.read_bytes()
        if sha256_bytes(gpu_addon_bytes) != GPU_ADDON_SHA256:
            raise ValueError(f"gpu addon sha256 mismatch: {sha256_bytes(gpu_addon_bytes)} != {GPU_ADDON_SHA256}")
        # Mirror DarwinBoot.c:691-696 NGPUADD2 header check (prevents EFI_COMPROMISED_DATA boot refusal)
        if len(gpu_addon_bytes) < 24 or gpu_addon_bytes[:8] != b"NGPUADD2":
            raise ValueError("gpu addon missing NGPUADD2 magic")
        addon_cnt, addon_rsv, addon_total = struct.unpack_from("<IIQ", gpu_addon_bytes, 8)
        if addon_rsv != 0 or addon_total != len(gpu_addon_bytes) or addon_cnt == 0:
            raise ValueError(
                f"gpu addon NGPUADD2 header mismatch: count={addon_cnt} rsv={addon_rsv} "
                f"total={addon_total} actual={len(gpu_addon_bytes)}"
            )
    else:
        trust_bytes = TRUSTCACHE.read_bytes()
    seed_bytes = seed_cfg["path"].read_bytes()
    if sha256_bytes(seed_bytes) != seed_cfg["sha256"]:
        raise ValueError(
            f"seed {seed_cfg['path']} sha256 mismatch: "
            f"{sha256_bytes(seed_bytes)} != {seed_cfg['sha256']}"
        )

    board = tomllib.loads(BOARD_TOML.read_text(encoding="utf-8"))
    payload_cfg = board.get("payload", {})
    payload_mib = int(payload_cfg.get("size_mib", PAYLOAD_MIB))
    if variant.get("gpu"):
        payload_mib = max(payload_mib, 91)
    volume_label = str(payload_cfg.get("volume", "NUWAESP"))
    title = str(payload_cfg.get("title", "UniXNU"))
    timeout = int(payload_cfg.get("timeout", 3))

    args_str = build_boot_args(variant)
    digest = chmh_digest(kernel_bytes, loader_bytes, trust_bytes, args_str.encode("ascii"), parent_adt_bytes)
    final_adt_bytes = embed_chmh(parent_adt_bytes, digest)

    # Zero-menu auto-reset persistence: RetainedPersist.inc + NativeRamBlock.cpp
    # automatically detect blank/foreign/seed-mismatched/interrupted overlays and
    # initialize them on first boot, then resume on subsequent boots.
    # Keep timeout=1 (instead of 0) so UEFI USB30_PRIM/DWC3 clocks settle cleanly.
    timeout = 3
    install_entry = ""

    toml_text = (
        "version = 1\n"
        "[boot]\n"
        f"timeout = {timeout}\n"
        'default = "xnu"\n'
        "[kits]\n"
        "autoload = false\n"
        "[[entry]]\n"
        'id = "xnu"\n'
        f'title = "{title}"\n'
        'type = "xnu"\n'
        'path = "Payloads/kernel.macho"\n'
        'initrd = "Payloads/scratch-data.img"\n'
        f'args = "{args_str}"\n'
        f"{install_entry}"
        "[[entry]]\n"
        'id = "reset"\n'
        'title = "Restart"\n'
        'type = "action"\n'
        'action = "reset"\n'
        "[[entry]]\n"
        'id = "shutdown"\n'
        'title = "Power off"\n'
        'type = "action"\n'
        'action = "shutdown"\n'
    )
    if payload_cfg.get("tools"):
        toml_text += (
            "[[entry]]\n"
            'id = "tools"\n'
            'title = "Tools"\n'
            'type = "action"\n'
            'action = "tools"\n'
        )

    stage = work / "fat"
    payloads = stage / "EFI/UniXNU/Payloads"
    boot_efi = stage / "EFI/BOOT"
    payloads.mkdir(parents=True)
    boot_efi.mkdir(parents=True)

    (payloads / "kernel.macho").write_bytes(kernel_bytes)
    (payloads / "kernel.macho.adt").write_bytes(final_adt_bytes)
    (payloads / "kernel.macho.trustcache").write_bytes(trust_bytes)
    if gpu_addon_bytes is not None:
        (payloads / "kernel.macho.gpuaddon").write_bytes(gpu_addon_bytes)
    (payloads / "scratch-data.img").write_bytes(seed_bytes)
    (stage / "EFI/UniXNU/unixnu.toml").write_text(toml_text, encoding="utf-8")
    (boot_efi / "BOOTAA64.EFI").write_bytes(loader_bytes)

    for item in stage.rglob("*"):
        os.utime(item, (EPOCH, EPOCH))
    os.utime(stage, (EPOCH, EPOCH))

    image = output / "payload.img"
    image.unlink(missing_ok=True)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", TZ="UTC")
    with image.open("wb") as f:
        f.truncate(payload_mib * 1024 * 1024)
    subprocess.run(["mformat", "-i", str(image), "-F", "-N", "53484e47", "-v", volume_label, "::"], env=env, check=True)
    subprocess.run(["mcopy", "-i", str(image), "-m", "-s", str(stage / "EFI"), "::/"], env=env, check=True)

    record = {
        "scope": "nuwa-payload",
        "variant": variant,
        "boot_args": args_str,
        "payload_sha256": sha256_bytes(image.read_bytes()),
        "payload_bytes": image.stat().st_size,
        "chmh_sha384": digest.hex(),
        "kernel_sha256": sha256_bytes(kernel_bytes),
        "trust_sha256": sha256_bytes(trust_bytes),
        "seed_sha256": sha256_bytes(seed_bytes),
        "adt_sha256": sha256_bytes(final_adt_bytes),
    }
    (output / "payload.json").write_text(json.dumps(record, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prelink", type=Path, nargs="+", required=True)
    parser.add_argument("--adt", type=Path, nargs="+", required=True)
    parser.add_argument("--firmware", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.prelink[0].parent.resolve(), args.adt[0].parent.resolve(), args.firmware[0].parent.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
