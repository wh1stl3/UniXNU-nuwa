#!/usr/bin/env python3
"""Build & 4 KiB-sign UniXNU/NativeMetal as NativeAdrenoMetal.bundle for arm64-apple-ios16.0 (20H392)."""
from __future__ import annotations

import concurrent.futures
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path.home() / "nuwa-nativemetal-ios16"
NM = ROOT / "UniXNU-NativeMetal"
OUT = ROOT / "out"
OBJ = OUT / "obj"
BUNDLE = OUT / "NativeAdrenoMetal.bundle"
SDK = Path.home() / "sdks/iPhoneOS16.5.sdk"
MESA_SRC = Path.home() / "nuwa-gpu-ios16/.cache/mesa-work"
MESA_BUILD = Path.home() / "nuwa-gpu-ios16/build/mesa-tu-ios16"

PM4_SOURCES = (
    "src/ib_writer.cpp",
    "src/emitter.cpp",
    "src/sysmem_3d.cpp",
    "src/gmem_a740.cpp",
    "src/ubwc_a740.cpp",
    "src/descriptors_a740.cpp",
)

AIR_SOURCES = (
    "mtlb_parser.cpp",
    "bitcode_reader.cpp",
    "air_metadata.cpp",
    "air_to_nir.cpp",
    "ir3_pipeline.cpp",
    "air_to_nir_cabi.cpp",
    "air_cache.cpp",
)

MESA_LIBS = (
    "src/freedreno/ir3/libfreedreno_ir3.a",
    "src/freedreno/isa/libir3encode.a",
    "src/freedreno/isa/libir3decode.a",
    "src/freedreno/common/libfreedreno_common.a",
    "src/compiler/nir/libnir.a",
    "src/compiler/isaspec/libisaspec.a",
    "src/compiler/libcompiler.a",
    "src/util/libmesa_util.a",
    "src/c11/impl/libmesa_util_c11.a",
    "src/util/libmesa_util_simd.a",
    "src/util/blake3/libblake3.a",
)


def run(cmd: list[str], **kwargs) -> None:
    print("+", " ".join(cmd[:6]), ("..." if len(cmd) > 6 else ""), flush=True)
    subprocess.run(cmd, check=True, **kwargs)


def main() -> int:
    assert SDK.is_dir(), f"Missing SDK: {SDK}"
    assert (MESA_BUILD / "src/compiler/nir/libnir.a").is_file(), f"Missing Mesa build: {MESA_BUILD}"
    assert MESA_SRC.is_dir(), f"Missing Mesa src: {MESA_SRC}"

    OBJ.mkdir(parents=True, exist_ok=True)
    if BUNDLE.exists():
        shutil.rmtree(BUNDLE)
    BUNDLE.mkdir(parents=True)

    # 1. Build Rust native-metal-v2-ffi for aarch64-apple-ios
    cargo = str(Path.home() / ".cargo/bin/cargo")
    env = os.environ.copy()
    env["PATH"] = f"{Path.home() / '.cargo/bin'}:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"
    env["IPHONEOS_DEPLOYMENT_TARGET"] = "16.0"
    env["SDKROOT"] = str(SDK)
    cargo_target = ROOT / "cargo-target"
    env["CARGO_TARGET_DIR"] = str(cargo_target)

    run(
        [
            cargo,
            "build",
            "--release",
            "--manifest-path",
            str(NM / "Cargo.toml"),
            "-p",
            "native-metal-v2-ffi",
            "--target",
            "aarch64-apple-ios",
        ],
        env=env,
    )
    ffi_a = cargo_target / "aarch64-apple-ios/release/libnative_metal_v2_ffi.a"
    assert ffi_a.is_file(), f"Missing {ffi_a}"
    print(f"Rust FFI built: {ffi_a.stat().st_size} bytes", flush=True)

    # 2. Common iOS 16 clang++ flags
    clangxx = subprocess.check_output(["xcrun", "--find", "clang++"], text=True).strip()
    target_flags = [
        clangxx,
        "-target", "arm64-apple-ios16.0",
        "-arch", "arm64",
        "-isysroot", str(SDK),
        "-miphoneos-version-min=16.0",
        "-std=c++20",
        "-O2",
        "-fvisibility=hidden",
    ]

    pm4_dir = NM / "cpp/pm4-a740"
    objc_dir = NM / "objc/NativeAdrenoMetalV2"
    air_dir = NM / "cpp/air-to-nir"

    pm4_flags = target_flags + [
        "-Wall", "-Wextra", "-Wno-missing-field-initializers", "-Wno-unused-parameter",
        f"-I{NM / 'schema/include'}",
        f"-I{pm4_dir / 'include'}",
        f"-I{pm4_dir / 'third_party/mesa-registers/generated'}",
        f"-I{objc_dir}",
        f"-I{air_dir / 'include'}",
    ]

    air_flags = target_flags + [
        "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-sign-compare",
        "-DHAVE_FUNC_ATTRIBUTE_PACKED=1", "-DNM_AIR_HAS_MESA=1", "-DNDEBUG",
        "-DUTIL_ARCH_LITTLE_ENDIAN=1", "-DUTIL_ARCH_BIG_ENDIAN=0",
        "-DHAVE_PTHREAD=1", "-DHAVE_TIMESPEC_GET=1", "-DHAVE_STRUCT_TIMESPEC=1",
        f"-I{air_dir / 'include'}",
        f"-I{air_dir / 'src'}",
    ]
    for sub in ("include", "src", "src/compiler", "src/compiler/nir", "src/freedreno",
                "src/freedreno/common", "src/freedreno/ir3"):
        air_flags += ["-isystem", str(MESA_SRC / sub)]
    for sub in ("src", "src/compiler", "src/compiler/nir", "src/freedreno/ir3", "src/freedreno/isa"):
        air_flags += ["-isystem", str(MESA_BUILD / sub)]

    objc_flags = pm4_flags + [
        "-include", str(ROOT / "nmv2_ios16_sdk_compat.h"),
        "-fobjc-arc", "-Wno-deprecated-declarations", "-fvisibility=default",
    ]

    tasks: list[tuple[list[str], Path, Path]] = []
    for src_rel in PM4_SOURCES:
        src = pm4_dir / src_rel
        tasks.append((pm4_flags, src, OBJ / f"pm4_{src.stem}.o"))
    for name in AIR_SOURCES:
        src = air_dir / "src" / name
        tasks.append((air_flags, src, OBJ / f"air_{src.stem}.o"))
    nm_mm = objc_dir / "NativeAdrenoMetalV2.mm"
    tasks.append((objc_flags, nm_mm, OBJ / "NativeAdrenoMetalV2.o"))

    def compile_one(item: tuple[list[str], Path, Path]) -> str:
        flags, src, dst = item
        run(flags + ["-c", str(src), "-o", str(dst)])
        return str(dst)

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        objs = list(pool.map(compile_one, tasks))

    # 3. Link NativeAdrenoMetal bundle (zero Vulkan / Turnip!)
    exe = BUNDLE / "NativeAdrenoMetal"
    mesa_libs = [str(MESA_BUILD / lib) for lib in MESA_LIBS if (MESA_BUILD / lib).is_file()]
    print(f"Linking {len(objs)} objects + {len(mesa_libs)} Mesa static libs...", flush=True)
    link_cmd = [
        clangxx,
        "-target", "arm64-apple-ios16.0",
        "-arch", "arm64",
        "-isysroot", str(SDK),
        "-miphoneos-version-min=16.0",
        "-bundle",
        f"-F{SDK}/System/Library/PrivateFrameworks",
        *objs,
        str(ffi_a),
        *mesa_libs,
        "-Wl,-dead_strip",
        "-lobjc",
        "-lz",
        "-framework", "Foundation",
        "-framework", "Metal",
        "-framework", "IOSurface",
        "-framework", "CoreFoundation",
        "-framework", "IOKit",
        "-Wl,-weak_framework,OSLog",
        "-Wl,-weak_framework,IOGPU",
        "-o", str(exe),
    ]
    run(link_cmd)

    # Fix iOS 16 IOKit install-name (iPhoneOS16.5.sdk .tbd emits macOS Versions/A/IOKit path which does not exist on iOS 16)
    run([
        "install_name_tool", "-change",
        "/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit",
        "/System/Library/Frameworks/IOKit.framework/IOKit",
        str(exe),
    ])

    # 4. Write Info.plist + gpu-build.json + 4 KiB ad-hoc signature
    (BUNDLE / "Info.plist").write_bytes(plistlib.dumps(dict(
        CFBundleIdentifier="org.blu-sharky.NativeAdrenoMetal",
        CFBundleExecutable="NativeAdrenoMetal",
        CFBundlePackageType="BNDL",
        CFBundleVersion="2.0",
        CFBundleShortVersionString="2.0",
        MinimumOSVersion="16.0",
        NSPrincipalClass="NativeAdrenoMetalDevice",
    )))
    (BUNDLE / "gpu-build.json").write_text(json.dumps({
        "driver": "UniXNU/NativeMetal",
        "commit": "677cdbb",
        "target": "arm64-apple-ios16.0",
        "zero_vulkan": True,
    }, indent=2) + "\n")

    run([
        "codesign", "--force", "--sign", "-", "--pagesize", "4096",
        "--identifier", "org.blu-sharky.NativeAdrenoMetal",
        str(BUNDLE),
    ])
    detail = subprocess.check_output(
        ["codesign", "--display", "--verbose=4", str(BUNDLE)],
        stderr=subprocess.STDOUT,
        text=True,
    )
    m = re.search(r"CDHash=([0-9a-f]{40})", detail)
    assert m, f"CDHash not found in codesign output:\n{detail}"
    cdhash = m.group(1)
    sha256 = hashlib.sha256(exe.read_bytes()).hexdigest()
    trust = {"NativeAdrenoMetal": {"cdhash": cdhash, "sha256": sha256, "bytes": exe.stat().st_size}}
    (OUT / "trust.json").write_text(json.dumps(trust, indent=2) + "\n")
    print(f"NATIVEMETAL_BUILD_OK size={exe.stat().st_size} cdhash={cdhash} sha256={sha256}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
