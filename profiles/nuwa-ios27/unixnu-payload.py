#!/usr/bin/env python3
"""Payload (panic-screen + ADT + FAT + UNXNFAT1) and vendor_boot buildkit stages for nuwa ios-27.0.1-24A446."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import types

BOARD_ROOT = Path(__file__).resolve().parents[2]
NUWA_ROOT = BOARD_ROOT.parent
UPSTREAM_ROOT = (NUWA_ROOT.parent / 'UniXNU-upstream').resolve()
XNU_SRC = (NUWA_ROOT / 'offline-sources' / 'xnu-12377.121.6').resolve()
SM8550_SRC = (NUWA_ROOT / 'UniXNU-sm8550-common').resolve()
UEFI_SRC = Path(os.environ.get('UNIXNU_UEFI', str(NUWA_ROOT / 'uefi-nuwa'))).resolve()
FEEDS_DIR = (UPSTREAM_ROOT / 'out' / 'feeds').resolve()
BK_UNIXNU_OUT = Path(os.environ.get('NUWA_BK_OUT', '/root/nuwa-ios27-bk/unixnu-out')).resolve()

sys.path.insert(0, str(UPSTREAM_ROOT / 'scripts'))
from unixnu import feeds, kernel as ux_kernel, payload as ux_payload  # noqa: E402
from unixnu import ramdisk as ux_ramdisk, tree as ux_tree, vendor_boot as ux_vendor_boot  # noqa: E402
from unixnu.config import Context  # noqa: E402
from unixnu.devicetree import compile_hardware, generate as generate_adt  # noqa: E402


def _local_feed_modules() -> list[str]:
    mapping = [('refer', 'xnu', XNU_SRC), ('soc', 'sm8550', SM8550_SRC)]
    prefixes = {
        ('refer', 'edk2'): 'mu_basecore-*',
        ('driver', 'ShengUfs'): 'ShengUfs-*',
        ('driver', 'Ath12kWifi'): 'Ath12kWifi-*',
    }
    if FEEDS_DIR.is_dir():
        for (kind, name), pattern in prefixes.items():
            matches = sorted(p for p in FEEDS_DIR.glob(pattern) if p.is_dir())
            if matches:
                mapping.append((kind, name, matches[0]))
    return [f'{kind}:{name}={path}' for kind, name, path in mapping]


def make_ctx():
    args = types.SimpleNamespace(
        command='build',
        config=None,
        device=str(BOARD_ROOT),
        os=None,
        out=str(BK_UNIXNU_OUT),
        jobs=int(os.environ.get('JOBS', '16')),
        local=None, local_driver=None, local_kit=None, local_patch=None,
        local_script=None, local_package=None, local_refer=None, local_soc=None,
        local_module=_local_feed_modules(),
        uefi=str(UEFI_SRC), clang_bin=None, edk2=None, kernel_sdk=None,
        kernel_tools=None, kernelcache=None, skip_prelink=False,
        skip_preflight=False, kernel=None, kernel_arg=[], boot_menu_theme=None,
        trust_cache=None, owner_trust_cache=None, skip_setup=False,
        data_ramdisk=None, init_data=False, gpu_addon=None, gpu_backend=None,
        unique_chip_id=None, ipsw=None, dry_run=False, object=[], target='RELEASE',
    )
    ctx = Context(args)
    ctx.work.mkdir(parents=True, exist_ok=True)
    ctx.logs.mkdir(parents=True, exist_ok=True)
    return ctx


def run_cmd(cmd, cwd, env, log_file):
    Path(log_file).parent.mkdir(parents=True, exist_ok=True)
    with open(log_file, 'wb') as stream:
        done = subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env,
                              stdout=stream, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        tail = Path(log_file).read_text(errors='replace')[-6000:]
        raise RuntimeError(f'Command failed ({done.returncode}): {cmd}\n{tail}')


def stage_payload(args):
    ctx = make_ctx()
    modules = feeds.resolve(ctx)
    ctx.modules = modules
    # Ensure scripts/ and dts are present in ctx.tree without disturbing isolated copies.
    if not (ctx.tree / 'scripts/patch-xnu-entry-probe.py').is_file():
        ux_tree.assemble(ctx, modules)
    else:
        # Refresh board scripts used by payload stage.
        for name in ('patch-xnu-entry-probe.py', 'xnu-panic-screen.c'):
            src = BOARD_ROOT / 'scripts' / name
            dst = ctx.tree / 'scripts' / name
            if src.is_file():
                shutil.copy2(src, dst)

    spec = ctx.board['payload']
    kernel_in = Path(args.prelink[0]).resolve()
    policies_in = Path(args.board_storage[1]).resolve()
    data_in = Path(args.data_ramdisk).resolve()
    addon_in = Path(args.gpu_addon).resolve()
    trust_in = Path(args.trust_cache).resolve()

    arguments = list(spec.get('kernel_args', []))
    line = ux_payload.check_args(arguments)
    if len(line) >= 608:
        raise RuntimeError(f'BOOT_ARGS length {len(line)} B >= 608 B limit')
    if 'boot-progress=2' not in arguments:
        raise RuntimeError('board.toml kernel_args missing boot-progress=2')

    # Clean host environment (without Darwin CROSS_EXTRA_FLAGS / clt wrapper) for freestanding aarch64-none-elf clang.
    host_env = dict(os.environ)
    host_env['PATH'] = '/usr/local/bin:/usr/bin:/bin'
    host_env['UNIXNU_UEFI'] = str(UEFI_SRC)
    for k in ('CROSS_CLANG', 'CROSS_EXTRA_FLAGS', 'DARWIN_TRIPLE', 'CCC_OVERRIDE_OPTIONS', 'CLT_PREFIX'):
        host_env.pop(k, None)

    seal_env = dict(host_env, **ux_kernel.version_env(modules, ctx))

    out_payload = Path(args.output_payload).resolve()
    out_packed = Path(args.output_packed).resolve()
    out_adt = Path(args.output_adt).resolve()
    out_payload.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix='nuwa-payload-stage-', dir=str(out_payload.parent)) as tmp:
        stage = Path(tmp) / 'stage'
        payloads = stage / 'EFI/UniXNU/Payloads'
        payloads.mkdir(parents=True)
        staged_kernel = payloads / 'kernel.macho'
        shutil.copyfile(kernel_in, staged_kernel)

        if spec.get('panic_screen') or spec.get('entry_probe_reset_delay'):
            probe = (['--reset-delay', str(int(spec['entry_probe_reset_delay']))]
                     if spec.get('entry_probe_reset_delay') else ['--no-reset'])
            screen = ['--panic-screen'] if spec.get('panic_screen') else []
            run_cmd(
                ['python3', ctx.tree / 'scripts/patch-xnu-entry-probe.py', staged_kernel, *screen, *probe],
                cwd=ctx.tree, env=host_env, log_file=ctx.logs / 'bk-payload-patch.log',
            )
            if b'_source_corecrypto14_bootstrap\0' in kernel_in.read_bytes():
                boot_args = ' '.join([line, *spec.get('install', {}).get('confirm_args', [])])
                run_cmd(
                    ['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py',
                     staged_kernel, '--kernel-args', boot_args],
                    cwd=ctx.tree, env=seal_env, log_file=ctx.logs / 'bk-payload-seal.log',
                )

        shutil.copyfile(trust_in, payloads / 'kernel.macho.trustcache')
        shutil.copyfile(addon_in, payloads / 'kernel.macho.gpuaddon')
        shutil.copyfile(policies_in, payloads / 'kernel.macho.vroot')
        shutil.copyfile(data_in, payloads / 'scratch-data.img')

        dtb = compile_hardware(ctx)
        unique_chip_id = os.environ.get('UNIXNU_UNIQUE_CHIP_ID')
        if not unique_chip_id:
            local_toml = UPSTREAM_ROOT / 'unixnu.local.toml'
            if local_toml.is_file():
                import tomllib
                local_cfg = tomllib.loads(local_toml.read_text(encoding='utf-8'))
                unique_chip_id = (
                    local_cfg.get('unique_chip_id')
                    or local_cfg.get('build', {}).get('unique_chip_id')
                    or local_cfg.get('payload', {}).get('adt', {}).get('unique_chip_id')
                )
        if not unique_chip_id:
            raise RuntimeError('Missing unique_chip_id (set UNIXNU_UNIQUE_CHIP_ID or UniXNU-upstream/unixnu.local.toml)')
        adt_bytes = generate_adt(
            dtb, ctx.board, unique_chip_id=unique_chip_id,
            data=True, trust=True, addon=True, root_policies=True,
        )
        (payloads / 'kernel.macho.adt').write_bytes(adt_bytes)
        out_adt.write_bytes(adt_bytes)

        config = (
            f'version = 1\n[boot]\ntimeout = {spec.get("timeout", 3)}\ndefault = "xnu"\n'
            f'[kits]\nautoload = false\n'
            f'[[entry]]\nid = "xnu"\ntitle = "{spec.get("title", "UniXNU")}"\ntype = "xnu"\n'
            f'path = "Payloads/kernel.macho"\ninitrd = "Payloads/scratch-data.img"\nargs = "{line}"\n'
        )
        install = spec.get('install')
        if install:
            config += (
                f'[[entry]]\nid = "install"\ntitle = {json.dumps(install.get("title", "Install and boot"))}\n'
                f'confirm = {json.dumps(install["confirm"])}\n'
                f'confirm_titles = {json.dumps(install.get("confirm_titles", []))}\n'
                f'confirm_args = {json.dumps(install.get("confirm_args", []))}\n'
                f'type = "xnu"\npath = "Payloads/kernel.macho"\ninitrd = "Payloads/scratch-data.img"\nargs = "{line}"\n'
            )
        config += (
            '[[entry]]\nid = "reset"\ntitle = "Restart"\ntype = "action"\naction = "reset"\n'
            '[[entry]]\nid = "shutdown"\ntitle = "Power off"\ntype = "action"\naction = "shutdown"\n'
        )
        if spec.get('tools'):
            config += '[[entry]]\nid = "tools"\ntitle = "Tools"\ntype = "action"\naction = "tools"\n'
        (stage / 'EFI/UniXNU/unixnu.toml').write_text(config, encoding='utf-8')

        for p in [stage, *stage.rglob('*')]:
            os.utime(p, (ux_payload.EPOCH, ux_payload.EPOCH))

        size_mib = int(spec.get('size_mib', 185))
        ux_payload.write_volume(stage, out_payload, spec.get('volume', 'NUWAESP')[:11], size_mib)

    mdir_out = subprocess.check_output(
        ['mdir', '-i', str(out_payload), '::/EFI/UniXNU/Payloads'],
        env=dict(host_env, MTOOLS_SKIP_CHECK='1', TZ='UTC'),
        text=True,
    )
    if 'kernel.macho.gpuaddon' not in mdir_out:
        raise RuntimeError(f'mdir verification failed: kernel.macho.gpuaddon missing:\n{mdir_out}')

    ux_ramdisk.encode(out_payload, out_packed, UEFI_SRC, ctx.tree, UPSTREAM_ROOT)
    if out_packed.read_bytes()[:8] != b'UNXNFAT1':
        raise RuntimeError('payload.packed.img missing UNXNFAT1 magic')


def stage_vendor_boot(args):
    stock = Path(args.stock).resolve()
    packed = Path(args.payload[1]).resolve()
    out_img = Path(args.output).resolve()
    ux_vendor_boot.build(stock, packed, output=out_img, verify_against=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='stage', required=True)

    p = sub.add_parser('payload')
    p.add_argument('--prelink', nargs='+', required=True)
    p.add_argument('--board-storage', nargs='+', required=True)
    p.add_argument('--data-ramdisk', required=True)
    p.add_argument('--gpu-addon', required=True)
    p.add_argument('--trust-cache', required=True)
    p.add_argument('--output-payload', required=True)
    p.add_argument('--output-packed', required=True)
    p.add_argument('--output-adt', required=True)
    p.set_defaults(func=stage_payload)

    p = sub.add_parser('vendor_boot')
    p.add_argument('--payload', nargs='+', required=True)
    p.add_argument('--stock', required=True)
    p.add_argument('--output', required=True)
    p.set_defaults(func=stage_vendor_boot)

    args = parser.parse_args()
    args.func(args)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
