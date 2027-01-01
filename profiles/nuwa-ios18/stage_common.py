#!/usr/bin/env python3
"""Shared build-tree assembly helpers for nuwa ios-27.0.1-24A446 buildkit stages.

Keep board-specific patch lists and per-stage logic in stage_*.py so changing
one stage never invalidates unrelated buildkit cache nodes (especially xnu-objects).
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import types

BOARD_ROOT = Path(__file__).resolve().parents[2]
NUWA_ROOT = BOARD_ROOT.parent
UPSTREAM_ROOT = (NUWA_ROOT.parent / 'UniXNU-upstream').resolve()
XNU_SRC = (NUWA_ROOT / 'offline-sources' / 'xnu-11417.140.69').resolve()
SM8550_SRC = (NUWA_ROOT / 'UniXNU-sm8550-common').resolve()
UEFI_SRC = Path(os.environ.get('UNIXNU_UEFI', str(NUWA_ROOT / 'uefi-nuwa'))).resolve()
FEEDS_DIR = (UPSTREAM_ROOT / 'out' / 'feeds').resolve()
BK_UNIXNU_OUT = Path(os.environ.get('NUWA_BK_OUT', '/root/nuwa-ios18-bk/unixnu-out')).resolve()
LOCAL_OS_PROFILE = (Path(__file__).resolve().parent / 'os-profile').resolve()

sys.path.insert(0, str(UPSTREAM_ROOT / 'scripts'))
from unixnu import components, feeds, kernel as ux_kernel, patches as ux_patches, profiles as ux_profiles  # noqa: E402,F401
from unixnu import tree as ux_tree  # noqa: E402
from unixnu.config import Context, load_toml, parse_config  # noqa: E402
from unixnu.profiles import resolve_path as resolve_profile_path  # noqa: E402
from unixnu.util import sha256_file  # noqa: E402,F401

# Allow private board-local os-profile (ios-18.6.2-22G100) without modifying read-only UniXNU-upstream.
_orig_profiles_load = ux_profiles.load
def _nuwa_ios18_profiles_load(ctx, allow_fetch=False):
    board = ctx.raw_board.get('board', {})
    os_name = board.get('os_profile')
    if os_name != 'ios-18.6.2-22G100' or not (LOCAL_OS_PROFILE / 'profile.toml').is_file():
        return _orig_profiles_load(ctx, allow_fetch)
    ctx.soc = feeds.resolve_soc(ctx, board.get('soc_source'), allow_fetch)
    os_root = LOCAL_OS_PROFILE
    arch_name = load_toml(os_root / 'profile.toml').get('os', {}).get('arch', 'arm64e')
    ctx.profile_roots = {'arch': ctx.root / 'profiles/arch' / arch_name, 'soc': ctx.soc.path,
                         'os': os_root, 'device': ctx.device}
    ctx.profile_files = [ctx.profile_roots['arch'] / 'profile.toml', ctx.soc.path / 'soc.toml',
                         ctx.profile_roots['os'] / 'profile.toml', ctx.device / 'board.toml']
    result = {}
    for p in ctx.profile_files:
        result = ux_profiles.merge(result, load_toml(p))
    overrides = result.pop('os_overrides', {})
    chosen = dict(overrides.get(os_name, {}))
    removed = chosen.pop('remove', [])
    result = ux_profiles.merge(result, chosen)
    for dotted in removed:
        *parents, leaf = dotted.split('.')
        node = result
        for key in parents:
            node = node.get(key, {})
        node.pop(leaf, None)
    result.setdefault('board', {})['os_profile'] = os_name
    return result
ux_profiles.load = _nuwa_ios18_profiles_load


def _local_feed_modules() -> list[str]:
    mapping = [
        ('refer', 'xnu', XNU_SRC),
        ('soc', 'sm8550', SM8550_SRC),
    ]
    prefixes = {
        ('refer', 'AvailabilityVersions'): 'AvailabilityVersions-*',
        ('refer', 'IOHIDFamily'): 'IOHIDFamily-*',
        ('refer', 'IOStorageFamily'): 'IOStorageFamily-*',
        ('refer', 'corecrypto-2023'): 'corecrypto-2023-*',
        ('refer', 'libdispatch'): 'libdispatch-*',
        ('refer', 'libplatform'): 'libplatform-*',
        ('refer', 'libpthread'): 'libpthread-*',
        ('refer', 'edk2'): 'mu_basecore-*',
        ('driver', 'ShengUfs'): 'ShengUfs-*',
        ('driver', 'Ath12kWifi'): 'Ath12kWifi-*',
    }
    ios18_refer = (NUWA_ROOT / 'offline-sources' / 'ios18-refer').resolve()
    for (kind, name), pattern in prefixes.items():
        pinned = ios18_refer / name
        if pinned.is_dir():
            mapping.append((kind, name, pinned))
            continue
        if FEEDS_DIR.is_dir():
            matches = sorted(p for p in FEEDS_DIR.glob(pattern) if p.is_dir())
            if matches:
                mapping.append((kind, name, matches[0]))
    return [f'{kind}:{name}={path}' for kind, name, path in mapping]


def make_ctx():
    args = types.SimpleNamespace(
        command='build',
        config=None,
        device=str(BOARD_ROOT),
        os=None,
        out=str(BK_UNIXNU_OUT),
        jobs=int(os.environ.get('JOBS', '16')),
        local=None,
        local_driver=None,
        local_kit=None,
        local_patch=None,
        local_script=None,
        local_package=None,
        local_refer=None,
        local_soc=None,
        local_module=_local_feed_modules(),
        uefi=str(UEFI_SRC),
        clang_bin=None,
        edk2=None,
        kernel_sdk=None,
        kernel_tools=None,
        kernelcache=None,
        skip_prelink=False,
        skip_preflight=False,
        kernel=None,
        kernel_arg=[],
        boot_menu_theme=None,
        trust_cache=None,
        owner_trust_cache=None,
        skip_setup=False,
        data_ramdisk=None,
        init_data=False,
        gpu_addon=None,
        gpu_backend=None,
        unique_chip_id=None,
        ipsw=None,
        dry_run=False,
        object=[],
        target='RELEASE',
    )
    ctx = Context(args)
    defconfig_name = ctx.board.get('kernel', {}).get('defconfig', 'nuwa_ios27_defconfig')
    source = ctx.device / 'configs' / defconfig_name
    inputs = [resolve_profile_path(ctx, entry) for entry in ctx.board.get('kernel', {}).get('config_fragments', [])]
    inputs.append(source)
    chunks = []
    for path in inputs:
        contents = path.read_text(encoding='utf-8')
        parse_config(contents)
        chunks.append(contents.rstrip() + '\n')
    merged = '\n'.join(chunks)
    ctx.work.mkdir(parents=True, exist_ok=True)
    ctx.logs.mkdir(parents=True, exist_ok=True)
    if not ctx.config_path.is_file() or ctx.config_path.read_text(encoding='utf-8') != merged:
        ctx.config_path.write_text(merged, encoding='utf-8')
    ctx.remember_config(defconfig_name)
    return ctx


def _isolate_private_copy(target: Path) -> None:
    """Replace a symlinked directory in the build tree with an isolated copy (no .git)."""
    if target.is_symlink():
        origin = target.resolve()
        staging = target.with_name(f'.{target.name}.private-copy')
        if staging.exists() or staging.is_symlink():
            shutil.rmtree(staging) if staging.is_dir() and not staging.is_symlink() else staging.unlink()
        shutil.copytree(origin, staging, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))
        target.unlink()
        staging.rename(target)


def sync_private_copy(origin: Path, target: Path) -> None:
    """Refresh an isolated copy of origin at target without touching origin or copying .git."""
    if target.is_symlink():
        target.unlink()
    elif target.exists():
        shutil.rmtree(target)
    shutil.copytree(origin.resolve(), target, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))


def apply_patch_in_private_dir(target: Path, patch_file: Path, marker_rel: str, marker_text: str) -> None:
    if target.is_symlink():
        raise RuntimeError(f'Refusing to patch symlink: {target}')
    if (target / '.git').exists():
        raise RuntimeError(f'Refusing to patch git checkout in place: {target}')
    env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(target.parent.resolve()))
    rev = subprocess.run(['git', 'apply', '--reverse', '--check', str(patch_file.resolve())],
                         cwd=str(target), env=env, capture_output=True)
    if rev.returncode != 0:
        subprocess.run(['git', 'apply', '--check', str(patch_file.resolve())],
                       cwd=str(target), env=env, check=True)
        subprocess.run(['git', 'apply', str(patch_file.resolve())],
                       cwd=str(target), env=env, check=True)
    subprocess.run(['git', 'apply', '--reverse', '--check', str(patch_file.resolve())],
                   cwd=str(target), env=env, check=True)
    if marker_text not in (target / marker_rel).read_text(encoding='utf-8'):
        raise RuntimeError(f'Expected marker {marker_text!r} missing in {target / marker_rel}')


def assemble_tree(ctx):
    modules = feeds.resolve(ctx)
    ctx.modules = modules
    for rel in ('drivers/AppleKeyStoreState', 'drivers/ShengUfs', 'drivers/RamBlock', 'drivers/Adreno740', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        p = ctx.tree / rel
        if p.exists() and not p.is_symlink() and p.is_dir():
            shutil.rmtree(p)
    ux_tree.assemble(ctx, modules)
    for rel in ('drivers/AppleKeyStoreState', 'drivers/ShengUfs', 'drivers/RamBlock', 'drivers/Adreno740', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        _isolate_private_copy(ctx.tree / rel)
    mirror = BK_UNIXNU_OUT.parent / 'offline-downloads'
    if mirror.is_dir():
        for rel in ('linux/Libc', 'linux/llvm-project', 'adreno-source', 'linux-dts', 'sources'):
            src = mirror / rel
            dst = ctx.tree / '.cache' / rel
            if src.is_dir() and not dst.exists():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copytree(src, dst, symlinks=True)
    return modules


def build_env(ctx, modules):
    home = Path(os.environ.get('HOME', '/tmp'))
    gitconfig = home / '.gitconfig'
    if not gitconfig.is_file() or 'directory = *' not in gitconfig.read_text(encoding='utf-8', errors='replace'):
        home.mkdir(parents=True, exist_ok=True)
        gitconfig.write_text('[safe]\n\tdirectory = *\n', encoding='utf-8')
    env = dict(os.environ)
    env['ZERO_AR_DATE'] = '1'
    env['UNIXNU_DEVICE'] = str(ctx.device)
    env['UNIXNU_UEFI'] = str(UEFI_SRC)
    env.update(ux_kernel.linux_env(ctx))
    env.update(ux_kernel.xnu_env(ctx))
    env.update(ux_kernel.version_env(modules, ctx))
    os_profile = ctx.profile_roots['os'] / 'profile.toml'
    if os_profile.is_file():
        import tomllib
        doc = tomllib.loads(os_profile.read_text(encoding='utf-8'))
        name_map = {
            'libplatform': 'LIBPLATFORM',
            'libdispatch': 'LIBDISPATCH',
            'AvailabilityVersions': 'AVAILABILITYVERSIONS',
            'libpthread': 'LIBPTHREAD',
            'IOStorageFamily': 'IOSTORAGEFAMILY',
        }
        for src in doc.get('source', []):
            prefix = name_map.get(src.get('name'))
            if not prefix:
                continue
            if src.get('ref'):
                env.setdefault(f'UNIXNU_{prefix}_TAG', src['ref'])
            if src.get('commit'):
                env.setdefault(f'UNIXNU_{prefix}_COMMIT', src['commit'])
    env['JOBS'] = str(ctx.jobs)
    generated = ctx.tree / 'build/generated'
    generated.mkdir(parents=True, exist_ok=True)
    env['UNIXNU_GENERATED_DIR'] = str(generated)
    env['PATH'] = ux_kernel.toolchain_path(env.get('PATH'))
    ccache_bin = env.get('BK_OBJECT_CACHE_WRAPPER', '').strip()
    ccache_dir = env.get('CCACHE_DIR', '').strip()
    real_cross_clang = env.get('CROSS_CLANG', '').strip()
    if ccache_bin and ccache_dir and real_cross_clang and Path(ccache_bin).is_file():
        env['CCACHE_BASEDIR'] = '/'
        env['CCACHE_NOHASHDIR'] = '1'
        env['CCACHE_COMPILERCHECK'] = 'content'
        env['CCACHE_SLOPPINESS'] = 'locale,time_macros'
        wrap_dir = ctx.work / '.nuwa-ccache-bin'
        wrap_dir.mkdir(parents=True, exist_ok=True)
        wrap_path = wrap_dir / 'cross-clang'
        wrap_body = (
            '#!/bin/sh\n'
            f'exec {shlex.quote(ccache_bin)} {shlex.quote(real_cross_clang)} "$@"\n'
        )
        if not wrap_path.is_file() or wrap_path.read_text(encoding='utf-8') != wrap_body:
            wrap_path.write_text(wrap_body, encoding='utf-8')
            wrap_path.chmod(0o755)
        env['CROSS_CLANG'] = str(wrap_path)
    return env


def run_cmd(cmd, cwd, env, log_file=None):
    if log_file is not None:
        Path(log_file).parent.mkdir(parents=True, exist_ok=True)
        with open(log_file, 'wb') as stream:
            done = subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env,
                                  stdout=stream, stderr=subprocess.STDOUT)
        if done.returncode != 0:
            tail = Path(log_file).read_text(errors='replace')[-6000:]
            raise RuntimeError(f'Command failed ({done.returncode}): {cmd}\n{tail}')
        return
    subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env, check=True)


def run_archive_entry(ctx, modules, env, kind, entry, label):
    if kind == 'component':
        spec = entry
        module = modules[(spec['kind'], spec['id'])]
        replacements = {'tree': str(ctx.tree), 'component': str(module.path), 'out': str(ctx.work)}
        parts = [part.format(**replacements) for part in spec['build']]
    else:
        parts = shlex.split(entry)
    executable = Path(parts[0])
    if executable.suffix in ('.py', '.sh'):
        script = executable if executable.is_absolute() else ctx.tree / 'scripts' / executable
        if not script.is_file():
            raise RuntimeError(f'{label}: build script missing: {script}')
        parts = ['python3' if executable.suffix == '.py' else 'bash', str(script), *parts[1:]]
    run_cmd(parts, cwd=ctx.tree, env=env, log_file=ctx.logs / f'{label}.log')
    components.sync_outputs(ctx, modules)


def patch_apple_key_store_state(ctx) -> None:
    """Create a private copy of AppleKeyStoreState and apply nuwa #21 patches."""
    aks_dir = ctx.tree / 'drivers/AppleKeyStoreState'
    sync_private_copy(UPSTREAM_ROOT / 'drivers/AppleKeyStoreState', aks_dir)

    # Heap-allocate the 4 KiB zero-fill buffer to prevent 4K kernel stack overflow (#21).
    kb_file = aks_dir / 'NativeKeyStoreKeybagFile.h'
    if kb_file.is_file():
        kb_txt = kb_file.read_text(encoding='utf-8')
        old_zeros = (
            "        uint8_t zeros[unixnu::aks_keybag::kSlotSize];\n"
            "        memset(zeros, 0, sizeof zeros);\n"
            "        int resid = 0;\n"
            "        for (uint32_t s = 0; s < 2u && !err; ++s) {\n"
            "            err = vn_rdwr(UIO_WRITE, vp, reinterpret_cast<char *>(zeros),\n"
            "                          static_cast<int>(sizeof zeros),\n"
            "                          static_cast<off_t>(s) * static_cast<off_t>(sizeof zeros),\n"
            "                          UIO_SYSSPACE, IO_UNIT, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));\n"
            "            if (!err && resid != 0) err = EIO;\n"
            "        }"
        )
        new_zeros = (
            "        constexpr size_t kZeroSz = unixnu::aks_keybag::kSlotSize;\n"
            "        uint8_t *zeros = static_cast<uint8_t *>(IOMallocData(kZeroSz));\n"
            "        if (!zeros) {\n"
            "            err = ENOMEM;\n"
            "        } else {\n"
            "            memset(zeros, 0, kZeroSz);\n"
            "            int resid = 0;\n"
            "            for (uint32_t s = 0; s < 2u && !err; ++s) {\n"
            "                err = vn_rdwr(UIO_WRITE, vp, reinterpret_cast<char *>(zeros),\n"
            "                              static_cast<int>(kZeroSz),\n"
            "                              static_cast<off_t>(s) * static_cast<off_t>(kZeroSz),\n"
            "                              UIO_SYSSPACE, IO_UNIT, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));\n"
            "                if (!err && resid != 0) err = EIO;\n"
            "            }\n"
            "            IOFreeData(zeros, kZeroSz);\n"
            "        }"
        )
        if old_zeros in kb_txt:
            kb_file.write_text(kb_txt.replace(old_zeros, new_zeros, 1), encoding='utf-8')

    # Heap-allocate large AKS stack buffers + apply #21 iOS 18 wire contract fixes.
    aks_ev = aks_dir / 'NativeKeyStoreEvents.cpp'
    if aks_ev.is_file():
        ev_txt = aks_ev.read_text(encoding='utf-8')
        old_out = (
            "    uint8_t outRaw[3584];\n"
            "    unixnu::aks_refkey::DerBuf outBuf{outRaw, sizeof outRaw};\n"
            "    int32_t bag = static_cast<int32_t>(static_cast<uint32_t>(args->scalarInput[0]));\n"
            "    int32_t rc = unixnu::aks_refkey::handleRefKeyMethod(\n"
            "        crypto, bag, static_cast<const uint8_t *>(args->structureInput), args->structureInputSize, outBuf);\n"
            "    if (rc != unixnu::aks_refkey::kReturnSuccess) {\n"
            "        unixnu::aks_refkey::wipeBytes(outRaw, sizeof outRaw);\n"
            "        return static_cast<IOReturn>(rc);\n"
            "    }\n"
            "    IOReturn writeRc = kIOReturnSuccess;\n"
            "    if (outBuf.len > 0) {\n"
            "        writeRc = writeOutput(args, outBuf.data, outBuf.len);\n"
            "    } else if (args->structureOutputDescriptor) {\n"
            "        args->structureOutputDescriptorSize = 0;\n"
            "    } else {\n"
            "        args->structureOutputSize = 0;\n"
            "    }\n"
            "    unixnu::aks_refkey::wipeBytes(outRaw, sizeof outRaw);\n"
            "    return writeRc;"
        )
        new_out = (
            "    constexpr size_t kOutRawSz = 3584u;\n"
            "    uint8_t *outRaw = static_cast<uint8_t *>(IOMallocData(kOutRawSz));\n"
            "    if (!outRaw) return kIOReturnNoMemory;\n"
            "    unixnu::aks_refkey::DerBuf outBuf{outRaw, kOutRawSz};\n"
            "    int32_t bag = static_cast<int32_t>(static_cast<uint32_t>(args->scalarInput[0]));\n"
            "    int32_t rc = unixnu::aks_refkey::handleRefKeyMethod(\n"
            "        crypto, bag, static_cast<const uint8_t *>(args->structureInput), args->structureInputSize, outBuf);\n"
            "    if (rc != unixnu::aks_refkey::kReturnSuccess) {\n"
            "        unixnu::aks_refkey::wipeBytes(outRaw, kOutRawSz);\n"
            "        IOFreeData(outRaw, kOutRawSz);\n"
            "        return static_cast<IOReturn>(rc);\n"
            "    }\n"
            "    IOReturn writeRc = kIOReturnSuccess;\n"
            "    if (outBuf.len > 0) {\n"
            "        writeRc = writeOutput(args, outBuf.data, outBuf.len);\n"
            "    } else if (args->structureOutputDescriptor) {\n"
            "        args->structureOutputDescriptorSize = 0;\n"
            "    } else {\n"
            "        args->structureOutputSize = 0;\n"
            "    }\n"
            "    unixnu::aks_refkey::wipeBytes(outRaw, kOutRawSz);\n"
            "    IOFreeData(outRaw, kOutRawSz);\n"
            "    return writeRc;"
        )
        if old_out in ev_txt:
            ev_txt = ev_txt.replace(old_out, new_out, 1)

        old_decl = 'extern "C" void native_aks_call(uint32_t selector, int32_t result);'
        new_decl = (
            'extern "C" int nuwa_acm_lookup_passphrase(const uint8_t handle16[16], int prefer_new_data,\n'
            '                                          uint8_t *out, size_t out_cap, size_t *out_len)\n'
            '    __attribute__((weak_import));\n'
            'static inline int nuwaAksParsePackedVerifyBuf(const uint8_t *packed, size_t packedLen,\n'
            '                                              size_t maxPwLen,\n'
            '                                              const uint8_t **pwOut, size_t *pwLenOut) {\n'
            '    if (!packed || packedLen < 4u || !pwOut || !pwLenOut) return 0;\n'
            '    const uint32_t w0 = static_cast<uint32_t>(packed[0]) |\n'
            '                        (static_cast<uint32_t>(packed[1]) << 8) |\n'
            '                        (static_cast<uint32_t>(packed[2]) << 16) |\n'
            '                        (static_cast<uint32_t>(packed[3]) << 24);\n'
            '    if (packedLen >= 8u && w0 >= 1u && w0 <= 8u) {\n'
            '        const uint32_t w1 = static_cast<uint32_t>(packed[4]) |\n'
            '                            (static_cast<uint32_t>(packed[5]) << 8) |\n'
            '                            (static_cast<uint32_t>(packed[6]) << 16) |\n'
            '                            (static_cast<uint32_t>(packed[7]) << 24);\n'
            '        if (w1 > 0u && 8u + static_cast<size_t>(w1) <= packedLen) {\n'
            '            const size_t aligned1 = (static_cast<size_t>(w1) + 3u) & ~static_cast<size_t>(3u);\n'
            '            if (w0 > 1u || 8u + aligned1 == packedLen) {\n'
            '                if (static_cast<size_t>(w1) > maxPwLen) return 0;\n'
            '                *pwOut = packed + 8u;\n'
            '                *pwLenOut = static_cast<size_t>(w1);\n'
            '                return 1;\n'
            '            }\n'
            '        }\n'
            '    }\n'
            '    if (w0 > 0u && static_cast<size_t>(w0) <= maxPwLen && 4u + static_cast<size_t>(w0) <= packedLen) {\n'
            '        *pwOut = packed + 4u;\n'
            '        *pwLenOut = static_cast<size_t>(w0);\n'
            '        return 1;\n'
            '    }\n'
            '    return 0;\n'
            '}\n'
            'static inline void nuwaResolveAcmIfHandle(const uint8_t *in, size_t inLen, int preferNew,\n'
            '                                          uint8_t *out, size_t outCap,\n'
            '                                          const uint8_t **ptrOut, size_t *lenOut) {\n'
            '    *ptrOut = in;\n'
            '    *lenOut = inLen;\n'
            '    if (in && inLen == 16u && &nuwa_acm_lookup_passphrase) {\n'
            '        size_t resolvedLen = 0u;\n'
            '        if (nuwa_acm_lookup_passphrase(in, preferNew, out, outCap, &resolvedLen) && resolvedLen > 0u) {\n'
            '            *ptrOut = out;\n'
            '            *lenOut = resolvedLen;\n'
            '        }\n'
            '    }\n'
            '}\n'
            'extern "C" void native_aks_call(uint32_t selector, int32_t result);'
        )
        assert old_decl in ev_txt, 'NativeKeyStoreEvents.cpp: old_decl not found'
        ev_txt = ev_txt.replace(old_decl, new_decl, 1)

        old_uc_hdr = '    IOReturn clientClose() override { terminate(); return kIOReturnSuccess; }'
        new_uc_hdr = (
            '    void notifyKeybagState(bool firstUnlock) {\n'
            '        if (IOService *svc = getProvider()) {\n'
            '            svc->messageClients(0xe3ffd00du);\n'
            '            if (firstUnlock) svc->messageClients(0xe3ffd00fu);\n'
            '        }\n'
            '    }\n'
            '    IOReturn clientClose() override { terminate(); return kIOReturnSuccess; }'
        )
        assert old_uc_hdr in ev_txt, 'NativeKeyStoreEvents.cpp: old_uc_hdr not found'
        ev_txt = ev_txt.replace(old_uc_hdr, new_uc_hdr, 1)

        old_lock = (
            '            if (useKb) {\n'
            '                KeybagLockGuard guard;\n'
            '                rc = static_cast<IOReturn>(gKeybag.lock());\n'
            '                if (rc == kIOReturnSuccess) __atomic_store_n(&gSoftDeviceLocked, 1u, __ATOMIC_RELEASE);\n'
            '                break;\n'
            '            }'
        )
        new_lock = (
            '            if (useKb) {\n'
            '                {\n'
            '                    KeybagLockGuard guard;\n'
            '                    rc = static_cast<IOReturn>(gKeybag.lock());\n'
            '                }\n'
            '                if (rc == kIOReturnSuccess) {\n'
            '                    __atomic_store_n(&gSoftDeviceLocked, 1u, __ATOMIC_RELEASE);\n'
            '                    notifyKeybagState(false);\n'
            '                }\n'
            '                break;\n'
            '            }'
        )
        assert old_lock in ev_txt, 'NativeKeyStoreEvents.cpp: old_lock not found'
        ev_txt = ev_txt.replace(old_lock, new_lock, 1)

        old_unlock = (
            '                if (snap.initialized && snap.hasPasscode) {\n'
            '                    const uint8_t *pass = static_cast<const uint8_t *>(args->structureInput);\n'
            '                    const size_t passLen = args->structureInputSize;\n'
            '                    if (!pass || passLen == 0u) {\n'
            '                        KeybagLockGuard guard;\n'
            '                        rc = gKeybag.isLocked() ? kAksNotPermitted : kIOReturnSuccess;\n'
            '                        break;\n'
            '                    }\n'
            '                    auto cb = makeKeybagCallbacks();\n'
            '                    unixnu::aks_keybag::PreparedKey prep;\n'
            '                    if (!unixnu::aks_keybag::KeybagEngine::derivePasscodeKey(\n'
            '                            cb, pass, passLen, snap.salt, snap.kdf, prep)) {\n'
            '                        rc = kIOReturnBadArgument;\n'
            '                        break;\n'
            '                    }\n'
            '                    KeybagLockGuard guard;\n'
            '                    rc = static_cast<IOReturn>(gKeybag.unlockWithPrepared(prep, cb));\n'
            '                    if (rc == kIOReturnSuccess) __atomic_store_n(&gSoftDeviceLocked, 0u, __ATOMIC_RELEASE);\n'
            '                    break;\n'
            '                }'
        )
        new_unlock = (
            '                if (snap.initialized && snap.hasPasscode) {\n'
            '                    uint8_t rawBuf[kMaxPasscodeBytes];\n'
            '                    uint8_t acmBuf[kMaxPasscodeBytes];\n'
            '                    memset(rawBuf, 0, sizeof rawBuf);\n'
            '                    memset(acmBuf, 0, sizeof acmBuf);\n'
            '                    const uint8_t *raw = static_cast<const uint8_t *>(args->structureInput);\n'
            '                    size_t rawLen = args->structureInputSize;\n'
            '                    if ((!raw || rawLen == 0u) && args->scalarInputCount >= 3 && args->scalarInput &&\n'
            '                        args->scalarInput[1] != 0 && args->scalarInput[2] > 0) {\n'
            '                        const uint64_t ulen = args->scalarInput[2];\n'
            '                        if (ulen > kMaxPasscodeBytes ||\n'
            '                            native_aks_keybag_copyin(args->scalarInput[1], rawBuf, static_cast<size_t>(ulen)) != 0) {\n'
            '                            unixnu::aks_crypto::wipeMemory(rawBuf, sizeof rawBuf);\n'
            '                            rc = kIOReturnBadArgument;\n'
            '                            break;\n'
            '                        }\n'
            '                        raw = rawBuf;\n'
            '                        rawLen = static_cast<size_t>(ulen);\n'
            '                    }\n'
            '                    if (!raw || rawLen == 0u) {\n'
            '                        unixnu::aks_crypto::wipeMemory(rawBuf, sizeof rawBuf);\n'
            '                        KeybagLockGuard guard;\n'
            '                        rc = gKeybag.isLocked() ? kAksNotPermitted : kIOReturnSuccess;\n'
            '                        break;\n'
            '                    }\n'
            '                    const uint8_t *pass = nullptr;\n'
            '                    size_t passLen = 0u;\n'
            '                    nuwaResolveAcmIfHandle(raw, rawLen, 0, acmBuf, sizeof acmBuf, &pass, &passLen);\n'
            '                    auto cb = makeKeybagCallbacks();\n'
            '                    unixnu::aks_keybag::PreparedKey prep;\n'
            '                    const bool derived = unixnu::aks_keybag::KeybagEngine::derivePasscodeKey(\n'
            '                        cb, pass, passLen, snap.salt, snap.kdf, prep);\n'
            '                    unixnu::aks_crypto::wipeMemory(rawBuf, sizeof rawBuf);\n'
            '                    unixnu::aks_crypto::wipeMemory(acmBuf, sizeof acmBuf);\n'
            '                    if (!derived) {\n'
            '                        rc = kIOReturnBadArgument;\n'
            '                        break;\n'
            '                    }\n'
            '                    bool wasFirstUnlock = false;\n'
            '                    {\n'
            '                        KeybagLockGuard guard;\n'
            '                        wasFirstUnlock = (gKeybag.stateFlags() & kUnlockedSinceBoot) == 0;\n'
            '                        rc = static_cast<IOReturn>(gKeybag.unlockWithPrepared(prep, cb));\n'
            '                    }\n'
            '                    if (rc == kIOReturnSuccess) {\n'
            '                        __atomic_store_n(&gSoftDeviceLocked, 0u, __ATOMIC_RELEASE);\n'
            '                        notifyKeybagState(wasFirstUnlock);\n'
            '                    }\n'
            '                    break;\n'
            '                }'
        )
        assert old_unlock in ev_txt, 'NativeKeyStoreEvents.cpp: old_unlock not found'
        ev_txt = ev_txt.replace(old_unlock, new_unlock, 1)

        old_wrap = (
            '    if (keybagModeEnabled()) {\n'
            '        KeybagLockGuard guard;\n'
            '        if (gKeybag.isInitialized() && gKeybag.hasPasscode()) {\n'
            '            uint8_t kbBlob[unixnu::aks_keybag::kWrapMaxBlobBytes];\n'
            '            size_t outLen = 0;\n'
            '            uint32_t pclass = static_cast<uint32_t>(args->scalarInput[1]);\n'
            '            int32_t krc = gKeybag.wrapKey(pclass, static_cast<const uint8_t *>(args->structureInput), n,\n'
            '                                          kbBlob, sizeof kbBlob, outLen);\n'
            '            if (krc != unixnu::aks_keybag::kStatusSuccess) {\n'
            '                unixnu::aks_crypto::wipeMemory(kbBlob, sizeof kbBlob);\n'
            '                return static_cast<IOReturn>(krc);\n'
            '            }\n'
            '            IOReturn rc = writeOutput(args, kbBlob, outLen);\n'
            '            unixnu::aks_crypto::wipeMemory(kbBlob, sizeof kbBlob);\n'
            '            if (rc == kIOReturnSuccess) args->scalarOutput[0] = args->scalarInput[1];\n'
            '            return rc;\n'
            '        }\n'
            '    }'
        )
        new_wrap = (
            '    if (keybagModeEnabled()) {\n'
            '        KeybagLockGuard guard;\n'
            '        if (gKeybag.isInitialized() && gKeybag.hasPasscode()) {\n'
            '            uint8_t kbBlob[unixnu::aks_keybag::kWrapMaxBlobBytes];\n'
            '            size_t outLen = 0;\n'
            '            uint32_t pclass = static_cast<uint32_t>(args->scalarInput[1]);\n'
            '            int32_t krc = gKeybag.wrapKey(pclass, static_cast<const uint8_t *>(args->structureInput), n,\n'
            '                                          kbBlob, sizeof kbBlob, outLen);\n'
            '            if (krc != unixnu::aks_keybag::kStatusSuccess) {\n'
            '                unixnu::aks_crypto::wipeMemory(kbBlob, sizeof kbBlob);\n'
            '                return static_cast<IOReturn>(krc);\n'
            '            }\n'
            '            const size_t outCap = args->structureOutputDescriptor\n'
            '                ? static_cast<size_t>(args->structureOutputDescriptor->getLength())\n'
            '                : static_cast<size_t>(args->structureOutputSize);\n'
            '            if (outCap >= outLen) {\n'
            '                IOReturn rc = writeOutput(args, kbBlob, outLen);\n'
            '                unixnu::aks_crypto::wipeMemory(kbBlob, sizeof kbBlob);\n'
            '                if (rc == kIOReturnSuccess) args->scalarOutput[0] = args->scalarInput[1];\n'
            '                return rc;\n'
            '            }\n'
            '            unixnu::aks_crypto::wipeMemory(kbBlob, sizeof kbBlob);\n'
            '        }\n'
            '    }'
        )
        assert old_wrap in ev_txt, 'NativeKeyStoreEvents.cpp: old_wrap not found'
        ev_txt = ev_txt.replace(old_wrap, new_wrap, 1)

        old_chg = (
            '            if (newLen == 0) {\n'
            '                rc = static_cast<IOReturn>(native_aks_remove_passcode_kernel(oldBuf, oldLen));\n'
            '            } else {\n'
            '                rc = static_cast<IOReturn>(native_aks_set_passcode_kernel(\n'
            '                    oldBuf, oldLen, newBuf, newLen, unixnu::aks_keybag::kKdfArgon2id));\n'
            '            }\n'
            '            unixnu::aks_crypto::wipeMemory(oldBuf, sizeof oldBuf);\n'
            '            unixnu::aks_crypto::wipeMemory(newBuf, sizeof newBuf);\n'
            '            if (rc == kIOReturnSuccess) {\n'
            '                args->scalarOutput[0] = 0;\n'
            '                args->scalarOutputCount = 1;\n'
            '            } else {'
        )
        new_chg = (
            '            uint8_t oldAcm[kMaxPasscodeBytes];\n'
            '            uint8_t newAcm[kMaxPasscodeBytes];\n'
            '            memset(oldAcm, 0, sizeof oldAcm);\n'
            '            memset(newAcm, 0, sizeof newAcm);\n'
            '            const uint8_t *oldPw = oldBuf;\n'
            '            size_t oldPwLen = oldLen;\n'
            '            const uint8_t *newPw = newBuf;\n'
            '            size_t newPwLen = newLen;\n'
            '            nuwaResolveAcmIfHandle(oldBuf, oldLen, 0, oldAcm, sizeof oldAcm, &oldPw, &oldPwLen);\n'
            '            nuwaResolveAcmIfHandle(newBuf, newLen, 1, newAcm, sizeof newAcm, &newPw, &newPwLen);\n'
            '            if (!snapshotKeybag().hasPasscode) { oldPwLen = 0u; }\n'
            '            if (newPwLen == 0) {\n'
            '                rc = static_cast<IOReturn>(native_aks_remove_passcode_kernel(oldPw, oldPwLen));\n'
            '            } else {\n'
            '                rc = static_cast<IOReturn>(native_aks_set_passcode_kernel(\n'
            '                    oldPw, oldPwLen, newPw, newPwLen, unixnu::aks_keybag::kKdfArgon2id));\n'
            '            }\n'
            '            unixnu::aks_crypto::wipeMemory(oldBuf, sizeof oldBuf);\n'
            '            unixnu::aks_crypto::wipeMemory(newBuf, sizeof newBuf);\n'
            '            unixnu::aks_crypto::wipeMemory(oldAcm, sizeof oldAcm);\n'
            '            unixnu::aks_crypto::wipeMemory(newAcm, sizeof newAcm);\n'
            '            if (rc == kIOReturnSuccess) {\n'
            '                notifyKeybagState(false);\n'
            '                args->scalarOutput[0] = 1;\n'
            '                args->scalarOutputCount = 1;\n'
            '            } else {'
        )
        assert old_chg in ev_txt, 'NativeKeyStoreEvents.cpp: old_chg not found'
        ev_txt = ev_txt.replace(old_chg, new_chg, 1)

        old_verify = (
            '            // Item 0 format: little-endian u32 length followed by payload bytes padded to 4 bytes.\n'
            '            const uint32_t passLen = static_cast<uint32_t>(packed[0]) |\n'
            '                                     (static_cast<uint32_t>(packed[1]) << 8) |\n'
            '                                     (static_cast<uint32_t>(packed[2]) << 16) |\n'
            '                                     (static_cast<uint32_t>(packed[3]) << 24);\n'
            '            if (passLen == 0u || passLen > kMaxPasscodeBytes ||\n'
            '                static_cast<uint64_t>(4u) + passLen > packedLen) {\n'
            '                unixnu::aks_crypto::wipeMemory(packed, sizeof packed);\n'
            '                rc = kIOReturnBadArgument;\n'
            '                break;\n'
            '            }\n'
            '            auto cb = makeKeybagCallbacks();\n'
            '            unixnu::aks_keybag::PreparedKey prep;\n'
            '            const bool derived = unixnu::aks_keybag::KeybagEngine::derivePasscodeKey(\n'
            '                cb, packed + 4, passLen, snap.salt, snap.kdf, prep);\n'
            '            unixnu::aks_crypto::wipeMemory(packed, sizeof packed);'
        )
        new_verify = (
            '            const uint8_t *rawPw = nullptr;\n'
            '            size_t rawPwLen = 0u;\n'
            '            if (!nuwaAksParsePackedVerifyBuf(packed, static_cast<size_t>(packedLen),\n'
            '                                             kMaxPasscodeBytes, &rawPw, &rawPwLen)) {\n'
            '                unixnu::aks_crypto::wipeMemory(packed, sizeof packed);\n'
            '                rc = kIOReturnBadArgument;\n'
            '                break;\n'
            '            }\n'
            '            uint8_t acmBuf[kMaxPasscodeBytes];\n'
            '            memset(acmBuf, 0, sizeof acmBuf);\n'
            '            const uint8_t *pw = rawPw;\n'
            '            size_t pwLen = rawPwLen;\n'
            '            nuwaResolveAcmIfHandle(rawPw, rawPwLen, 0, acmBuf, sizeof acmBuf, &pw, &pwLen);\n'
            '            auto cb = makeKeybagCallbacks();\n'
            '            unixnu::aks_keybag::PreparedKey prep;\n'
            '            const bool derived = unixnu::aks_keybag::KeybagEngine::derivePasscodeKey(\n'
            '                cb, pw, pwLen, snap.salt, snap.kdf, prep);\n'
            '            unixnu::aks_crypto::wipeMemory(packed, sizeof packed);\n'
            '            unixnu::aks_crypto::wipeMemory(acmBuf, sizeof acmBuf);'
        )
        assert old_verify in ev_txt, 'NativeKeyStoreEvents.cpp: old_verify not found'
        ev_txt = ev_txt.replace(old_verify, new_verify, 1)

        old_verify_cnt = '            if (args->scalarInputCount != 5 || !args->scalarInput) {'
        new_verify_cnt = '            if (args->scalarInputCount < 4 || args->scalarInputCount > 5 || !args->scalarInput) {'
        assert old_verify_cnt in ev_txt, 'NativeKeyStoreEvents.cpp: old_verify_cnt not found'
        ev_txt = ev_txt.replace(old_verify_cnt, new_verify_cnt, 1)

        old_epilogue = '        case kSelChangeSecretEpilogue:'
        new_epilogue = (
            '        case 30:\n'
            '            args->scalarOutputCount = 0;\n'
            '            rc = kIOReturnSuccess;\n'
            '            break;\n'
            '        case kSelChangeSecretEpilogue:\n'
            '        case 105:'
        )
        assert old_epilogue in ev_txt, 'NativeKeyStoreEvents.cpp: old_epilogue not found'
        ev_txt = ev_txt.replace(old_epilogue, new_epilogue, 1)
        aks_ev.write_text(ev_txt, encoding='utf-8')

    aks_rk = aks_dir / 'NativeKeyStoreRefKey.h'
    if aks_rk.is_file():
        rk_txt = aks_rk.read_text(encoding='utf-8')
        old_scratch = (
            "    uint8_t outerScratch[1024];\n"
            "    DictEntrySpec outerSpecs[2];\n"
            "    size_t outerCount = 0;\n"
            "    outerSpecs[outerCount++] = {\"rk\", innerRk.view()};\n"
            "    if (ed.data) outerSpecs[outerCount++] = {\"ed\", ed};\n"
            "    blobOut.reset();\n"
            "    if (!writeSortedDict(blobOut, outerSpecs, outerCount, outerScratch, sizeof outerScratch)) {\n"
            "        return kReturnNoSpace;\n"
            "    }\n"
            "    return kReturnSuccess;"
        )
        new_scratch = (
            "#ifdef KERNEL\n"
            "    constexpr size_t kOuterScratchSz = 1024u;\n"
            "    uint8_t *outerScratch = static_cast<uint8_t *>(IOMallocData(kOuterScratchSz));\n"
            "    if (!outerScratch) return kReturnNoSpace;\n"
            "#else\n"
            "    constexpr size_t kOuterScratchSz = 1024u;\n"
            "    uint8_t outerScratch[kOuterScratchSz];\n"
            "#endif\n"
            "    DictEntrySpec outerSpecs[2];\n"
            "    size_t outerCount = 0;\n"
            "    outerSpecs[outerCount++] = {\"rk\", innerRk.view()};\n"
            "    if (ed.data) outerSpecs[outerCount++] = {\"ed\", ed};\n"
            "    blobOut.reset();\n"
            "    const bool outerOk = writeSortedDict(blobOut, outerSpecs, outerCount, outerScratch, kOuterScratchSz);\n"
            "#ifdef KERNEL\n"
            "    wipeBytes(outerScratch, kOuterScratchSz);\n"
            "    IOFreeData(outerScratch, kOuterScratchSz);\n"
            "#endif\n"
            "    if (!outerOk) {\n"
            "        return kReturnNoSpace;\n"
            "    }\n"
            "    return kReturnSuccess;"
        )
        old_blob = (
            "        uint8_t blobRaw[1024];\n"
            "        uint8_t cipherRaw[kMaxPlaintextSize + 64];\n"
            "        DerBuf blobDer{blobRaw, sizeof blobRaw};\n"
            "        DerBuf cipherDer{cipherRaw, sizeof cipherRaw};\n"
            "        int32_t r = buildRefKeyBlob(crypto, keyClass, keyType, edDer, keyId, blobDer);\n"
            "        if (!r) r = sealPayload(crypto, keyClass, keyId, plain, cipherDer);\n"
            "        wipeBytes(keyId, sizeof keyId);\n"
            "        if (r) return r;"
        )
        new_blob = (
            "#ifdef KERNEL\n"
            "        constexpr size_t kBlobRawSz = 1024u;\n"
            "        uint8_t *blobRaw = static_cast<uint8_t *>(IOMallocData(kBlobRawSz));\n"
            "        if (!blobRaw) return kReturnNoSpace;\n"
            "#else\n"
            "        constexpr size_t kBlobRawSz = 1024u;\n"
            "        uint8_t blobRaw[kBlobRawSz];\n"
            "#endif\n"
            "        uint8_t cipherRaw[kMaxPlaintextSize + 64];\n"
            "        DerBuf blobDer{blobRaw, kBlobRawSz};\n"
            "        DerBuf cipherDer{cipherRaw, sizeof cipherRaw};\n"
            "        int32_t r = buildRefKeyBlob(crypto, keyClass, keyType, edDer, keyId, blobDer);\n"
            "        if (!r) r = sealPayload(crypto, keyClass, keyId, plain, cipherDer);\n"
            "        wipeBytes(keyId, sizeof keyId);\n"
            "        if (r) {\n"
            "#ifdef KERNEL\n"
            "            wipeBytes(blobRaw, kBlobRawSz);\n"
            "            IOFreeData(blobRaw, kBlobRawSz);\n"
            "#endif\n"
            "            return r;\n"
            "        }"
        )
        old_blob_ret = (
            "        writeOctet(out, cipherDer.data, cipherDer.len);\n"
            "        writeOctet(out, blobDer.data, blobDer.len);\n"
            "        return out.ok ? kReturnSuccess : kReturnNoSpace;"
        )
        new_blob_ret = (
            "        writeOctet(out, cipherDer.data, cipherDer.len);\n"
            "        writeOctet(out, blobDer.data, blobDer.len);\n"
            "#ifdef KERNEL\n"
            "        wipeBytes(blobRaw, kBlobRawSz);\n"
            "        IOFreeData(blobRaw, kBlobRawSz);\n"
            "#endif\n"
            "        return out.ok ? kReturnSuccess : kReturnNoSpace;"
        )
        if old_scratch in rk_txt:
            rk_txt = rk_txt.replace(old_scratch, new_scratch, 1)
        if old_blob in rk_txt and old_blob_ret in rk_txt:
            rk_txt = rk_txt.replace(old_blob, new_blob, 1).replace(old_blob_ret, new_blob_ret, 1)
        aks_rk.write_text(rk_txt, encoding='utf-8')
