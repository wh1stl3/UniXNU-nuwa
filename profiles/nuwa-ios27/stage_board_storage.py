#!/usr/bin/env python3
"""Buildkit stage: board-storage."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, apply_patch_in_private_dir, assemble_tree,
    build_env, make_ctx, run_cmd, sync_private_copy,
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-objects', nargs='+', required=True)
    parser.add_argument('--output-archive', required=True)
    parser.add_argument('--output-policies', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    shengufs_origin = modules[('driver', 'ShengUfs')].path
    sync_private_copy(shengufs_origin, ctx.tree / 'drivers/ShengUfs')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-smmu-reuse.patch',
        'SmmuTakeover.h',
        'p.adopt',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-poison-diag.patch',
        'NativeUfs.cpp',
        'P:%s r=',
    )
    sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    apply_patch_in_private_dir(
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
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
