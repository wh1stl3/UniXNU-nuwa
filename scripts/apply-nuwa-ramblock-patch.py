#!/usr/bin/env python3
"""Apply the nuwa first-boot Data store auto-init policy to the resolved RamBlock source."""
from pathlib import Path
import os
import subprocess

root = Path.cwd()
device = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1]))
source = (root / 'drivers/RamBlock').resolve()
patch = device / 'patches/components/RamBlock-nuwa-auto-init.patch'


def apply(*flags, check=True):
    return subprocess.run(['git', '-C', str(source), 'apply', *flags, str(patch.resolve())],
                          check=check, capture_output=not check)


if apply('--reverse', '--check', check=False).returncode:
    apply('--check')
    apply()
apply('--reverse', '--check')
if 'persistent store initialised for this seed' not in (source / 'NativeRamBlock.cpp').read_text():
    raise SystemExit('Missing nuwa RamBlock auto-init change after patch')
print('Verified RamBlock nuwa auto-init policy')
