#!/usr/bin/env python3
"""Generate XNU headers, IOStorageFamily headers, and derived 20H392 display/HID ABI headers."""

import argparse
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile


DEVICE = Path(__file__).resolve().parents[2]
WORKSPACE = DEVICE.parent
BASE = WORKSPACE.parent / "UniXNU"
TOOL = Path("/opt/unixnu-linux")
XNU_SRC = Path(os.environ.get("BK_SOURCE_TREE_XNU", WORKSPACE / "offline-sources/xnu-1b191cb5"))
AVAIL_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/AvailabilityVersions-933f9360.tar"
STORAGE_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/IOStorageFamily-e45fbe30.tar"
LIBPLATFORM_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/libplatform-a00a4cc3.tar"
LIBDISPATCH_TAR = WORKSPACE / "offline-sources/apple/nuwa-core/libdispatch-30fe6a7d.tar"
KERNELCACHE = DEVICE / "out/apple-inputs/kernelcache.decompressed"
OPT_IN_PATCHES = (
    "patches/xnu/8796-nuwa-root-auth-skip.patch",
    "patches/xnu/8796-nuwa-trust-cache-init.patch",
    "patches/xnu/8796-nuwa-exec-policy-skip.patch",
    "patches/xnu/8796-nuwa-boot-progress.patch",
    "patches/xnu/8796-nuwa-systemos-mount.patch",
    "patches/xnu/8796-nuwa-r14-data-mount.patch",
    "patches/xnu/8796-nuwa-pmgr-root-publication.patch",
    "patches/xnu/8796-nuwa-ufs-handoff-observe.patch",
    "patches/xnu/8796-nuwa-r13-ram-block-init.patch",
    "patches/xnu/8796-nuwa-cache-location-skip.patch",
    "patches/xnu/8796-nuwa-root-cdir-ref.patch",
    "patches/xnu/8796-nuwa-boot-time.patch",
    "patches/xnu/8796-nuwa-cs-observe.patch",
    "patches/xnu/8796-nuwa-r24-reboot-observe.patch",
    "patches/xnu/8796-nuwa-waitchain.patch",
    "../../UniXNU/patches/xnu/native-4k-signature-hash-cache.patch",
    "../../UniXNU/patches/xnu/native-text-fixup.patch",
)


def load_gpu_enabled():
    variant_path = DEVICE / "profiles/nuwa/variant.json"
    if not variant_path.is_file():
        return False
    cfg = json.loads(variant_path.read_text(encoding="utf-8"))
    gpu = cfg.get("gpu", False)
    if type(gpu) is not bool:
        raise ValueError(f"gpu in variant.json must be boolean: {gpu!r}")
    return gpu


def resolve_series(gpu=None):
    if gpu is None:
        gpu = load_gpu_enabled()
    series = DEVICE / "patches/xnu/series"
    arch_dir = BASE / "profiles/arch/arm64/patches/xnu"
    patches = []
    for raw in series.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("arch:"):
            rel = line[len("arch:"):]
            path = (BASE / "profiles/arch/arm64" / rel).resolve()
        else:
            path = (series.parent / line).resolve()
        patches.append(path)
    for rel in OPT_IN_PATCHES:
        patches.append((DEVICE / rel).resolve())
    if gpu:
        gpu_series = DEVICE / "patches/gpu/xnu/series"
        for raw in gpu_series.read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            patches.append((gpu_series.parent / line).resolve())
        patches.append((DEVICE / "patches/xnu/8796-nuwa-gpu-probe.patch").resolve())
    return patches


def build(output):
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    work = output.parent / "headers-work"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    tree = work / "tree"
    xnu = tree / ".cache/xnu-work"
    sdk = tree / ".cache/fakeroot"
    avail = tree / "refer/AvailabilityVersions"
    storage = tree / "refer/IOStorageFamily"
    derived = work / "derived"
    derived.mkdir(parents=True)

    shutil.copytree(XNU_SRC, xnu, symlinks=True)
    avail.mkdir(parents=True)
    with tarfile.open(AVAIL_TAR, "r:") as tf:
        tf.extractall(avail, filter="data")
    storage.mkdir(parents=True)
    with tarfile.open(STORAGE_TAR, "r:") as tf:
        tf.extractall(storage, filter="data")

    libplatform = tree / "refer/libplatform"
    libplatform.mkdir(parents=True)
    with tarfile.open(LIBPLATFORM_TAR, "r:") as tf:
        tf.extractall(libplatform, filter="data")
    libdispatch = tree / "refer/libdispatch"
    libdispatch.mkdir(parents=True)
    with tarfile.open(LIBDISPATCH_TAR, "r:") as tf:
        tf.extractall(libdispatch, filter="data")

    for sub in ("include", "private"):
        src_sub = libplatform / sub
        if src_sub.is_dir():
            shutil.copytree(src_sub, sdk / "usr/local/include", dirs_exist_ok=True)
    plat_priv = libplatform / "private/platform"
    if plat_priv.is_dir():
        shutil.copytree(plat_priv, sdk / "System/Library/Frameworks/Kernel.framework/Versions/A/PrivateHeaders/platform", dirs_exist_ok=True)
    os_hdr_out = sdk / "usr/local/include/os"
    os_hdr_out.mkdir(parents=True, exist_ok=True)
    for header in sorted((libdispatch / "os").glob("*.h")):
        res = subprocess.run(
            ["unifdef", "-DKERNEL=1", "-DOS_FIREHOSE_SPI=1", "-DOS_VOUCHER_ACTIVITY_SPI_TYPES=1",
             "-UOS_VOUCHER_ACTIVITY_SPI", str(header)],
            capture_output=True,
        )
        if res.returncode not in (0, 1):
            raise RuntimeError(res.stderr.decode(errors="replace"))
        (os_hdr_out / header.name).write_bytes(res.stdout)
    fb_priv = sdk / "usr/local/include/kernel/os"
    fb_priv.mkdir(parents=True, exist_ok=True)
    res = subprocess.run(
        ["unifdef", "-DKERNEL=1", "-DOS_FIREHOSE_SPI=1", "-DOS_VOUCHER_ACTIVITY_SPI_TYPES=1",
         "-UOS_VOUCHER_ACTIVITY_SPI", str(libdispatch / "os/firehose_buffer_private.h")],
        capture_output=True,
    )
    if res.returncode not in (0, 1):
        raise RuntimeError(res.stderr.decode(errors="replace"))
    (fb_priv / "firehose_buffer_private.h").write_bytes(res.stdout)

    for patch in resolve_series():
        subprocess.run(["patch", "--batch", "--forward", "-p1", "-i", str(patch)], cwd=xnu, check=True)

    pe_path = xnu / "iokit/Kernel/IOPlatformExpert.cpp"
    pe_data = pe_path.read_bytes()
    declaration = b'extern "C" void nuwa_pmgr_run(IOService *publicationParent);'
    call = b"\tnuwa_pmgr_run(this);"
    if pe_data.count(declaration) != 1 or pe_data.count(call) != 1:
        raise RuntimeError("halt restart: platform hook anchor changed in IOPlatformExpert.cpp")
    pe_data = pe_data.replace(declaration, b'extern "C" void nuwa_halt_install(IOService *);\n' + declaration, 1)
    pe_data = pe_data.replace(call, b"\tnuwa_halt_install(this);\n" + call, 1)
    pe_path.write_bytes(pe_data)

    env = dict(os.environ)
    env.update(
        PATH=f"{TOOL}/CommandLineTools/usr/bin:{TOOL}/bin:/usr/local/bin:/usr/bin:/bin",
        LC_ALL="C",
        TZ="UTC",
        PYTHONDONTWRITEBYTECODE="1",
    )

    subprocess.run(
        ["make", "-C", str(avail), "install", "-j4",
         f"OBJROOT={tree / 'build/availability'}",
         f"SYMROOT={tree / 'build/availability'}",
         f"DSTROOT={sdk}",
         "CMAKE=/usr/local/bin/cmake",
         "NINJA=/usr/bin/ninja"],
        env=env,
        check=True,
    )

    # Run prepare-xnu.py source semantics on staged tree
    prep_dir = tree / "scripts/linux"
    prep_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(BASE / "scripts/linux/prepare-xnu.py", prep_dir / "prepare-xnu.py")
    shutil.copyfile(BASE / "scripts/linux/TargetConditionals.h", prep_dir / "TargetConditionals.h")
    subprocess.run([sys.executable, "-B", str(prep_dir / "prepare-xnu.py"), "source"], cwd=tree, env=env, check=True)

    # Install XNU headers
    objroot = tree / "build/xnu/ios-obj"
    objroot.mkdir(parents=True, exist_ok=True)
    clt = TOOL / "CommandLineTools/usr"
    xct = TOOL / "XcodeDefault.xctoolchain/usr"
    make_env = dict(
        env,
        PLATFORM="iPhoneOS",
        SRCROOT=str(xnu),
        VERSDIR=str(xnu),
        OBJROOT=str(objroot),
        SDKROOT_RESOLVED=str(sdk),
        HOST_SDKROOT_RESOLVED="/",
        SDKVERSION="16.0",
        CLT_PREFIX=str(clt),
        XCTOOLCHAIN_PREFIX=str(xct),
        XNU_TOOLCHAIN_BIN=f"{clt}/bin {xct}/bin",
        UNIXNU_SDKROOT=str(sdk),
        UNIXNU_SDK_VERSION="16.0",
        UNIXNU_PLATFORM_PATH=str(sdk / "Platforms/iPhoneOS.platform"),
        CROSS_CLANG=f"{TOOL}/llvm/bin/clang",
        DARWIN_TRIPLE="arm64-apple-ios16.0",
        HOST_CC=f"{clt}/bin/xnu-host-cc",
        MIG=f"{clt}/bin/mig",
        MIGCOM=f"{clt}/libexec/migcom",
        MIGCC=f"{clt}/bin/clang",
        XNU_AVAILABILITY_PL=f"{sdk}/usr/local/libexec/availability.pl",
        KERNEL_SDKROOT=str(sdk),
    )
    subprocess.run(
        ["make", "-j4", "-C", str(xnu), "installhdrs",
         "SDKROOT=iphoneos", "ARCH_CONFIGS=ARM64", "MACHINE_CONFIGS=BCM2837",
         "KERNEL_CONFIGS=DEVELOPMENT", f"OBJROOT={objroot}",
         f"SYMROOT={tree / 'build/xnu/ios-sym'}", f"DSTROOT={sdk}",
         "RC_DARWIN_KERNEL_VERSION=22.6.0", "RC_ProjectSourceVersion=8796.141.3",
         "MEMORY_SIZE=4294967296", "SYSCTL_HW_PHYSICALCPU=8", "SYSCTL_HW_LOGICALCPU=8",
         "TIGHTBEAMC=tightbeamc-not-supported", "BUILD_DSYM=0",
         "BUILD_LTO=0", "BUILD_WERROR=0"],
        env=make_env,
        check=True,
    )

    # Stage IOStorageFamily headers
    storage_inc = work / "storage-headers/IOKit/storage"
    storage_inc.mkdir(parents=True, exist_ok=True)
    for h in sorted(storage.glob("*.h")):
        shutil.copyfile(h, storage_inc / h.name)
    shutil.copyfile(BASE / "scripts/linux/TargetConditionals.h", work / "storage-headers/TargetConditionals.h")

    # Derive display ABI headers from 20H392 kernelcache
    subprocess.run(
        [sys.executable, "-B", str(DEVICE / "scripts/derive-nuwa-display-abi.py"),
         "--base", str(BASE), "--kernelcache", str(KERNELCACHE), "--out", str(derived)],
        env=env,
        check=True,
    )

    with tarfile.open(output, "w") as tf:
        for arc_prefix, src_dir in (
            ("source", xnu),
            ("fakeroot", sdk),
            ("storage-headers", work / "storage-headers"),
            ("derived", derived),
        ):
            for path in sorted(src_dir.rglob("*")):
                rel = path.relative_to(src_dir)
                if ".git" in rel.parts:
                    continue
                if path.is_symlink() or path.is_file():
                    info = tf.gettarinfo(str(path), arcname=f"{arc_prefix}/{rel.as_posix()}")
                    info.uid = info.gid = info.mtime = 0
                    info.uname = info.gname = ""
                    if path.is_symlink():
                        tf.addfile(info)
                    else:
                        with path.open("rb") as f:
                            tf.addfile(info, f)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    build(parser.parse_args().output)


if __name__ == "__main__":
    main()
