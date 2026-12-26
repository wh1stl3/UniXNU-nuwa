#!/usr/bin/env python3
"""Apply the nuwa SMMU bypass-reuse and readv-stats policies to the resolved official ShengUfs source."""
from pathlib import Path
import os
import subprocess

root = Path.cwd()
device = Path(os.environ.get('UNIXNU_DEVICE', Path(__file__).resolve().parents[1]))
source = (root / 'drivers/ShengUfs').resolve()
patches = [
    device / 'patches/components/ShengUfs-nuwa-smmu-reuse.patch',
    device / 'patches/components/ShengUfs-nuwa-readv-stats.patch',
    device / 'patches/components/ShengUfs-nuwa-wait-tune.patch',
]


def apply(patch, *flags, check=True):
    return subprocess.run(['git', '-C', str(source), 'apply', *flags, str(patch.resolve())],
                          check=check, capture_output=not check)


for patch in patches:
    if apply(patch, '--reverse', '--check', check=False).returncode:
        apply(patch, '--check')
        apply(patch)
    apply(patch, '--reverse', '--check')
if 'p.adopt' not in (source / 'SmmuTakeover.h').read_text():
    raise SystemExit('Missing nuwa UFS SMMU reuse change after patch')
if 'gReadvBatches' not in (source / 'NativeUfs.cpp').read_text():
    raise SystemExit('Missing nuwa UFS readv stats change after patch')
if 'kUfsAdaptiveSpinBusySlots = 16' not in (source / 'CompletionWait.h').read_text():
    raise SystemExit('Missing nuwa UFS wait tune change after patch')
print('Verified ShengUfs nuwa SMMU reuse, readv stats, and wait tune policies')
