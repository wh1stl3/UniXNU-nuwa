#!/usr/bin/env python3
"""Buildkit stage: kernel-link."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    UPSTREAM_ROOT, assemble_tree, build_env, make_ctx, patch_apple_key_store_state,
    run_cmd, sha256_file, sync_private_copy,
)
from stage_hid_patch import prepare_sheng_hid_input  # noqa: E402
from stage_board_display import patch_nuwa_gop_m6_pacing  # noqa: E402
from net_log_objects import rebuild_net_log_objects  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-objects', nargs='+', required=True)
    parser.add_argument('--upstream-archives', nargs='+', required=True)
    parser.add_argument('--board-storage', nargs='+', required=True)
    parser.add_argument('--board-bootprogress', nargs='+', required=True)
    parser.add_argument('--board-display', nargs='+', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    for drv in ('AppleKeyStoreState', 'ArmCpu'):
        drv_dir = ctx.tree / 'drivers' / drv
        if drv_dir.exists() and not drv_dir.is_symlink() and drv_dir.is_dir():
            shutil.rmtree(drv_dir)
    modules = assemble_tree(ctx)
    patch_apple_key_store_state(ctx)
    (ctx.tree / 'build/apple-key-store-state/NativeKeyStoreEvents.late.o').unlink(missing_ok=True)
    env = build_env(ctx, modules)
    env['UNIXNU_PATCH_LIST'] = str(ctx.work / 'xnu-patches.list')
    env['NUWA_SKIP_BOOTPROGRESS_BUILD'] = '1'

    storage_a, storage_pol = Path(args.board_storage[0]), Path(args.board_storage[1])
    bp_a = Path(args.board_bootprogress[0])
    disp_a, disp_rep = Path(args.board_display[0]), Path(args.board_display[1])

    copies = [
        (storage_a, ctx.tree / 'build/sheng-source-storage/libShengSourceStorage.a'),
        (storage_a, ctx.tree / 'build/sheng-ufs/libShengUfs.a'),
        (storage_pol, ctx.tree / 'build/sheng-source-storage/root-policies.bin'),
        (bp_a, ctx.tree / 'build/boot-progress/libBootProgress.a'),
        (disp_a, ctx.tree / 'build/native-legacy-display/libNativeLegacyDisplay.late.a'),
        (disp_rep, ctx.tree / 'build/native-legacy-display/build-report.json'),
    ]
    for src, dst in copies:
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-bootprogress-build-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-link-bootprogress-patch.log')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    prepare_sheng_hid_input(ctx)
    run_cmd(['python3', ctx.tree / 'scripts/apply_nuwa_dpu_fp16.py',
             str(ctx.tree / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp')],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-link-dpu-fp16-patch.log')
    patch_nuwa_gop_m6_pacing(ctx.tree / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp')

    obj_dir = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    noctf = obj_dir / 'mach.development.bcm2837.unstripped.noctf'
    unstripped = obj_dir / 'mach.development.bcm2837.unstripped'
    for stale in (unstripped, noctf, obj_dir / 'mach.development.bcm2837'):
        stale.unlink(missing_ok=True)

    seal_script = ctx.tree / 'scripts/seal-source-crypto-kernel.py'
    if seal_script.is_symlink():
        raw_seal = seal_script.resolve().read_text(encoding='utf-8')
        seal_script.unlink()
        seal_script.write_text(raw_seal, encoding='utf-8')
    seal_txt = seal_script.read_text(encoding='utf-8')
    old_flips = "flips = [b'_static_if_test_key_true_to_false_jump_key', b'_static_if_test_key_false_to_true_jump_key']\npresent = symbols({b'_static_if_tests_setup', *flips})"
    new_flips = ("flips = [b'_static_if_test_key_true_to_false_jump_key', b'_static_if_test_key_false_to_true_jump_key']\n"
                 "alt_flips = [b'_key_true_to_false_jump_key', b'_key_false_to_true_jump_key']\n"
                 "present = symbols({b'_static_if_tests_setup', *flips, *alt_flips})\n"
                 "if not all(n in present for n in flips) and all(n in present for n in alt_flips):\n"
                 "    flips = alt_flips")
    if old_flips in seal_txt:
        seal_script.write_text(seal_txt.replace(old_flips, new_flips, 1), encoding='utf-8')

    rebuild_net_log_objects(obj_dir, ctx.work / 'net-log-leaf', env)

    run_cmd(['bash', ctx.tree / 'scripts/build-xnu-4k-baseline.sh'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-kernel-link.log')

    if not unstripped.is_file():
        raise RuntimeError(f'Missing linked native kernel: {unstripped}')
    if not noctf.is_file() or sha256_file(noctf) != sha256_file(unstripped):
        shutil.copy2(unstripped, noctf)
        run_cmd(['python3', ctx.tree / 'scripts/seal-source-crypto-kernel.py', str(noctf)],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-kernel-seal-noctf.log')

    dst = Path(args.output)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(noctf, dst)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
