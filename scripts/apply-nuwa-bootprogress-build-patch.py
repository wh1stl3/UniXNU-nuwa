#!/usr/bin/env python3
"""Let the source-storage build use the BootProgress gate in build-xnu-4k-baseline.sh.

The base script requires XNU_NATIVE_UFS=1 before building BootProgress, while
the nuwa iOS 27 build selects CONFIG_XNU_SOURCE_STORAGE=1 and has no
build/sheng-ufs/libShengUfs.a. Accept either audited storage path.
"""
from pathlib import Path
import os

root = Path.cwd()
script = root / 'scripts/build-xnu-4k-baseline.sh'
text = script.read_text()
old = '''  if [ "${XNU_NATIVE_UFS:-0}" != 1 ] || [ "${XNU_OWNER_ROOT_AUDIT:-0}" != 1 ] || \\
     [ "${XNU_SOURCE_CORECRYPTO14:-0}" != 1 ]; then
    echo 'Boot progress requires the audited UFS/owner-root and source-corecrypto build' >&2
    exit 1
  fi'''
new = '''  if { [ "${XNU_NATIVE_UFS:-0}" != 1 ] && [ "${XNU_SOURCE_STORAGE:-0}" != 1 ]; } || \\
     [ "${XNU_OWNER_ROOT_AUDIT:-0}" != 1 ] || [ "${XNU_SOURCE_CORECRYPTO14:-0}" != 1 ]; then
    echo 'Boot progress requires the audited UFS/source-storage, owner-root and source-corecrypto build' >&2
    exit 1
  fi'''
if new not in text:
    if old not in text:
        raise SystemExit('build-xnu-4k-baseline.sh BootProgress gate not found')
    script.write_text(text.replace(old, new, 1))
if 'XNU_SOURCE_STORAGE:-0' not in script.read_text():
    raise SystemExit('BootProgress gate patch missing after apply')
print('Verified BootProgress source-storage gate')
