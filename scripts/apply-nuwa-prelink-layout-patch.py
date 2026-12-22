#!/usr/bin/env python3
"""Let nuwa's oversized native kernel use the vacated old-kernel prefix of __DATA in fileset prelink."""
from pathlib import Path
import os
import shutil
import subprocess

root = Path.cwd()
device = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1]))
target = root / 'kits/XnuPrelink'
patch = (device / 'patches/components/XnuPrelink-nuwa-data-prefix.patch').resolve()

# Never patch through a symlink into the shared upstream repository.
if target.is_symlink():
    origin = target.resolve()
    staging = target.with_name('.XnuPrelink.nuwa-copy')
    if staging.exists() or staging.is_symlink():
        shutil.rmtree(staging) if staging.is_dir() and not staging.is_symlink() else staging.unlink()
    shutil.copytree(origin, staging, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))
    target.unlink()
    staging.rename(target)
elif (target / '.git').exists():
    raise SystemExit(f'Refusing to patch git checkout in place: {target}')

git_env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(target.parent.resolve()))


def apply(*flags, check=True):
    return subprocess.run(['git', 'apply', *flags, str(patch)],
                          cwd=str(target), env=git_env,
                          check=check, capture_output=not check)


if apply('--reverse', '--check', check=False).returncode:
    apply('--check')
    apply()
apply('--reverse', '--check')
if 'vacated old-kernel prefix of __DATA' not in (target / 'fileset_layout.py').read_text():
    raise SystemExit('Missing nuwa fileset data-prefix layout change after patch')
print('Verified XnuPrelink nuwa data-prefix layout policy')
