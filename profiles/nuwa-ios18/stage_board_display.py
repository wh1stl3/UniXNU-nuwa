#!/usr/bin/env python3
"""Buildkit stage: board-display."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import BOARD_ROOT, UPSTREAM_ROOT, assemble_tree, build_env, make_ctx, run_cmd, sync_private_copy  # noqa: E402
from stage_hid_patch import prepare_sheng_hid_input  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-objects', nargs='+', required=True)
    parser.add_argument('--output-archive', required=True)
    parser.add_argument('--output-report', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/NativeIOA2Audio', ctx.tree / 'drivers/NativeIOA2Audio')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/SoftwareAES', ctx.tree / 'drivers/SoftwareAES')
    sync_private_copy(BOARD_ROOT / 'drivers/QcaBluetooth', ctx.tree / 'drivers/QcaBluetooth')
    prepare_sheng_hid_input(ctx)
    run_cmd(['python3', ctx.tree / 'scripts/build-nuwa-legacy-display-27.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-display.log')
    src_a = ctx.tree / 'build/native-legacy-display/libNativeLegacyDisplay.late.a'
    src_r = ctx.tree / 'build/native-legacy-display/build-report.json'
    for src, dst in ((src_a, Path(args.output_archive)), (src_r, Path(args.output_report))):
        if not src.is_file():
            raise RuntimeError(f'Expected board-display output missing: {src}')
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
