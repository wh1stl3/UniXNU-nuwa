#!/usr/bin/env python3
"""Buildkit stage: xnu-headers.

Produces/validates the XNU SDK headers, fakeroot, and compile recipes consumed by
upstream-archives, board-storage, board-bootprogress, and board-display.
Depends ONLY on XNU patches that touch headers or build metadata (classified by
xnu_header_patches.py), so editing a pure .c patch in patches/xnu-11417/ never
invalidates those four downstream archive stages.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, assemble_tree, build_env, make_ctx, run_cmd, sha256_file,
)
from xnu_header_patches import classify_xnu_patches, extract_header_meta_diff  # noqa: E402


def _patch_signature(module_path: Path, header_patches: list[Path]) -> dict:
    rev = subprocess.check_output(
        ['git', '-C', str(module_path), 'rev-parse', 'HEAD'], text=True,
    ).strip()
    return {
        'source': str(module_path),
        'commit': rev,
        'patches': [
            {'name': p.name, 'sha256': hashlib.sha256(p.read_bytes()).hexdigest()}
            for p in header_patches
        ],
    }


def _prepare_header_worktree(ctx, modules, header_patches: list[Path], env: dict) -> Path:
    module = modules.get(('refer', 'xnu'))
    if not module or module.path is None:
        raise RuntimeError('XNU source missing; run unixnu fetch')
    sig = _patch_signature(module.path, header_patches)
    work = ctx.tree / '.cache/xnu-headers-work'
    stamp = ctx.work / 'xnu-headers-inputs.json'
    try:
        prev = json.loads(stamp.read_text(encoding='utf-8'))
    except (FileNotFoundError, ValueError):
        prev = None
    if prev == sig and (work / '.git').is_dir():
        return work

    stamp.unlink(missing_ok=True)
    work.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='xnu-hdr-prev-', dir=work.parent) as tmpdir:
        prev_dir = Path(tmpdir) / 'source'
        if work.exists() or work.is_symlink():
            work.rename(prev_dir)
        try:
            run_cmd(['git', 'clone', '--quiet', '--shared', '--no-checkout', module.path, work],
                    cwd=ctx.tree, env=env)
            run_cmd(['git', '-C', work, 'checkout', '--quiet', '--detach', sig['commit']],
                    cwd=ctx.tree, env=env)
            for patch_path in header_patches:
                hdr_diff = extract_header_meta_diff(patch_path)
                if not hdr_diff.strip():
                    continue
                done = subprocess.run(
                    ['git', '-C', str(work), 'apply', '-'],
                    input=hdr_diff, text=True, cwd=str(ctx.tree), env=env,
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                )
                if done.returncode != 0:
                    raise RuntimeError(
                        f'header patch failed ({patch_path.name}):\n{done.stdout}'
                    )
        except Exception:
            if work.exists():
                shutil.rmtree(work)
            if prev_dir.exists() or prev_dir.is_symlink():
                prev_dir.rename(work)
            raise
    stamp.write_text(json.dumps(sig, indent=2) + '\n', encoding='utf-8')
    return work


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    patches_dir = BOARD_ROOT / 'patches/xnu-11417'
    header_patches, _c_only = classify_xnu_patches(patches_dir)

    hdr_work = _prepare_header_worktree(ctx, modules, header_patches, env)

    fakeroot = ctx.tree / '.cache/fakeroot'
    framework = fakeroot / 'System/Library/Frameworks/Kernel.framework/Versions/A'
    obj_dir = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    xnu_ver = env.get('UNIXNU_XNU_VERSION', '11417.140.69')
    xnu_darwin = env.get('UNIXNU_XNU_DARWIN', '24.6.0')
    hdr_stamp = fakeroot / f'.xnu-{xnu_ver}-headers'

    headers_ok = any((framework / d / 'kern/clock.h').is_file() for d in ('Headers', 'PrivateHeaders'))
    recipes = {
        'startup_o_json': obj_dir / 'osfmk/DEVELOPMENT/startup.o.json',
        'iokit_cpo_json': obj_dir / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json',
        'kern_exec_o_json': obj_dir / 'bsd/DEVELOPMENT/kern_exec.o.json',
    }
    recipes_ok = all(p.is_file() for p in recipes.values())

    if not hdr_stamp.is_file() or not headers_ok:
        avail_pl = fakeroot / 'usr/local/libexec/availability.pl'
        if avail_pl.is_file():
            env['XNU_AVAILABILITY_PL'] = str(avail_pl)
        make_env = {
            **env,
            'KERNEL_SDKROOT': str(fakeroot),
            'PLATFORM': 'iPhoneOS',
            'HOST_CC': env.get('CLT_PREFIX', '/opt/unixnu-linux/CommandLineTools/usr') + '/bin/xnu-host-cc',
            'MIGCOM': env.get('CLT_PREFIX', '/opt/unixnu-linux/CommandLineTools/usr') + '/libexec/migcom',
        }
        run_cmd([
            'make', '-C', str(hdr_work), 'installhdrs',
            'SDKROOT=macosx', 'ARCH_CONFIGS=ARM64', 'MACHINE_CONFIGS=BCM2837',
            'KERNEL_CONFIGS=DEVELOPMENT',
            f'RC_DARWIN_KERNEL_VERSION={xnu_darwin}',
            f'RC_ProjectSourceVersion={xnu_ver}',
            f'MAKEJOBS=-j{ctx.jobs}',
            f'OBJROOT={ctx.tree}/build/xnu/obj',
            f'SYMROOT={ctx.tree}/build/xnu/sym',
            f'DSTROOT={fakeroot}',
            'TIGHTBEAMC=tightbeamc-not-supported',
            'BUILD_DSYM=0',
        ], cwd=ctx.tree, env=make_env, log_file=ctx.logs / 'bk-xnu-installhdrs.log')
        hdr_stamp.touch()

    if not recipes_ok:
        # First-time cold tree bootstrap to generate compile recipes (.json) consumed by downstream stages.
        bootstrap_env = {**env, 'XNU_BOOT_PROGRESS': '0', 'XNU_BOOTSTRAP': '1'}
        script = ctx.tree / 'scripts/build-xnu-4k-baseline.sh'
        try:
            run_cmd(['bash', script], cwd=ctx.tree, env=bootstrap_env,
                    log_file=ctx.logs / 'bk-xnu-headers-bootstrap.log')
        except RuntimeError:
            if not all(p.is_file() for p in recipes.values()):
                raise

    if (ctx.tree / 'refer/IOStorageFamily').is_dir():
        storage_hdr = fakeroot / 'System/Library/Frameworks/Kernel.framework/Versions/A/Headers/IOKit/storage/IOMedia.h'
        if not storage_hdr.is_file():
            run_cmd(['python3', ctx.tree / 'scripts/prepare-storage-headers.py'],
                    cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-xnu-storage-headers.log')

    key_files = {
        **recipes,
        'clock_h': framework / 'PrivateHeaders/kern/clock.h',
        'hdr_stamp': hdr_stamp,
    }
    manifest = {
        'tree': str(ctx.tree),
        'fakeroot': str(fakeroot),
        'header_patches': [
            {'name': p.name, 'sha256': sha256_file(p)} for p in header_patches
        ],
        'digests': {k: sha256_file(p) for k, p in key_files.items() if p.is_file()},
    }
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
