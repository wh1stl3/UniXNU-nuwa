#!/usr/bin/env python3
"""Let nuwa's oversized native kernel use the vacated old-kernel prefix of __DATA in fileset prelink."""
from pathlib import Path
import os
import subprocess

root = Path.cwd()
device = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1]))
source = (root / 'kits/XnuPrelink').resolve()
patch = device / 'patches/components/XnuPrelink-nuwa-data-prefix.patch'


def apply(*flags, check=True):
    return subprocess.run(['git', '-C', str(source), 'apply', *flags, str(patch.resolve())],
                          check=check, capture_output=not check)


if apply('--reverse', '--check', check=False).returncode:
    apply('--check')
    apply()
apply('--reverse', '--check')
if 'vacated old-kernel prefix of __DATA' not in (source / 'fileset_layout.py').read_text():
    raise SystemExit('Missing nuwa fileset data-prefix layout change after patch')
print('Verified XnuPrelink nuwa data-prefix layout policy')
