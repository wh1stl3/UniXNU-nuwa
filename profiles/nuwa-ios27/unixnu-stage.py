#!/usr/bin/env python3
"""Self-contained buildkit stage wrapper for nuwa ios-27.0.1-24A446."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def main() -> int:
    parser = argparse.ArgumentParser(description='Run a UniXNU-upstream stage for nuwa ios-27.0.1-24A446.')
    parser.add_argument('stage', choices=('kernel', 'payload', 'bootimg'))
    parser.add_argument('--output', required=True, help='Destination path beneath buildkit {out}')
    args = parser.parse_args()

    board_root = Path(__file__).resolve().parents[2]
    nuwa_root = board_root.parent
    upstream_root = nuwa_root.parent / 'UniXNU-upstream'
    xnu_src = nuwa_root / 'offline-sources' / 'xnu-12377.121.6'
    sm8550_src = nuwa_root / 'UniXNU-sm8550-common'

    cmd = [
        str(upstream_root / 'unixnu'),
        'build',
        args.stage,
        '-D',
        str(board_root),
        '--local-module',
        f'refer:xnu={xnu_src}',
        '--local-module',
        f'soc:sm8550={sm8550_src}',
    ]
    env = os.environ.copy()
    env.setdefault('LIBRARY_PATH', '/usr/lib/llvm-14/lib')
    subprocess.run(cmd, cwd=upstream_root, env=env, check=True)

    stage_out = upstream_root / 'out' / 'nuwa' / 'ios-27.0.1-24A446' / 'nuwa_ios27'
    artifact_map = {
        'kernel': stage_out / 'kernel' / 'kernel.macho',
        'payload': stage_out / 'payload' / 'payload.img',
        'bootimg': stage_out / 'bootimg' / 'vendor_boot.img',
    }
    src = artifact_map[args.stage]
    if not src.is_file():
        print(f'Expected stage output missing: {src}', file=sys.stderr)
        return 1

    dst = Path(args.output)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
