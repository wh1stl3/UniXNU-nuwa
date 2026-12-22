#!/usr/bin/env python3
"""Multi-node incremental buildkit stage driver for nuwa ios-27.0.1-24A446.

Nodes:
  1. xnu-objects        : assemble ext4 build tree, patch XNU, compile XNU objects & headers
  2. upstream-archives  : build corecrypto-14, ArmDTPlatform, ArmCpu, libpthread-kernel,
                          RamBlock (patched in private copy), Adreno740, AppleKeyStoreState,
                          and fileset-release-reference
  3. board-storage      : build libShengSourceStorage.a + root-policies.bin
  4. board-bootprogress : build libBootProgress.a
  5. board-display      : build libNativeLegacyDisplay.late.a + build-report.json
  6. kernel-link        : link native mach.development.bcm2837.unstripped.noctf + HMAC seal
  7. prelink            : patch private XnuPrelink copy, emit kernel.macho + regression check
  8. payload            : patch panic screen, generate ADT, build FAT payload.img (mdir check),
                          encode UNXNFAT1 payload.packed.img
  9. vendor_boot        : repack vendor_boot.img from stock vendor_boot_b.img + payload.packed.img
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import types

BOARD_ROOT = Path(__file__).resolve().parents[2]
NUWA_ROOT = BOARD_ROOT.parent
UPSTREAM_ROOT = (NUWA_ROOT.parent / 'UniXNU-upstream').resolve()
XNU_SRC = (NUWA_ROOT / 'offline-sources' / 'xnu-12377.121.6').resolve()
SM8550_SRC = (NUWA_ROOT / 'UniXNU-sm8550-common').resolve()
UEFI_SRC = Path(os.environ.get('UNIXNU_UEFI', str(NUWA_ROOT / 'uefi-nuwa'))).resolve()
FEEDS_DIR = (UPSTREAM_ROOT / 'out' / 'feeds').resolve()
BK_UNIXNU_OUT = Path(os.environ.get('NUWA_BK_OUT', '/root/nuwa-ios27-bk/unixnu-out')).resolve()

sys.path.insert(0, str(UPSTREAM_ROOT / 'scripts'))
from unixnu import components, feeds, kernel as ux_kernel, patches as ux_patches  # noqa: E402
from unixnu import payload as ux_payload, ramdisk as ux_ramdisk, tree as ux_tree  # noqa: E402
from unixnu import vendor_boot as ux_vendor_boot  # noqa: E402
from unixnu.config import Context, parse_config  # noqa: E402
from unixnu.devicetree import compile_hardware, generate as generate_adt  # noqa: E402
from unixnu.profiles import resolve_path as resolve_profile_path  # noqa: E402
from unixnu.util import Error as UnixnuError, run as ux_run, sha256_file  # noqa: E402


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
    if FEEDS_DIR.is_dir():
        for (kind, name), pattern in prefixes.items():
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
    # Ensure defconfig is materialized under BK_UNIXNU_OUT.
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


def _sync_private_copy(origin: Path, target: Path) -> None:
    """Refresh an isolated copy of origin at target without touching origin or copying .git."""
    if target.is_symlink():
        target.unlink()
    elif target.exists():
        shutil.rmtree(target)
    shutil.copytree(origin.resolve(), target, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))


def _apply_patch_in_private_dir(target: Path, patch_file: Path, marker_rel: str, marker_text: str) -> None:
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
    # Remove any previously isolated private directories before ux_tree.assemble recreates symlinks.
    for rel in ('drivers/ShengUfs', 'drivers/RamBlock', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        p = ctx.tree / rel
        if p.exists() and not p.is_symlink() and p.is_dir():
            shutil.rmtree(p)
    ux_tree.assemble(ctx, modules)
    # Never let any board patch penetrate symlinks back into UniXNU-upstream or feeds.
    for rel in ('drivers/ShengUfs', 'drivers/RamBlock', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        _isolate_private_copy(ctx.tree / rel)
    # Pre-populate pure open-source download mirrors (Libc, llvm-project, adreno-source, linux-dts, sources)
    # when available on ext4 so offline builds never flake on GitHub TLS handshakes.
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
    # Local --local-module overrides clear module.source, so backfill OS profile [[source]] pins.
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


def stage_xnu_objects(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    # Harden the staged copy of prepare-xnu-source.py against transient proxy RemoteDisconnected drops.
    prep = ctx.tree / 'scripts/prepare-xnu-source.py'
    if prep.is_file() and not prep.is_symlink():
        ptxt = prep.read_text()
        ptxt2 = (ptxt
                 .replace('except (OSError, EOFError, http.client.IncompleteRead) as error:',
                          'except (OSError, EOFError, http.client.HTTPException) as error:')
                 .replace('for attempt in range(3):', 'for attempt in range(6):')
                 .replace('if attempt == 2:', 'if attempt == 5:')
                 .replace('max_workers=4', 'max_workers=1'))
        if ptxt2 != ptxt:
            prep.write_text(ptxt2)
    env['UNIXNU_PATCH_LIST'] = str(ux_patches.prepare(ctx, modules, env=env))
    # Apply nuwa BootProgress source-storage gate patch to the tree's copy of build-xnu-4k-baseline.sh.
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-bootprogress-build-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-xnu-bootprogress-patch.log')

    obj_dir = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    record = obj_dir / 'osfmk/DEVELOPMENT/startup.o.json'
    framework = ctx.tree / '.cache/fakeroot/System/Library/Frameworks/Kernel.framework/Versions/A'
    script = ctx.tree / 'scripts/build-xnu-4k-baseline.sh'

    # Bootstrap pass: compile all XNU objects & headers without external archives.
    bootstrap_env = {**env, 'XNU_BOOT_PROGRESS': '0', 'XNU_BOOTSTRAP': '1'}
    try:
        run_cmd(['bash', script], cwd=ctx.tree, env=bootstrap_env, log_file=ctx.logs / 'bk-xnu-bootstrap.log')
    except RuntimeError:
        headers_ok = any((framework / d / 'kern/clock.h').is_file() for d in ('Headers', 'PrivateHeaders'))
        if not record.is_file() or not (obj_dir / 'link.filelist').is_file() or not headers_ok:
            raise

    if (ctx.tree / 'refer/IOStorageFamily').is_dir():
        run_cmd(['python3', ctx.tree / 'scripts/prepare-storage-headers.py'],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-storage-headers.log')

    key_files = {
        'startup_o_json': obj_dir / 'osfmk/DEVELOPMENT/startup.o.json',
        'iokit_cpo_json': obj_dir / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json',
        'kern_exec_o_json': obj_dir / 'bsd/DEVELOPMENT/kern_exec.o.json',
        'link_filelist': obj_dir / 'link.filelist',
        'patch_list': Path(env['UNIXNU_PATCH_LIST']),
    }
    manifest = {
        'tree': str(ctx.tree),
        'obj_dir': str(obj_dir),
        'digests': {k: sha256_file(p) for k, p in key_files.items() if p.is_file()},
    }
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n', encoding='utf-8')


def stage_upstream_archives(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    env['UNIXNU_PATCH_LIST'] = str(ctx.work / 'xnu-patches.list')
    specs = {spec['id']: spec for spec in ctx.component_specs}

    # Ensure RamBlock is patched only in the isolated build-tree copy.
    _sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    _apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-auto-init.patch',
        'NativeRamBlock.cpp',
        'persistent store initialised for this seed',
    )

    plan = [
        ('script', 'build-corecrypto-14.py', 'bk-up-01-corecrypto'),
        ('script', 'build-corecrypto-14.py --namespace', 'bk-up-02-corecrypto-ns'),
        ('component', specs['ArmDTPlatform'], 'bk-up-03-ArmDTPlatform'),
        ('component', specs['ArmCpu'], 'bk-up-04-ArmCpu'),
        ('script', 'build-libpthread-kernel.py', 'bk-up-05-libpthread'),
        ('component', specs['RamBlock'], 'bk-up-06-RamBlock'),
        ('component', specs['Adreno740'], 'bk-up-07-Adreno740'),
        ('script', 'fetch-sheng-dts.py', 'bk-up-08-sheng-dts'),
        ('script', 'fetch-adreno-inputs.py', 'bk-up-09-adreno-inputs'),
        ('script', 'prepare-sheng-gmu.py', 'bk-up-10-sheng-gmu'),
        ('script', 'prepare-sheng-gpu-smmu.py', 'bk-up-11-sheng-gpu-smmu'),
        ('script', 'prepare-sheng-gmu-votes.py', 'bk-up-12-sheng-gmu-votes'),
        ('script', 'build-adreno740-kits.py', 'bk-up-13-adreno740-kits'),
        ('script', 'build-adreno740-accelerator.py', 'bk-up-14-adreno740-accel'),
        ('component', specs['AppleKeyStoreState'], 'bk-up-15-AppleKeyStoreState'),
    ]
    for kind, entry, label in plan:
        run_archive_entry(ctx, modules, env, kind, entry, label)

    archives = {
        'corecrypto': ctx.tree / 'build/corecrypto-2023/libcorecrypto_kernel_noasm-namespaced.a',
        'armdt': ctx.tree / 'build/armdt-platform/libArmDTPlatform.a',
        'armcpu': ctx.tree / 'build/armcpu/libArmCpu.a',
        'libpthread': ctx.tree / 'build/libpthread-kernel/libpthread_kernel.a',
        'ramblock': ctx.tree / 'build/ram-block/libRamBlock.a',
        'adreno740': ctx.tree / 'build/adreno740/libAdreno740.a',
        'aks': ctx.tree / 'build/apple-key-store-state/libAppleKeyStoreState.a',
    }
    missing = [f'{k}={p}' for k, p in archives.items() if not p.is_file()]
    if missing:
        raise RuntimeError('Missing upstream archive outputs: ' + ', '.join(missing))

    manifest = {
        'tree': str(ctx.tree),
        'archives': {k: {'path': str(p), 'sha256': sha256_file(p)} for k, p in archives.items()},
    }
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n', encoding='utf-8')


def stage_board_storage(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    # Refresh & patch private copies of ShengUfs and RamBlock in the build tree.
    shengufs_origin = modules[('driver', 'ShengUfs')].path
    _sync_private_copy(shengufs_origin, ctx.tree / 'drivers/ShengUfs')
    _apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-smmu-reuse.patch',
        'SmmuTakeover.h',
        'p.adopt',
    )
    _apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-poison-diag.patch',
        'NativeUfs.cpp',
        'P:%s r=',
    )
    _sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    _apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-auto-init.patch',
        'NativeRamBlock.cpp',
        'persistent store initialised for this seed',
    )
    run_cmd(
        ['python3', ctx.tree / 'scripts/build-sheng-source-storage.py',
         '--policy-dir', 'scripts/policies/ios-27.0.1-24A446'],
        cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-storage.log',
    )
    src_a = ctx.tree / 'build/sheng-source-storage/libShengSourceStorage.a'
    src_pol = ctx.tree / 'build/sheng-source-storage/root-policies.bin'
    for src, dst in ((src_a, Path(args.output_archive)), (src_pol, Path(args.output_policies))):
        if not src.is_file():
            raise RuntimeError(f'Expected board-storage output missing: {src}')
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)


def stage_board_bootprogress(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    env.pop('NUWA_SKIP_BOOTPROGRESS_BUILD', None)
    run_cmd(['python3', ctx.tree / 'scripts/build-boot-progress.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-bootprogress.log')
    src = ctx.tree / 'build/boot-progress/libBootProgress.a'
    if not src.is_file():
        raise RuntimeError(f'Expected libBootProgress.a missing: {src}')
    dst = Path(args.output)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def stage_board_display(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    _sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    _sync_private_copy(BOARD_ROOT / 'drivers/ShengHidInput', ctx.tree / 'drivers/ShengHidInput')
    _apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengHidInput',
        BOARD_ROOT / 'patches/components/ShengHidInput-nuwa-edge.patch',
        'NativeHidInput.cpp',
        'kEdgeX=48*65536/1440,kEdgeY=48*65536/3200',
    )
    run_cmd(['python3', ctx.tree / 'scripts/build-nuwa-legacy-display-27.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-display.log')
    src_a = ctx.tree / 'build/native-legacy-display/libNativeLegacyDisplay.late.a'
    src_r = ctx.tree / 'build/native-legacy-display/build-report.json'
    for src, dst in ((src_a, Path(args.output_archive)), (src_r, Path(args.output_report))):
        if not src.is_file():
            raise RuntimeError(f'Expected board-display output missing: {src}')
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)


def stage_kernel_link(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    env['UNIXNU_PATCH_LIST'] = str(ctx.work / 'xnu-patches.list')
    env['NUWA_SKIP_BOOTPROGRESS_BUILD'] = '1'

    # Stage exact archives from upstream buildkit nodes into the ext4 tree.
    storage_a, storage_pol = Path(args.board_storage[0]), Path(args.board_storage[1])
    bp_a = Path(args.board_bootprogress[0])
    disp_a, disp_rep = Path(args.board_display[0]), Path(args.board_display[1])

    copies = [
        (storage_a, ctx.tree / 'build/sheng-source-storage/libShengSourceStorage.a'),
        (storage_a, ctx.tree / 'build/sheng-ufs/libShengUfs.a'),
        (storage_pol, ctx.tree / 'build/sheng-source-storage/root-policies.bin'),
        (bp_a, ctx.tree / 'build/boot-progress/libBootProgress.a'),
        (disp_a, ctx.tree / 'build/native-legacy-display/libNativeLegacyDisplay.late.a'),
        (disp_rep, ctx.tree / 'build/native-legacy-display/build-report.json'),
    ]
    for src, dst in copies:
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    # Re-apply BootProgress source-storage gate and DPU FP16 patch in case tree scripts/sources were refreshed.
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-bootprogress-build-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-link-bootprogress-patch.log')
    _sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    run_cmd(['python3', ctx.tree / 'scripts/apply_nuwa_dpu_fp16.py',
             str(ctx.tree / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp')],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-link-dpu-fp16-patch.log')

    obj_dir = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    noctf = obj_dir / 'mach.development.bcm2837.unstripped.noctf'
    unstripped = obj_dir / 'mach.development.bcm2837.unstripped'
    # Remove stale linked kernels so newly staged archives always produce a fresh link.
    for stale in (unstripped, noctf, obj_dir / 'mach.development.bcm2837'):
        stale.unlink(missing_ok=True)

    run_cmd(['bash', ctx.tree / 'scripts/build-xnu-4k-baseline.sh'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-kernel-link.log')

    if not unstripped.is_file():
        raise RuntimeError(f'Missing linked native kernel: {unstripped}')
    if not noctf.is_file():
        shutil.copy2(unstripped, noctf)
        run_cmd(['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py', str(noctf)],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-kernel-seal-noctf.log')
    elif sha256_file(noctf) != sha256_file(unstripped):
        shutil.copy2(unstripped, noctf)
        run_cmd(['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py', str(noctf)],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-kernel-seal-noctf.log')

    dst = Path(args.output)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(noctf, dst)


def stage_prelink(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)

    # Freshly isolate XnuPrelink in the build tree and apply nuwa data-prefix patch.
    _sync_private_copy(UPSTREAM_ROOT / 'kits/XnuPrelink', ctx.tree / 'kits/XnuPrelink')
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-prelink-layout-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-prelink-patch.log')

    native_kernel = Path(args.kernel[0]).resolve()
    kernelcache = Path(args.kernelcache).resolve()
    spec = ctx.board['kernel']['prelink']
    wanted_kc = spec.get('kernelcache_sha256')
    if wanted_kc and sha256_file(kernelcache) != wanted_kc:
        raise RuntimeError(f'kernelcache sha256 mismatch: expected {wanted_kc}')

    out_macho = Path(args.output_kernel).resolve()
    out_json = Path(args.output_json).resolve()
    out_macho.parent.mkdir(parents=True, exist_ok=True)

    cmd = [
        'python3', str(ctx.tree / spec['tool']),
        '--kernel', str(native_kernel),
        '--prelinked', str(kernelcache),
        f'--slide={spec.get("slide", "0")}',
    ]
    for root_kext in spec.get('roots', []):
        cmd += ['--root', root_kext]
    if spec.get('early_security_init'):
        cmd += ['--early-security-init', spec['early_security_init']]
    extra_args = []
    raw_extra = list(spec.get('extra_args', []))
    idx = 0
    while idx < len(raw_extra):
        if raw_extra[idx] == '--fileset-reference' and idx + 1 < len(raw_extra):
            idx += 2
            continue
        extra_args.append(raw_extra[idx])
        idx += 1
    if args.fileset_reference:
        extra_args += ['--fileset-reference', str(Path(args.fileset_reference).resolve())]
    if not any(a == '--page-size' or str(a).startswith('--page-size=') for a in extra_args):
        extra_args += ['--page-size', '16384']
    cmd += extra_args + ['--output', str(out_macho)]

    run_cmd(cmd, cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-prelink.log')
    if not out_macho.is_file() or not out_json.is_file():
        raise RuntimeError('prelink did not produce kernel.macho and kernel.json')

    record = json.loads(out_json.read_text(encoding='utf-8'))
    if not record.get('mapping_complete'):
        raise RuntimeError('prelink mapping_complete is not true')
    missing = record.get('missing', {})
    if missing:
        raise RuntimeError(f'prelink has unresolved references: {missing}')
    stubbed = record.get('stubbed', {})
    stub_targets = {t for targets in stubbed.values() for t in targets}
    if len(stub_targets) > 4 or set(stubbed.keys()) - {'com.apple.security.Image4'}:
        raise RuntimeError(f'unexpected prelink stubs: {stubbed}')
    policy = json.loads((ctx.tree / spec['regression_policy']).read_text(encoding='utf-8'))
    ux_kernel.check_prelink_regressions(record, policy)


def stage_payload(args):
    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    spec = ctx.board['payload']

    kernel_in = Path(args.prelink[0]).resolve()
    policies_in = Path(args.board_storage[1]).resolve()
    data_in = Path(args.data_ramdisk).resolve()
    addon_in = Path(args.gpu_addon).resolve()
    trust_in = Path(args.trust_cache).resolve()

    arguments = list(spec.get('kernel_args', []))
    line = ux_payload.check_args(arguments)
    if len(line) >= 608:
        raise RuntimeError(f'BOOT_ARGS length {len(line)} B >= 608 B limit')
    if 'boot-progress=2' not in arguments:
        raise RuntimeError('board.toml kernel_args missing boot-progress=2')

    out_payload = Path(args.output_payload).resolve()
    out_packed = Path(args.output_packed).resolve()
    out_adt = Path(args.output_adt).resolve()
    out_payload.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix='nuwa-payload-stage-', dir=str(out_payload.parent)) as tmp:
        stage = Path(tmp) / 'stage'
        payloads = stage / 'EFI/UniXNU/Payloads'
        payloads.mkdir(parents=True)
        staged_kernel = payloads / 'kernel.macho'
        shutil.copyfile(kernel_in, staged_kernel)

        if spec.get('panic_screen') or spec.get('entry_probe_reset_delay'):
            probe = (['--reset-delay', str(int(spec['entry_probe_reset_delay']))]
                     if spec.get('entry_probe_reset_delay') else ['--no-reset'])
            screen = ['--panic-screen'] if spec.get('panic_screen') else []
            run_cmd(
                ['python3', ctx.tree / 'scripts/patch-xnu-entry-probe.py', staged_kernel, *screen, *probe],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-payload-patch.log',
            )
            if b'_source_corecrypto14_bootstrap\0' in kernel_in.read_bytes():
                boot_args = ' '.join([line, *spec.get('install', {}).get('confirm_args', [])])
                run_cmd(
                    ['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py',
                     staged_kernel, '--kernel-args', boot_args],
                    cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-payload-seal.log',
                )

        shutil.copyfile(trust_in, payloads / 'kernel.macho.trustcache')
        shutil.copyfile(addon_in, payloads / 'kernel.macho.gpuaddon')
        shutil.copyfile(policies_in, payloads / 'kernel.macho.vroot')
        shutil.copyfile(data_in, payloads / 'scratch-data.img')

        dtb = compile_hardware(ctx)
        adt_bytes = generate_adt(
            dtb, ctx.board, unique_chip_id=None,
            data=True, trust=True, addon=True, root_policies=True,
        )
        (payloads / 'kernel.macho.adt').write_bytes(adt_bytes)
        out_adt.write_bytes(adt_bytes)

        config = (
            f'version = 1\n[boot]\ntimeout = {spec.get("timeout", 3)}\ndefault = "xnu"\n'
            f'[kits]\nautoload = false\n'
            f'[[entry]]\nid = "xnu"\ntitle = "{spec.get("title", "UniXNU")}"\ntype = "xnu"\n'
            f'path = "Payloads/kernel.macho"\ninitrd = "Payloads/scratch-data.img"\nargs = "{line}"\n'
        )
        install = spec.get('install')
        if install:
            config += (
                f'[[entry]]\nid = "install"\ntitle = {json.dumps(install.get("title", "Install and boot"))}\n'
                f'confirm = {json.dumps(install["confirm"])}\n'
                f'confirm_titles = {json.dumps(install.get("confirm_titles", []))}\n'
                f'confirm_args = {json.dumps(install.get("confirm_args", []))}\n'
                f'type = "xnu"\npath = "Payloads/kernel.macho"\ninitrd = "Payloads/scratch-data.img"\nargs = "{line}"\n'
            )
        config += (
            '[[entry]]\nid = "reset"\ntitle = "Restart"\ntype = "action"\naction = "reset"\n'
            '[[entry]]\nid = "shutdown"\ntitle = "Power off"\ntype = "action"\naction = "shutdown"\n'
        )
        if spec.get('tools'):
            config += '[[entry]]\nid = "tools"\ntitle = "Tools"\ntype = "action"\naction = "tools"\n'
        (stage / 'EFI/UniXNU/unixnu.toml').write_text(config, encoding='utf-8')

        for p in [stage, *stage.rglob('*')]:
            os.utime(p, (ux_payload.EPOCH, ux_payload.EPOCH))

        size_mib = int(spec.get('size_mib', 185))
        ux_payload.write_volume(stage, out_payload, spec.get('volume', 'NUWAESP')[:11], size_mib)

    # Verify FAT volume contains kernel.macho.gpuaddon via mdir.
    mdir_out = subprocess.check_output(
        ['mdir', '-i', str(out_payload), '::/EFI/UniXNU/Payloads'],
        env=dict(env, MTOOLS_SKIP_CHECK='1', TZ='UTC'),
        text=True,
    )
    if 'kernel.macho.gpuaddon' not in mdir_out:
        raise RuntimeError(f'mdir verification failed: kernel.macho.gpuaddon missing:\n{mdir_out}')

    ux_ramdisk.encode(out_payload, out_packed, UEFI_SRC, ctx.tree, UPSTREAM_ROOT)
    if out_packed.read_bytes()[:8] != b'UNXNFAT1':
        raise RuntimeError('payload.packed.img missing UNXNFAT1 magic')


def stage_vendor_boot(args):
    stock = Path(args.stock).resolve()
    packed = Path(args.payload[1]).resolve()
    out_img = Path(args.output).resolve()
    ux_vendor_boot.build(stock, packed, output=out_img, verify_against=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='stage', required=True)

    p = sub.add_parser('xnu-objects')
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_xnu_objects)

    p = sub.add_parser('upstream-archives')
    p.add_argument('--xnu-objects', nargs='+', required=True)
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_upstream_archives)

    p = sub.add_parser('board-storage')
    p.add_argument('--xnu-objects', nargs='+', required=True)
    p.add_argument('--output-archive', required=True)
    p.add_argument('--output-policies', required=True)
    p.set_defaults(func=stage_board_storage)

    p = sub.add_parser('board-bootprogress')
    p.add_argument('--xnu-objects', nargs='+', required=True)
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_board_bootprogress)

    p = sub.add_parser('board-display')
    p.add_argument('--xnu-objects', nargs='+', required=True)
    p.add_argument('--output-archive', required=True)
    p.add_argument('--output-report', required=True)
    p.set_defaults(func=stage_board_display)

    p = sub.add_parser('kernel-link')
    p.add_argument('--xnu-objects', nargs='+', required=True)
    p.add_argument('--upstream-archives', nargs='+', required=True)
    p.add_argument('--board-storage', nargs='+', required=True)
    p.add_argument('--board-bootprogress', nargs='+', required=True)
    p.add_argument('--board-display', nargs='+', required=True)
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_kernel_link)

    p = sub.add_parser('prelink')
    p.add_argument('--kernel', nargs='+', required=True)
    p.add_argument('--upstream-archives', nargs='+', required=True)
    p.add_argument('--kernelcache', required=True)
    p.add_argument('--fileset-reference', required=True)
    p.add_argument('--output-kernel', required=True)
    p.add_argument('--output-json', required=True)
    p.set_defaults(func=stage_prelink)

    p = sub.add_parser('payload')
    p.add_argument('--prelink', nargs='+', required=True)
    p.add_argument('--board-storage', nargs='+', required=True)
    p.add_argument('--data-ramdisk', required=True)
    p.add_argument('--gpu-addon', required=True)
    p.add_argument('--trust-cache', required=True)
    p.add_argument('--output-payload', required=True)
    p.add_argument('--output-packed', required=True)
    p.add_argument('--output-adt', required=True)
    p.set_defaults(func=stage_payload)

    p = sub.add_parser('vendor_boot')
    p.add_argument('--payload', nargs='+', required=True)
    p.add_argument('--stock', required=True)
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_vendor_boot)

    args = parser.parse_args()
    args.func(args)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
