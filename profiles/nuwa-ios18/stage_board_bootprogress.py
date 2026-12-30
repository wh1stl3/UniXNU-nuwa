#!/usr/bin/env python3
"""Buildkit stage: board-bootprogress."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import assemble_tree, build_env, make_ctx, run_cmd  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-headers', nargs='+', required=False)
    parser.add_argument('--xnu-objects', nargs='+', required=False)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    if not args.xnu_headers and not args.xnu_objects:
        parser.error('one of --xnu-headers or --xnu-objects is required')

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
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
