#!/usr/bin/env python3
"""Build libBootProgress.a for the nuwa iOS 27 source-storage kernel.

Compiles package/BootProgress.c (through the tree's kits/sheng symlink),
package/BootFaultProbe.c and package/BootProgressNuwaCompat.c with the
recorded osfmk startup.o compile command. Source-storage mode already carries
BootWatchdogPolicy/BootDiagExport/BootLatencyTrace in libShengSourceStorage.a,
so only these objects belong in libBootProgress.a.
"""
import hashlib
import json
import os
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/boot-progress'
OUT.mkdir(parents=True, exist_ok=True)
if os.environ.get('NUWA_SKIP_BOOTPROGRESS_BUILD') == '1' and (OUT / 'libBootProgress.a').is_file():
    print('SKIP: libBootProgress.a already staged')
    raise SystemExit(0)
record = json.loads((ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/startup.o.json').read_text().strip().rstrip(','))
package = (ROOT / 'kits/sheng').resolve()
source = package / 'BootProgress.c'
fault_source = package / 'BootFaultProbe.c'
compat_source = package / 'BootProgressNuwaCompat.c'
uefi = Path(os.environ.get('UNIXNU_UEFI') or (package.parents[1] / 'uefi-nuwa'))
font = uefi / 'Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib'
for path, why in ((source, 'BootProgress.c'), (fault_source, 'BootFaultProbe.c'),
                  (compat_source, 'BootProgressNuwaCompat.c'),
                  (font / 'Font.h', 'Font.h'), (ROOT / '.cache/xnu-work/osfmk/kern/boot_progress.h', 'kern/boot_progress.h')):
    if not path.is_file():
        raise SystemExit(f'missing {why}: {path}')


def compile_command(src, obj):
    result, i = [], 0
    args = record['arguments']
    while i < len(args):
        arg = args[i]
        if arg == record['file']:
            result.append(str(src))
        elif arg in ('-o', '-MF', '-MT', '-MJ'):
            if arg == '-o':
                result += ['-o', str(obj)]
            i += 1
        elif arg == '-Xclang' and i + 1 < len(args) and args[i + 1].startswith('-W'):
            i += 1
        elif arg == '-D' and i + 1 < len(args) and args[i + 1].startswith('XNU_BOOT_PROGRESS='):
            i += 1
        elif not arg.startswith(('-W', '-DXNU_BOOT_PROGRESS=')):
            result.append(arg)
        i += 1
    result += ['-DXNU_BOOT_PROGRESS=1', '-mgeneral-regs-only', '-Wall', '-Wextra', '-Werror',
               '-I', str(ROOT / '.cache/xnu-work/osfmk'), '-I', str(font)]
    ccache = os.environ.get('BK_OBJECT_CACHE_WRAPPER', '').strip()
    cdir = os.environ.get('CCACHE_DIR', '').strip()
    if ccache and cdir and Path(ccache).is_file() and result and str(result[0]) != ccache:
        result = [ccache, *result]
    return result


def run(label, argv):
    log = OUT / (label + '.log')
    with log.open('wb') as stream:
        done = subprocess.run(argv, cwd=record['directory'], stdout=stream, stderr=subprocess.STDOUT)
    if done.returncode:
        tail = log.read_text(errors='replace')[-4000:]
        raise SystemExit(f'{label}: exit {done.returncode}\n{tail}')
    return log


progress_obj = OUT / 'BootProgress.o'
fault_obj = OUT / 'BootFaultProbe.o'
compat_obj = OUT / 'BootProgressNuwaCompat.o'
run('compile-BootProgress', compile_command(source, progress_obj))
run('compile-BootFaultProbe', compile_command(fault_source, fault_obj))
run('compile-BootProgressNuwaCompat', compile_command(compat_source, compat_obj))
archive = OUT / 'libBootProgress.a'
archive.unlink(missing_ok=True)
ar = shutil.which('llvm-ar') or '/usr/bin/llvm-ar'
subprocess.run([ar, 'rcsD', str(archive), str(progress_obj), str(fault_obj), str(compat_obj)], check=True)
report = {
    'archive': str(archive),
    'archive_sha256': hashlib.sha256(archive.read_bytes()).hexdigest(),
    'members': ['BootProgress.o', 'BootFaultProbe.o', 'BootProgressNuwaCompat.o'],
    'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
    'fault_sha256': hashlib.sha256(fault_source.read_bytes()).hexdigest(),
    'compat_sha256': hashlib.sha256(compat_source.read_bytes()).hexdigest(),
    'font_sha256': hashlib.sha256((font / 'Font.h').read_bytes()).hexdigest(),
    'boot_progress_header_sha256': hashlib.sha256((ROOT / '.cache/xnu-work/osfmk/kern/boot_progress.h').read_bytes()).hexdigest(),
}
(OUT / 'build-report.json').write_text(json.dumps(report, indent=2) + '\n')
print('PASS: libBootProgress.a ' + report['archive_sha256'])
