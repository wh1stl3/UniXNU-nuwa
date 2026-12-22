#!/usr/bin/env python3
"""Buildkit stage: upstream-archives."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, apply_patch_in_private_dir, assemble_tree,
    build_env, make_ctx, run_archive_entry, sha256_file, sync_private_copy,
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-objects', nargs='+', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    env['UNIXNU_PATCH_LIST'] = str(ctx.work / 'xnu-patches.list')
    specs = {spec['id']: spec for spec in ctx.component_specs}

    sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    apply_patch_in_private_dir(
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
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
