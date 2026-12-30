#!/usr/bin/env python3
"""Compile the WiFi module (Ath12kWifi) to kernel objects for the board build. Usage: build-ath12k-wifi.py <module dir> <output dir>
Prints one line "OBJ <path>" per object. The module fetches its pinned public sources with tools/fetch-sources.sh and lays out its generated include trees with tools/prepare.sh first."""
import hashlib, json, os, shlex, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from kernel_target import IOS_VERSION, TRIPLE

module = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
out.mkdir(parents=True, exist_ok=True)
(out / 'build-report.json').unlink(missing_ok=True)
raw = out / 'raw'
raw.mkdir(exist_ok=True)
shim_bin = out / 'bin'
shim_bin.mkdir(parents=True, exist_ok=True)
patch_shim = shim_bin / 'patch'
patch_shim.write_text(
    '#!/usr/bin/env bash\n'
    'set -euo pipefail\n'
    'patch_file=""\n'
    'while [[ $# -gt 0 ]]; do\n'
    '  if [[ "$1" == "-i" ]]; then patch_file="$2"; shift 2; else shift; fi\n'
    'done\n'
    'exec git apply --unsafe-paths -p1 "$patch_file"\n'
)
patch_shim.chmod(0o755)
no_pyc_env = {**os.environ, 'PYTHONDONTWRITEBYTECODE': '1', 'PATH': f'{shim_bin}:{os.environ.get("PATH", "")}'}
subprocess.run(['bash', str(module / 'tools/fetch-sources.sh')], check=True, stdout=subprocess.DEVNULL, env=no_pyc_env)
subprocess.run(['bash', str(module / 'tools/prepare.sh')], check=True, stdout=subprocess.DEVNULL, env=no_pyc_env)
clang = subprocess.run(['xcrun', '-f', 'clang'], check=True, capture_output=True, text=True).stdout.strip()
resource = subprocess.run([clang, '-print-resource-dir'], check=True, capture_output=True, text=True).stdout.strip() + '/include'
is_ios18 = IOS_VERSION.split('.')[0] == '18' or os.environ.get('UNIXNU_IPSW_BUILD') == '22G100'
flags = ['-target', TRIPLE, '-mkernel', '-Oz', '-g0', '-ffreestanding', '-fno-builtin', '-fno-common', '-fno-strict-aliasing', '-fwrapv',
         '-fno-stack-protector', '-Wno-incompatible-pointer-types', '-Wno-error', '-fno-delete-null-pointer-checks', '-mgeneral-regs-only', '-momit-leaf-frame-pointer', '-std=gnu11', '-w',
         '-DCONFIG_CFG80211=1', '-DCONFIG_MAC80211=1',
         '-DCONFIG_MAC80211_STA_HASH_MAX_SIZE=0', '-DCONFIG_MAC80211_RC_DEFAULT=""',
         '-nostdinc', '-isystem', str(module / 'shim/libc'), '-isystem', resource, '-include', 'lx_pci.h',
         '-I', str(module / 'shim/include'), '-I', str(module / 'include'), '-I', str(module / 'out/pinned'), '-I', str(module / 'src')]
# Keep ATH12K debug macros enabled only where required (nw_debug.c / core.c) to slim the kernel image.
if is_ios18:
    flags.append(f'-fmacro-prefix-map={module}=ath12k')
flags += ['-I', str(module / 'out')]
trees = {'ath12k': ['-I', str(module / 'out/ath12k-src'), '-I', str(module / 'out/ath12k-src/wifi7')],
         'mhi': ['-I', str(module / 'out/mhi-src')], 'qmi': ['-I', str(module / 'out/os-src')]}
trees.update({name: ['-I', str(module / 'out' / name)] for name in ('mac80211', 'cfg80211')})
trees['generated'] = trees['cfg80211']
trees['crypto'] = ['-I', str(module / 'shim/crypto'), '-I', str(module / 'out/crypto')]

# Stage minimal nuwa runtime fixes in out/staged without modifying drivers/Ath12kWifi submodule.
staged_dir = out / 'staged'
if staged_dir.exists():
    shutil.rmtree(staged_dir)
staged_dir.mkdir(parents=True, exist_ok=True)
staged_overrides = {}

def _stage_replace(rel_src, src_path, replacements, key=None):
    text = src_path.read_text()
    for old, new in replacements:
        if old not in text:
            raise SystemExit(f'ath12k staging anchor missing in {rel_src}: {old[:60]!r}')
        text = text.replace(old, new, 1)
    dst = staged_dir / rel_src
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text(text)
    staged_overrides[key or rel_src] = dst

_hw_src = module / 'out/ath12k-src/wifi7/hw.c'
_hw_text = _hw_src.read_text()
_wcn_pos = _hw_text.find('"wcn7850 hw2.0"')
if _wcn_pos < 0:
    raise SystemExit('ath12k staging: wcn7850 hw2.0 not found in wifi7/hw.c')
_idle_pos = _hw_text.find('.idle_ps = true,', _wcn_pos)
if _idle_pos < 0 or _idle_pos - _wcn_pos > 4000:
    raise SystemExit('ath12k staging: wcn7850 .idle_ps = true not found')
_hw_text = _hw_text[:_idle_pos] + '.idle_ps = false,' + _hw_text[_idle_pos + len('.idle_ps = true,'):]
for _field_old, _field_new in (
    ('.supports_sta_ps = true,', '.supports_sta_ps = false,'),
    ('.supports_aspm = true,', '.supports_aspm = false,'),
):
    _fpos = _hw_text.find(_field_old, _wcn_pos)
    if _fpos < 0 or _fpos - _wcn_pos > 5000:
        raise SystemExit(f'ath12k staging: wcn7850 {_field_old} not found')
    _hw_text = _hw_text[:_fpos] + _field_new + _hw_text[_fpos + len(_field_old):]
import re as _re
_hw_dir = _hw_src.parent
_hw_text = _re.sub(
    r'#include\s+"([^"]+)"',
    lambda m: f'#include "{os.path.normpath(os.path.join(str(_hw_dir), m.group(1)))}"',
    _hw_text,
)
_hw_dst = staged_dir / 'ath12k/wifi7/hw.c'
_hw_dst.parent.mkdir(parents=True, exist_ok=True)
_hw_dst.write_text(_hw_text)
staged_overrides['ath12k:wifi7/hw.c'] = _hw_dst

_stage_replace(
    'src/nw_cfg80211_control.c',
    module / 'src/nw_cfg80211_control.c',
    [('    dev_close(primary); rtnl_unlock();\n  }\n}',
      '    dev_close(primary); rtnl_unlock();\n    lx_pump();\n    rcu_barrier();\n  }\n}'),
     ('  int result = radio_enabled ? dev_open(primary, NULL) : 0;',
      '  int result = (radio_enabled && request->header.operation != NW_CONTROL_INFO) ? dev_open(primary, NULL) : 0;')],
    key='src/nw_cfg80211_control.c',
)
_stage_replace(
    'src/nw_wifi.c',
    module / 'src/nw_wifi.c',
    [('  lx_log(3, "stuck: asking for the RAM dump: %d", mhi_force_rddm_mode(ath12k_pci_priv(ab)->mhi_ctrl));',
      '  if (ath12k_pci_priv(ab)->mhi_ctrl->rddm_image)\n    lx_log(3, "stuck: asking for the RAM dump: %d", mhi_force_rddm_mode(ath12k_pci_priv(ab)->mhi_ctrl));\n  else\n    lx_log(3, "stuck: rddm_image absent, skipping forced MHI_STATE_SYS_ERR");')],
    key='src/nw_wifi.c',
)

jobs = []
for line in (module / 'tools/sources.txt').read_text().splitlines():
    line = line.strip()
    if not line or line.startswith('#'):
        continue
    tree, _, name = line.partition(':') if ':' in line else ('', '', line)
    if line in staged_overrides:
        src = staged_overrides[line]
    elif tree == 'ath12k':
        src = module / 'out/ath12k-src' / name
    elif tree == 'mhi':
        src = module / 'out/mhi-src' / name
    elif tree == 'qmi':
        src = module / 'out/os-src' / name
    elif tree in ('mac80211', 'cfg80211', 'crypto'):
        src = module / 'out' / tree / name
    elif tree == 'generated':
        src = module / 'out' / name
    else:
        src = module / name
    obj = out / (('w7_' if '/wifi7/' in str(src) else tree + '_' if tree else '') + src.stem + '.o')
    extra = trees.get(tree, trees['ath12k'] if name.startswith('src/') else [])
    if name.startswith('src/nw_cfg80211_'): extra = trees['cfg80211']
    if name == 'src/nw_fils.c': extra = trees['mac80211']
    if name == 'src/nw_crypto_mac80211.c': extra = trees['crypto'] + trees['mac80211']
    if tree == 'crypto' and name == 'aes-siv.c':
        extra = [*extra, '-Daes_siv_encrypt=nw_aes_siv_encrypt', '-Daes_siv_decrypt=nw_aes_siv_decrypt']
    if name == 'src/nw_debug.c' or name == 'core.c':
        extra = [*extra, '-DCONFIG_ATH12K_DEBUG']
    jobs.append((src, obj, extra))

def build(job):
    src, obj, extra = job
    raw_obj = raw / obj.name
    dependencies = raw_obj.with_suffix('.d')
    identity = raw_obj.with_suffix('.inputs.json')
    command = [clang, '-c', *extra, *flags, '-MD', '-MF', str(dependencies), str(src), '-o', str(raw_obj)]
    if raw_obj.exists() and identity.exists():
        record = json.loads(identity.read_text())
        if record.get('schema') == 1 and record.get('command') == command and record.get('object_sha256') == hashlib.sha256(raw_obj.read_bytes()).hexdigest() and all(
            Path(path).is_file() and hashlib.sha256(Path(path).read_bytes()).hexdigest() == digest
            for path, digest in record.get('dependencies', {}).items()):
            return raw_obj
    r = subprocess.run(command, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stderr)
        raise SystemExit(f'compile failed: {src}')
    obj.with_suffix('.command.json').write_text(json.dumps(command) + '\n')
    header_paths = shlex.split(dependencies.read_text().replace('\\\n', '').partition(':')[2])
    identity.write_text(json.dumps({'schema': 1, 'command': command, 'object_sha256': hashlib.sha256(raw_obj.read_bytes()).hexdigest(),
        'dependencies': {str(Path(path).absolute()): hashlib.sha256(Path(path).read_bytes()).hexdigest() for path in header_paths}}, sort_keys=True) + '\n')
    return raw_obj

with ThreadPoolExecutor(8) as pool:
    raw_objects = list(pool.map(build, jobs))

# The module's global names (sock_release, kernel_sendmsg, ...) are common in a kernel: give every one the prefix nwk_ except the entry points the board uses.
keep = {'_nw_wifi_start', '_nw_wifi_step', '_nw_wifi_stop', '_nw_wifi_stats', '_nw_wifi_set_events', '_nw_wifi_scan',
        '_nw_wifi_scan_frequencies', '_nw_wifi_bss_count',
        '_nw_wifi_bss_get', '_nw_wifi_connect', '_nw_wifi_disconnect', '_nw_wifi_tx', '_nw_wifi_status_get', '_nw_wifi_where',
        '_nw_wifi_power',
        '_nw_wifi_tx_packet', '_nw_wifi_tx_packet_ex', '_nw_wifi_link_state',
        '_nw_wifi_tx_reasons', '_nw_wifi_buffer_stats_get', '_nw_wifi_buffer_pool_configure', '_nw_wifi_buffer_pool_trim',
        '_nw_wifi_irq_mode', '_nw_wifi_irq_pending', '_nw_wifi_wait_ms', '_nw_wifi_poll'}
keep.update({'_nw_wifi_control_transport_set', '_nw_wifi_control_attach', '_nw_wifi_control_detach',
             '_nw_wifi_control_receive', '_nw_wifi_control_writable', '_nw_wifi_control_stats_get'})
keep.add('_nw_wifi_set_platform')
keep.update({'_nw_wifi_m3_request', '_nw_wifi_m3_state', '_nw_wifi_teardown_pending'})
objs = [o for _, o, _ in jobs]
names = set()
if shutil.which('brew'):
    llvm = Path(subprocess.run(['brew', '--prefix', 'llvm'], check=True, capture_output=True, text=True).stdout.strip()) / 'bin'
elif shutil.which('llvm-objcopy'):
    llvm = Path(shutil.which('llvm-objcopy')).resolve().parent
else:
    llvm = Path('/opt/unixnu-linux/llvm/bin')
for o in raw_objects:
    r = subprocess.run([str(llvm / 'llvm-nm'), '-g', '--defined-only', str(o)], check=True, capture_output=True, text=True)
    for line in r.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] not in keep:
            names.add(parts[2])
mapping = out / 'rename.txt'
mapping.write_text(''.join(f'{n} _nwk{n}\n' for n in sorted(names)))
for o in objs:
    shutil.copyfile(raw / o.name, o)
    subprocess.run([str(llvm / 'llvm-objcopy'), f'--redefine-syms={mapping}', str(o)], check=True)
(out / 'build-report.json').write_text(json.dumps({
    'runtime': 'mainline', 'legacy_station_linked': False, 'hardware_verified': False,
    'objects': [{'path': str(obj), 'source': str(src), 'source_sha256': hashlib.sha256(src.read_bytes()).hexdigest(),
                 'object_sha256': hashlib.sha256(obj.read_bytes()).hexdigest()} for src, obj, _ in jobs],
    'source_identity': json.loads((module / 'out/source-identity.json').read_text()),
    'flags': flags,
}, indent=2) + '\n')
for o in objs:
    print(f'OBJ {o}')
