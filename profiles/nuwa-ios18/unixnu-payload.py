#!/usr/bin/env python3
"""Payload-base (static large assets) and merged vendor_boot buildkit stages for nuwa ios-18.6.2-22G100."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

BOARD_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import stage_common  # noqa: E402,F401  (installs private ios-18.6.2-22G100 os-profile hook)
from stage_common import SM8550_SRC, UEFI_SRC, UPSTREAM_ROOT, XNU_SRC, make_ctx  # noqa: E402,F401

from unixnu import feeds, kernel as ux_kernel, payload as ux_payload  # noqa: E402
from unixnu import ramdisk as ux_ramdisk, tree as ux_tree, vendor_boot as ux_vendor_boot  # noqa: E402
from unixnu.devicetree import compile_hardware, generate as generate_adt  # noqa: E402

FAT_EPOCH = 315532800
VENDOR_BOOT_SIZE = 100_663_296


def run_cmd(cmd, cwd, env, log_file):
    Path(log_file).parent.mkdir(parents=True, exist_ok=True)
    with open(log_file, 'wb') as stream:
        done = subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env,
                              stdout=stream, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        tail = Path(log_file).read_text(errors='replace')[-6000:]
        raise RuntimeError(f'Command failed ({done.returncode}): {cmd}\n{tail}')


def validate_gpu_addon(addon_path: Path) -> None:
    """Assert NGPUADD2 carries a non-empty precompiled 22G100 air-cache.nmpack."""
    data = addon_path.read_bytes()
    if len(data) < 24:
        raise RuntimeError(f'GPU addon too small: {addon_path}')
    magic, count, _flags, total = struct.unpack_from('<8sIIQ', data, 0)
    if magic != b'NGPUADD2' or total != len(data):
        raise RuntimeError(f'Invalid NGPUADD2 header in {addon_path}: magic={magic!r} total={total} len={len(data)}')
    at = 24
    found_size = None
    for _ in range(count):
        plen, _fmode, fsize, packed = struct.unpack_from('<IIQQ', data, at)
        at += 24
        name = data[at:at + plen - 1].decode('utf-8', 'replace')
        at += (plen + 7) & ~7
        at += (packed + 7) & ~7
        if name == 'addons/NativeAdrenoMetal.bundle/air-cache.nmpack':
            found_size = fsize
            break
    if found_size is None or found_size == 0:
        raise RuntimeError(f'{addon_path}: missing or empty addons/NativeAdrenoMetal.bundle/air-cache.nmpack')
    print(f'Verified gpuaddon air-cache.nmpack: {found_size} bytes ({count} entries)')


def _clean_host_env() -> dict[str, str]:
    host_env = dict(os.environ)
    host_env['PATH'] = '/usr/local/bin:/usr/bin:/bin'
    host_env['UNIXNU_UEFI'] = str(UEFI_SRC)
    for k in ('CROSS_CLANG', 'CROSS_EXTRA_FLAGS', 'DARWIN_TRIPLE', 'CCC_OVERRIDE_OPTIONS', 'CLT_PREFIX'):
        host_env.pop(k, None)
    return host_env


def _load_kernel_args(ctx, boot_args_path: str | None) -> list[str]:
    if boot_args_path:
        doc = json.loads(Path(boot_args_path).read_text(encoding='utf-8'))
        args = list(doc.get('kernel_args', []))
        if not args:
            raise RuntimeError(f'{boot_args_path} has empty kernel_args')
        return args
    return list(ctx.board['payload'].get('kernel_args', []))


def _resolve_unique_chip_id() -> str:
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
    return unique_chip_id


def _build_unixnu_toml(spec: dict, line: str) -> str:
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
    return config


def stage_payload_base(args):
    """Build reusable static FAT32 base volume containing large immutable runtime assets."""
    ctx = make_ctx()
    spec = ctx.board['payload']
    data_in = Path(args.data_ramdisk).resolve()
    addon_in = Path(args.gpu_addon).resolve()
    trust_in = Path(args.trust_cache).resolve()
    out_base = Path(args.output).resolve()
    out_base.parent.mkdir(parents=True, exist_ok=True)

    if spec.get('runtime', {}).get('gpu_addon') and not addon_in.name.endswith('.bak-t2'):
        validate_gpu_addon(addon_in)

    with tempfile.TemporaryDirectory(prefix='nuwa-payload-base-', dir=str(out_base.parent)) as tmp:
        stage = Path(tmp) / 'stage'
        payloads = stage / 'EFI/UniXNU/Payloads'
        payloads.mkdir(parents=True)
        shutil.copyfile(trust_in, payloads / 'kernel.macho.trustcache')
        shutil.copyfile(addon_in, payloads / 'kernel.macho.gpuaddon')
        shutil.copyfile(data_in, payloads / 'scratch-data.img')
        for p in [stage, *stage.rglob('*')]:
            os.utime(p, (FAT_EPOCH, FAT_EPOCH))
        size_mib = int(spec.get('size_mib', 185))
        ux_payload.write_volume(stage, out_base, spec.get('volume', 'NUWAESP')[:11], size_mib)

    host_env = _clean_host_env()
    mdir_out = subprocess.check_output(
        ['mdir', '-i', str(out_base), '::/EFI/UniXNU/Payloads'],
        env=dict(host_env, MTOOLS_SKIP_CHECK='1', TZ='UTC'),
        text=True,
    )
    for required in ('kernel.macho.gpuaddon', 'kernel.macho.trustcache', 'scratch-data.img'):
        if required not in mdir_out:
            raise RuntimeError(f'payload-base mdir verification failed: {required} missing:\n{mdir_out}')


def stage_vendor_boot(args):
    """Merge dynamic kernel/vroot/ADT/unixnu.toml into payload-base.img via mcopy -o,
    encode UNXNFAT1, and build verified fixed-size vendor_boot.img."""
    stock = Path(args.stock).resolve()
    out_img = Path(args.output).resolve()
    out_img.parent.mkdir(parents=True, exist_ok=True)

    # Legacy fallback path if invoked with --payload.
    if args.payload:
        packed = Path(args.payload[1]).resolve()
        ux_vendor_boot.build(stock, packed, output=out_img, verify_against=True)
        return

    ctx = make_ctx()
    modules = feeds.resolve(ctx)
    ctx.modules = modules
    if not (ctx.tree / 'scripts/patch-xnu-entry-probe.py').is_file():
        ux_tree.assemble(ctx, modules)
    else:
        for name in ('patch-xnu-entry-probe.py', 'xnu-panic-screen.c'):
            src = BOARD_ROOT / 'scripts' / name
            dst = ctx.tree / 'scripts' / name
            if src.is_file():
                shutil.copy2(src, dst)

    spec = ctx.board['payload']
    base_in = Path(args.payload_base[0]).resolve()
    kernel_in = Path(args.prelink[0]).resolve()
    policies_in = Path(args.board_storage[1]).resolve()

    arguments = _load_kernel_args(ctx, args.boot_args)
    line = ux_payload.check_args(arguments)
    if len(line) >= 608:
        raise RuntimeError(f'BOOT_ARGS length {len(line)} B >= 608 B limit')

    host_env = _clean_host_env()
    mtools_env = dict(host_env, MTOOLS_SKIP_CHECK='1', TZ='UTC')
    seal_env = dict(host_env, **ux_kernel.version_env(modules, ctx))

    with tempfile.TemporaryDirectory(prefix='nuwa-vboot-merge-', dir=str(out_img.parent)) as tmp:
        tdir = Path(tmp)
        work_payload = tdir / 'payload.img'
        shutil.copyfile(base_in, work_payload)

        dyn_kernel = tdir / 'kernel.macho'
        shutil.copyfile(kernel_in, dyn_kernel)
        if spec.get('panic_screen') or spec.get('entry_probe_reset_delay'):
            probe = (['--reset-delay', str(int(spec['entry_probe_reset_delay']))]
                     if spec.get('entry_probe_reset_delay') else ['--no-reset'])
            screen = ['--panic-screen', '--no-stage-squares'] if spec.get('panic_screen') else []
            run_cmd(
                ['python3', ctx.tree / 'scripts/patch-xnu-entry-probe.py', dyn_kernel, *screen, *probe],
                cwd=ctx.tree, env=host_env, log_file=ctx.logs / 'bk-payload-patch.log',
            )
            if b'_source_corecrypto14_bootstrap\0' in kernel_in.read_bytes():
                boot_args = ' '.join([line, *spec.get('install', {}).get('confirm_args', [])])
                run_cmd(
                    ['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py',
                     dyn_kernel, '--kernel-args', boot_args],
                    cwd=ctx.tree, env=seal_env, log_file=ctx.logs / 'bk-payload-seal.log',
                )

        dyn_vroot = tdir / 'kernel.macho.vroot'
        shutil.copyfile(policies_in, dyn_vroot)

        dtb = compile_hardware(ctx)
        adt_bytes = generate_adt(
            dtb, ctx.board, unique_chip_id=_resolve_unique_chip_id(),
            data=True, trust=True, addon=True, root_policies=True,
        )
        dyn_adt = tdir / 'kernel.macho.adt'
        dyn_adt.write_bytes(adt_bytes)
        if args.output_adt:
            out_adt = Path(args.output_adt).resolve()
            out_adt.parent.mkdir(parents=True, exist_ok=True)
            out_adt.write_bytes(adt_bytes)

        dyn_toml = tdir / 'unixnu.toml'
        dyn_toml.write_text(_build_unixnu_toml(spec, line), encoding='utf-8')

        for p in (dyn_kernel, dyn_vroot, dyn_adt, dyn_toml):
            os.utime(p, (FAT_EPOCH, FAT_EPOCH))

        # Check FAT32 free space before overwriting dynamic files in place.
        mdir_root = subprocess.check_output(['mdir', '-i', str(work_payload), '::/'],
                                            env=mtools_env, text=True)
        dyn_total = sum(p.stat().st_size for p in (dyn_kernel, dyn_vroot, dyn_adt, dyn_toml))
        free_bytes = None
        for ln in mdir_root.splitlines():
            if 'bytes free' in ln:
                digits = ''.join(ch for ch in ln.split('bytes free')[0] if ch.isdigit())
                if digits:
                    free_bytes = int(digits)
        if free_bytes is not None and free_bytes < dyn_total:
            raise RuntimeError(
                f'Insufficient FAT32 free space in payload-base.img: free={free_bytes} < needed={dyn_total}'
            )

        for src, dst in (
            (dyn_kernel, '::/EFI/UniXNU/Payloads/kernel.macho'),
            (dyn_vroot, '::/EFI/UniXNU/Payloads/kernel.macho.vroot'),
            (dyn_adt, '::/EFI/UniXNU/Payloads/kernel.macho.adt'),
            (dyn_toml, '::/EFI/UniXNU/unixnu.toml'),
        ):
            subprocess.run(['mcopy', '-o', '-m', '-i', str(work_payload), str(src), dst],
                           env=mtools_env, check=True)

        mdir_out = subprocess.check_output(
            ['mdir', '-i', str(work_payload), '::/EFI/UniXNU/Payloads'],
            env=mtools_env, text=True,
        )
        for required in ('kernel.macho', 'kernel.macho.gpuaddon', 'kernel.macho.vroot', 'kernel.macho.adt'):
            if required not in mdir_out:
                raise RuntimeError(f'mdir verification failed: {required} missing:\n{mdir_out}')

        work_packed = tdir / 'payload.packed.img'
        ux_ramdisk.encode(work_payload, work_packed, UEFI_SRC, ctx.tree, UPSTREAM_ROOT)
        if work_packed.read_bytes()[:8] != b'UNXNFAT1':
            raise RuntimeError('payload.packed.img missing UNXNFAT1 magic')

        ux_vendor_boot.build(stock, work_packed, output=out_img, verify_against=True)
        actual_size = out_img.stat().st_size
        if actual_size != VENDOR_BOOT_SIZE:
            raise RuntimeError(f'Unexpected vendor_boot.img size: {actual_size} != {VENDOR_BOOT_SIZE}')


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='stage', required=True)

    pb = sub.add_parser('payload-base')
    pb.add_argument('--data-ramdisk', required=True)
    pb.add_argument('--gpu-addon', required=True)
    pb.add_argument('--trust-cache', required=True)
    pb.add_argument('--output', required=True)
    pb.set_defaults(func=stage_payload_base)

    vb = sub.add_parser('vendor_boot')
    vb.add_argument('--payload', nargs='+', required=False)
    vb.add_argument('--payload-base', nargs='+', required=False)
    vb.add_argument('--prelink', nargs='+', required=False)
    vb.add_argument('--board-storage', nargs='+', required=False)
    vb.add_argument('--boot-args', required=False)
    vb.add_argument('--stock', required=True)
    vb.add_argument('--output', required=True)
    vb.add_argument('--output-adt', required=False)
    vb.set_defaults(func=stage_vendor_boot)

    args = parser.parse_args()
    if args.stage == 'vendor_boot' and not args.payload:
        if not args.payload_base or not args.prelink or not args.board_storage:
            parser.error('vendor_boot requires --payload-base, --prelink, and --board-storage (or legacy --payload)')
    args.func(args)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
