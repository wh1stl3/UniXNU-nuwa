#!/usr/bin/env python3
"""Apply the nuwa SMMU bypass-reuse policy to the resolved official ShengUfs source."""
from pathlib import Path
import os
import subprocess

root = Path.cwd()
device = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1]))
source = (root / 'drivers/ShengUfs').resolve()
patch = device / 'patches/components/ShengUfs-nuwa-smmu-reuse.patch'


def apply(*flags, check=True):
    return subprocess.run(['git', '-C', str(source), 'apply', *flags, str(patch.resolve())],
                          check=check, capture_output=not check)


if apply('--reverse', '--check', check=False).returncode:
    apply('--check')
    apply()
apply('--reverse', '--check')
if 'p.adopt' not in (source / 'SmmuTakeover.h').read_text():
    raise SystemExit('Missing nuwa UFS SMMU reuse change after patch')
print('Verified ShengUfs nuwa SMMU reuse policy')
