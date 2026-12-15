#!/usr/bin/env python3
"""Build XNU 8796 objects and ordered filelist from patched source."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tarfile
import tempfile


DEVICE = Path(__file__).resolve().parents[2]
TOOL = Path("/opt/unixnu-linux")
CANONICAL_TREE = Path("/tmp/__nuwa_build__")
COMPONENTS = ("osfmk", "bsd", "libkern", "iokit", "pexpert", "libsa", "security", "san")
METADATA = ("all-alias.exp", "symbolsets.plist", "version.o",
            "lastkerneldataconst.o", "lastkernelconstructor.o", "nonlto.o")
VERSION_DATE = "Mon Nov  9 22:58:06 CST 2026"
VERSION_OBJROOT = "ios-obj/DEVELOPMENT_ARM64_BCM2837"
WARNINGS = (
    "-Wno-reserved-identifier -Wno-pre-c11-compat "
    "-Wno-missing-designated-field-initializers -Wno-suggest-override "
    "-Wno-unnecessary-virtual-specifier -Wno-suggest-destructor-override "
    "-Wno-ms-bitfield-padding"
)


def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def load_gpu_enabled():
    variant_path = DEVICE / "profiles/nuwa/variant.json"
    if not variant_path.is_file():
        return False
    cfg = json.loads(variant_path.read_text(encoding="utf-8"))
    gpu = cfg.get("gpu", False)
    if type(gpu) is not bool:
        raise ValueError(f"gpu in variant.json must be boolean: {gpu!r}")
    return gpu


def make_environment(tree):
    xnu = tree / ".cache/xnu-work"
    sdk = tree / ".cache/fakeroot"
    objroot = tree / "build/xnu/ios-obj"
    objpath = objroot / "DEVELOPMENT_ARM64_BCM2837"
    clt = TOOL / "CommandLineTools/usr"
    xct = TOOL / "XcodeDefault.xctoolchain/usr"
    cross_clang = f"{TOOL}/llvm/bin/clang"
    wrapper = os.environ.get("BK_OBJECT_CACHE_WRAPPER")
    if wrapper:
        cc_wrapper = tree / ".cache/cross-clang-wrapper"
        cc_wrapper.parent.mkdir(parents=True, exist_ok=True)
        q_wrapper = shlex.quote(wrapper)
        q_clang = shlex.quote(cross_clang)
        cc_wrapper.write_text(
            "#!/bin/bash\n"
            "mj_file=\"\"\n"
            "skip_next=0\n"
            "is_asm=0\n"
            "args=()\n"
            "for arg in \"$@\"; do\n"
            "  if [ \"$skip_next\" -eq 1 ]; then\n"
            "    mj_file=\"$arg\"\n"
            "    skip_next=0\n"
            "    continue\n"
            "  fi\n"
            "  case \"$arg\" in\n"
            "    -MJ)\n"
            "      skip_next=1\n"
            "      ;;\n"
            "    -MJ*)\n"
            "      mj_file=\"${arg#-MJ}\"\n"
            "      ;;\n"
            "    *.s)\n"
            "      is_asm=1\n"
            "      args+=(\"$arg\")\n"
            "      ;;\n"
            "    *)\n"
            "      args+=(\"$arg\")\n"
            "      ;;\n"
            "  esac\n"
            "done\n"
            "if [ \"$is_asm\" -eq 1 ]; then\n"
            f"  exec {q_clang} \"$@\"\n"
            "fi\n"
            "case \"$mj_file\" in\n"
            "  */startup.o.json|*/bsd_init.o.json|*/IOPlatformExpert.cpo.json|startup.o.json|bsd_init.o.json|IOPlatformExpert.cpo.json)\n"
            f"    exec {q_clang} \"$@\"\n"
            "    ;;\n"
            "esac\n"
            f"{q_wrapper} {q_clang} \"${{args[@]}}\"\n"
            "rc=$?\n"
            "if [ \"$rc\" -eq 0 ] && [ -n \"$mj_file\" ]; then\n"
            "  mkdir -p \"$(dirname \"$mj_file\")\" && printf '{}\\n' > \"$mj_file\"\n"
            "fi\n"
            "exit $rc\n"
        )
        cc_wrapper.chmod(0o755)
        cross_clang = str(cc_wrapper)
    base_path = [f"{clt}/bin", f"{TOOL}/bin", "/usr/local/bin", "/usr/bin", "/bin"]
    env_path = os.environ.get("PATH", "")
    extra_prefix = [p for p in env_path.split(os.pathsep) if p and p not in base_path]
    return dict(
        os.environ,
        LC_ALL="C",
        TZ="UTC",
        KERNEL_BUILD_DATE=VERSION_DATE,
        KERNEL_BUILD_OBJROOT=VERSION_OBJROOT,
        PLATFORM="iPhoneOS",
        SRCROOT=str(xnu),
        VERSDIR=str(xnu),
        OBJROOT=str(objroot),
        OBJPATH=str(objpath),
        SOURCE=f"{xnu}/",
        RELATIVE_SOURCE_PATH=".",
        TARGET=f"{objpath}/",
        CURRENT_KERNEL_CONFIG="DEVELOPMENT",
        CURRENT_ARCH_CONFIG="ARM64",
        CURRENT_MACHINE_CONFIG="BCM2837",
        CURRENT_BUILD_CONFIG="DEVELOPMENT_ARM64_BCM2837",
        SDKROOT_RESOLVED=str(sdk),
        HOST_SDKROOT_RESOLVED="/",
        SDKVERSION="16.0",
        CLT_PREFIX=str(clt),
        XCTOOLCHAIN_PREFIX=str(xct),
        XNU_TOOLCHAIN_BIN=f"{clt}/bin {xct}/bin",
        UNIXNU_SDKROOT=str(sdk),
        UNIXNU_SDK_VERSION="16.0",
        UNIXNU_PLATFORM_PATH=f"{sdk}/Platforms/iPhoneOS.platform",
        CROSS_CLANG=cross_clang,
        DARWIN_TRIPLE="arm64-apple-ios16.0",
        CROSS_EXTRA_FLAGS="-mllvm -disable-atexit-based-global-dtor-lowering",
        CCC_OVERRIDE_OPTIONS="# +-Wno-missing-designated-field-initializers +-Wno-unused-but-set-global",
        HOST_CC=f"{clt}/bin/xnu-host-cc",
        MIG=f"{clt}/bin/mig",
        MIGCOM=f"{clt}/libexec/migcom",
        MIGCC=f"{clt}/bin/clang",
        XNU_AVAILABILITY_PL=f"{sdk}/usr/local/libexec/availability.pl",
        KERNEL_SDKROOT=str(sdk),
        CCACHE_BASEDIR=os.environ.get("CCACHE_BASEDIR") or str(tree),
        PATH=os.pathsep.join([*extra_prefix, *base_path]),
    )


def make_arguments(tree, real_tree):
    objroot = tree / "build/xnu/ios-obj"
    flags = (
        f"{WARNINGS} -DXNU_NATIVE_PAN=1 -DXNU_SOURCE_CORECRYPTO14=1 "
        "-DXNU_NUWA_PANIC_FALLBACK=1 -DXNU_NUWA_ROOT_AUTH_SKIP=1 "
        "-DXNU_NUWA_TRUST_CACHE_INIT=1 -DXNU_NUWA_EXEC_POLICY_SKIP=1 "
        "-DXNU_BOOT_PROGRESS=1 -DXNU_NATIVE_LEGACY_DISPLAY=1 -DXNU_NUWA_HID_STANDIN=1 "
        f"-I{tree / '.cache/xnu-work/osfmk'} "
        f"-ffile-prefix-map={real_tree}=/__nuwa_build__ "
        f"-fmacro-prefix-map={real_tree}=/__nuwa_build__ "
        f"-fdebug-prefix-map={real_tree}=/__nuwa_build__ "
        f"-ffile-prefix-map={tree}=/__nuwa_build__ "
        f"-fmacro-prefix-map={tree}=/__nuwa_build__ "
        f"-fdebug-prefix-map={tree}=/__nuwa_build__ "
        "-fdebug-compilation-dir=/__nuwa_build__"
    )
    return [
        "SDKROOT=iphoneos", "ARCH_CONFIGS=ARM64", "MACHINE_CONFIGS=BCM2837",
        "KERNEL_CONFIGS=DEVELOPMENT", "ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG=arm64",
        "LARGE_MEMORY_DEFINE=-UARM_LARGE_MEMORY", "ARM64_LINK_ADDR=0xfffffff007004000",
        "ARM64_PLKSEG_ADDR=0xfffffff004004000",
        "DEPLOYMENT_TARGET_FLAGS=-miphoneos-version-min=16.0 -DXNU_TARGET_OS_IOS",
        "DEPLOYMENT_LINKER_FLAGS=-Wl,-ios_version_min,16.0",
        "RC_DARWIN_KERNEL_VERSION=22.6.0", "RC_ProjectSourceVersion=8796.141.3",
        "BUILD_LTO=0", "BOUND_CHECKS=0", "BUILD_WERROR=0", "BUILD_DSYM=0",
        "TIGHTBEAMC=tightbeamc-not-supported", "XNU_KERNEL_CHAINED_FIXUPS=0",
        "MEMORY_SIZE=4294967296", "SYSCTL_HW_PHYSICALCPU=8", "SYSCTL_HW_LOGICALCPU=8",
        f"OBJROOT={objroot}", f"SYMROOT={tree / 'build/xnu/ios-sym'}",
        f"DSTROOT={tree / 'build/xnu/ios-dst'}",
        "LD_KERNEL_LIBS=",
        f"CFLAGS_EXTRA={flags}",
        "prng_random.o_CFLAGS_ADD=-UXNU_SOURCE_CORECRYPTO14",
        "start.o_SFLAGS_ADD=-DXNU_NATIVE_ARCH_TIMER=1",
        "copyio.o_CFLAGS_ADD=-march=armv8.1-a",
        "pcb.o_CFLAGS_ADD=-march=armv8.1-a",
        "platform_tests.o_CFLAGS_ADD=-march=armv8.1-a",
        "startup.o_CFLAGS_ADD=-DXNU_NUWA_TRUST_CACHE_INIT=1",
        "bsd_init.o_CFLAGS_ADD=-DXNU_NUWA_ROOT_AUTH_SKIP=1 -DXNU_NUWA_ROOT_CDIR_REF=1 -DXNU_NUWA_BOOT_TIME=1 -DXNU_NUWA_BATTERY=1 -DXNU_NUWA_TOUCH=1 -DXNU_NUWA_BACKLIGHT=1"
        + (" -DXNU_NUWA_GPU_PROBE=1" if load_gpu_enabled() else ""),
        "kern_exec.o_CFLAGS_ADD=-DXNU_NUWA_EXEC_POLICY_SKIP=1 -DXNU_NUWA_SYSTEMOS_MOUNT=1 -DXNU_NUWA_DATA_MOUNT=1",
        "kern_codesigning.o_CFLAGS_ADD=-DXNU_NUWA_CS_OBSERVE=1",
        "kern_shutdown.o_CFLAGS_ADD=-DXNU_NUWA_REBOOT_OBSERVE=1",
        "vm_unix.o_CFLAGS_ADD=-DVM_UNSAFE_TYPES -DXNU_NUWA_CACHE_LOCATION_SKIP=1",
        "ubc_subr.o_CFLAGS_ADD=-DXNU_NATIVE_CS_HASH_CACHE=1",
        "KernelConfigTables.cpo_CFLAGS_ADD=-DXNU_NATIVE_UFS=1",
    ]


def workspace(output):
    location = os.environ.get("BK_INCREMENTAL_WORKSPACE")
    if not location:
        work = output / "work"
        shutil.rmtree(work, ignore_errors=True)
        work.mkdir(parents=True)
        return work, None, None
    family = Path(location)
    family.mkdir(parents=True, exist_ok=True)
    state_path = family / "state.json"
    try:
        state = json.loads(state_path.read_text())
    except (FileNotFoundError, json.JSONDecodeError):
        state = {}
    work = family / "work"
    if (
        state.get("status") == "complete"
        and state.get("work") == "work"
        and (work / "tree").is_dir()
    ):
        previous = state.get("source_digest")
    else:
        shutil.rmtree(work, ignore_errors=True)
        work.mkdir(parents=True, exist_ok=True)
        previous = None
    state_path.write_text(json.dumps({"status": "building", "work": work.name}) + "\n")
    return work, state_path, previous


def expose_canonical(tree):
    link = CANONICAL_TREE
    if link.is_symlink():
        if Path(os.readlink(link)) == tree and tree.is_dir():
            return link
        link.unlink()
    elif link.exists():
        raise ValueError(f"{link} exists and is not a managed symlink")
    os.symlink(tree, link)
    return link


def component_objects(objpath):
    objects = []
    seen = set()
    root = objpath.resolve()
    for component in COMPONENTS:
        listing = root / component / "DEVELOPMENT" / f"{component}.filelist"
        for line in listing.read_text().splitlines():
            resolved = Path(line).resolve()
            relative = resolved.relative_to(root)
            if relative in seen or not resolved.is_file():
                raise ValueError(f"duplicate or missing XNU object: {line}")
            record = Path(str(resolved) + ".json")
            if not record.is_file():
                raise ValueError(f"missing XNU compile record: {record}")
            seen.add(relative)
            objects.append((relative, resolved, record))
    return objects


def build(headers_archive, output):
    import hashlib
    output.mkdir(parents=True, exist_ok=True)
    work, state_path, previous = workspace(output)
    digest = hashlib.sha256()
    digest.update((os.environ.get("BK_INCREMENTAL_DIGEST") or "").encode())
    digest.update(b"\0")
    with open(headers_archive, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    digest.update(b"\0")
    digest.update(Path(__file__).read_bytes())
    current = digest.hexdigest()
    tree = work / "tree"
    if previous is None or previous != current:
        shutil.rmtree(tree, ignore_errors=True)
        tree.mkdir(parents=True)
        with tarfile.open(headers_archive, "r:") as tf:
            for member in tf.getmembers():
                if member.name.startswith("source/"):
                    member.name = member.name[len("source/"):]
                    tf.extract(member, tree / ".cache/xnu-work", filter="data")
                elif member.name.startswith("fakeroot/"):
                    member.name = member.name[len("fakeroot/"):]
                    tf.extract(member, tree / ".cache/fakeroot", filter="data")

    canonical = expose_canonical(tree)
    objpath = canonical / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
    objpath.mkdir(parents=True, exist_ok=True)
    env = make_environment(canonical)
    top_env = {
        k: v for k, v in env.items()
        if k not in (
            "CURRENT_KERNEL_CONFIG", "CURRENT_ARCH_CONFIG",
            "CURRENT_MACHINE_CONFIG", "CURRENT_BUILD_CONFIG",
            "OBJPATH", "TARGET", "RELATIVE_SOURCE_PATH",
        )
    }
    xnu_dir = canonical / ".cache/xnu-work"
    make = ["/usr/bin/make", "-j8", "-f", str(xnu_dir / "Makefile")]
    common = make_arguments(canonical, tree)
    subprocess.run(["/usr/bin/make", "-C", str(xnu_dir), "MAKEJOBS=-j8", "exporthdrs", *common], env=top_env, check=True)
    targets = [f"build_all_recurse_into_{name}" for name in (*COMPONENTS, "config")]
    subprocess.run([*make, *targets, *common], cwd=objpath, env=env, check=True)
    subprocess.run(
        [*make, "version.o", "lastkerneldataconst.o", "lastkernelconstructor.o", "nonlto.o", *common],
        cwd=objpath,
        env=env,
        check=True,
    )

    objects = component_objects(objpath)
    (output / "link.filelist").write_text("".join(f"objects/{rel.as_posix()}\n" for rel, _, _ in objects))
    with tarfile.open(output / "xnu-objects.tar", "w") as tf:
        for rel, path, rec in objects:
            for arc, src in ((f"objects/{rel.as_posix()}", path), (f"compile-records/{rel.as_posix()}.json", rec)):
                info = tf.gettarinfo(str(src), arcname=arc)
                info.uid = info.gid = info.mtime = 0
                info.uname = info.gname = ""
                with src.open("rb") as f:
                    tf.addfile(info, f)
        for name in METADATA:
            src = objpath / name
            info = tf.gettarinfo(str(src), arcname=f"metadata/{name}")
            info.uid = info.gid = info.mtime = 0
            info.uname = info.gname = ""
            with src.open("rb") as f:
                tf.addfile(info, f)
        export_hdrs = tree / "build/xnu/ios-obj/EXPORT_HDRS"
        for src in sorted(export_hdrs.rglob("*")):
            if src.is_file() and not src.is_symlink():
                rel = src.relative_to(export_hdrs)
                info = tf.gettarinfo(str(src), arcname=f"export-hdrs/{rel.as_posix()}")
                info.uid = info.gid = info.mtime = 0
                info.uname = info.gname = ""
                with src.open("rb") as f:
                    tf.addfile(info, f)
        for comp in ("osfmk", "bsd", "iokit"):
            comp_dir = objpath / comp / "DEVELOPMENT"
            for hdr in sorted(comp_dir.rglob("*.h")):
                if hdr.is_file() and not hdr.is_symlink():
                    rel_hdr = hdr.relative_to(comp_dir)
                    info = tf.gettarinfo(str(hdr), arcname=f"conf-hdrs/{comp}/{rel_hdr.as_posix()}")
                    info.uid = info.gid = info.mtime = 0
                    info.uname = info.gname = ""
                    with hdr.open("rb") as f:
                        tf.addfile(info, f)

    manifest = {
        "scope": "xnu-8796-objects",
        "object_count": len(objects),
        "objects": [{"path": f"objects/{rel.as_posix()}", "sha256": sha256(path)} for rel, path, _ in objects],
        "metadata": [{"path": f"metadata/{name}", "sha256": sha256(objpath / name)} for name in METADATA],
    }
    (output / "objects.json").write_text(json.dumps(manifest, indent=2) + "\n")
    if state_path:
        state_path.write_text(json.dumps({"status": "complete", "work": work.name, "source_digest": current}) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.headers.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
