#!/usr/bin/env python3
"""Buildkit stage: board-storage."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, apply_patch_in_private_dir, assemble_tree,
    build_env, make_ctx, run_cmd, sync_private_copy,
)

_DELTA_BIN_REL = Path('.cache/data-deltas-22G100.bin')
_DELTA_BIN_SHA256 = '8d7d5edf4bd8065ba87d17f4ae21bf58c4e4437246120a00b2504e52f8ee5a32'


def _compile_delta_blob(ctx, env: dict[str, str], storage_out: Path) -> Path:
    delta_bin = BOARD_ROOT / _DELTA_BIN_REL
    if not delta_bin.is_file():
        raise RuntimeError(f'Missing NUWADLT1 delta bundle: {delta_bin}')
    data = delta_bin.read_bytes()
    actual_sha = hashlib.sha256(data).hexdigest()
    if actual_sha != _DELTA_BIN_SHA256:
        raise RuntimeError(
            f'{delta_bin}: sha256 mismatch {actual_sha} != {_DELTA_BIN_SHA256}'
        )

    blob_c = storage_out / 'nuwa_data_deltas_blob.c'
    blob_o = storage_out / 'nuwa_data_deltas_blob.o'
    blob_d = storage_out / 'nuwa_data_deltas_blob.d'
    blob_c.write_text(
        '/* Generated NUWADLT1 delta bundle; build output only. */\n'
        '#include <stdint.h>\n'
        f'const uint32_t nuwa_data_deltas_size = {len(data)}u;\n'
        f'__attribute__((aligned(4))) const uint8_t nuwa_data_deltas_blob[{len(data)}] = {{'
        + ','.join(str(b) for b in data)
        + '};\n',
        encoding='utf-8',
    )

    anchor_cmd_path = storage_out / 'RootAnchor.command.json'
    anchor_c = str(storage_out / 'RootAnchor.c')
    anchor_o = str(storage_out / 'RootAnchor.o')
    anchor_d = str(storage_out / 'RootAnchor.d')
    cmd = [
        str(blob_c) if tok == anchor_c else
        str(blob_o) if tok == anchor_o else
        str(blob_d) if tok == anchor_d else tok
        for tok in json.loads(anchor_cmd_path.read_text(encoding='utf-8'))
    ]
    c_cwd = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT'
    run_cmd(cmd, cwd=c_cwd, env=env, log_file=ctx.logs / 'bk-board-storage-delta-blob.log')
    (storage_out / 'nuwa_data_deltas_blob.command.json').write_text(
        json.dumps(cmd, indent=2) + '\n', encoding='utf-8'
    )

    subprocess.run(
        [
            'python3', '-c',
            'import sys; sys.path.insert(0, sys.argv[1]); '
            'import kernel_target; from pathlib import Path; '
            'kernel_target.check_object(Path(sys.argv[2]).read_bytes(), sys.argv[3])',
            str(ctx.tree / 'scripts'), str(blob_o), blob_c.name,
        ],
        env=env, check=True,
    )
    return blob_o


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-headers', nargs='+', required=False)
    parser.add_argument('--xnu-objects', nargs='+', required=False)
    parser.add_argument('--output-archive', required=True)
    parser.add_argument('--output-policies', required=True)
    args = parser.parse_args()
    if not args.xnu_headers and not args.xnu_objects:
        parser.error('one of --xnu-headers or --xnu-objects is required')

    ctx = make_ctx()
    for drv in ('AppleKeyStoreState', 'ArmCpu'):
        drv_dir = ctx.tree / 'drivers' / drv
        if drv_dir.exists() and not drv_dir.is_symlink() and drv_dir.is_dir():
            shutil.rmtree(drv_dir)
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    shengufs_origin = modules[('driver', 'ShengUfs')].path
    sync_private_copy(shengufs_origin, ctx.tree / 'drivers/ShengUfs')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-smmu-reuse.patch',
        'SmmuTakeover.h',
        'p.adopt',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-poison-diag.patch',
        'NativeUfs.cpp',
        'P:%s r=',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-avail-blocks.patch',
        'NativeUfs.cpp',
        'native_ufs_store_avail_blocks',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-readv-stats.patch',
        'NativeUfs.cpp',
        'gReadvBatches',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-readpipe8.patch',
        'RootCommands.h',
        'kReadPipe = 8',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-ufs4-zerocopy.patch',
        'NativeUfs.cpp',
        'native_ufs_store_read_desc',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ufs/NuwaUfsAsyncCore.h',
        ctx.tree / 'drivers/ShengUfs/NuwaUfsAsyncCore.h',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ufs/NuwaUfsTelemetryCore.h',
        ctx.tree / 'drivers/ShengUfs/NuwaUfsTelemetryCore.h',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ufs/NuwaUfsBenchCore.h',
        ctx.tree / 'drivers/ShengUfs/NuwaUfsBenchCore.h',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-async-queue.patch',
        'NativeUfs.cpp',
        'native_ufs_store_desc_async',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/ShengUfs',
        BOARD_ROOT / 'patches/components/ShengUfs-nuwa-telemetry-iacr.patch',
        'NativeUfs.cpp',
        'native_ufs_telemetry_text',
    )
    run_cmd(
        ['python3', str(BOARD_ROOT / 'scripts/apply_nuwa_ufs_defer_register.py'),
         str(ctx.tree / 'drivers/ShengUfs/NativeUfs.cpp')],
        cwd=ctx.tree,
        env=env,
        log_file=ctx.logs / 'bk-board-storage-defer-register.log',
    )
    sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-auto-init.patch',
        'NativeRamBlock.cpp',
        'kept foreign/non-blank store',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-readv8.patch',
        'NativeRamBlock.cpp',
        'kReadExtra = 7',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ramblock/NuwaDataDelta.h',
        ctx.tree / 'drivers/RamBlock/NuwaDataDelta.h',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ufs/NuwaUfsAsyncCore.h',
        ctx.tree / 'drivers/RamBlock/NuwaUfsAsyncCore.h',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-data-deltas.patch',
        'NativeRamBlock.cpp',
        'nuwa_data_deltas_blob',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-ufs4-zerocopy.patch',
        'NativeRamBlock.cpp',
        'native_ufs_store_read_desc',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-async-io.patch',
        'NativeRamBlock.cpp',
        'native_ufs_store_desc_async',
    )
    bss_script = ctx.tree / 'scripts/build-sheng-source-storage.py'
    if bss_script.is_symlink():
        raw_bss = bss_script.resolve().read_text(encoding='utf-8')
        bss_script.unlink()
        bss_script.write_text(raw_bss, encoding='utf-8')
    bss_txt = bss_script.read_text(encoding='utf-8')
    bss_new = bss_txt.replace(
        "int(os.environ.get('UNIXNU_IOS_VERSION', '0').split('.')[0]) < 26",
        "int(os.environ.get('UNIXNU_IOS_VERSION', '0').split('.')[0]) < 18",
    ).replace(
        "int(os.environ['UNIXNU_IOS_VERSION'].split('.')[0]) >= 27",
        "int(os.environ['UNIXNU_IOS_VERSION'].split('.')[0]) >= 18",
    ).replace(
        "headers.prepare(storage, '7edb88fbae296fb7c8ce2f64e115e116e566d51c', out / 'headers')",
        "headers.prepare(storage, os.environ.get('UNIXNU_IOSTORAGEFAMILY_COMMIT', '7edb88fbae296fb7c8ce2f64e115e116e566d51c'), out / 'headers')",
    )
    if bss_new != bss_txt:
        bss_script.write_text(bss_new, encoding='utf-8')
    run_cmd(
        ['python3', bss_script,
         '--policy-dir', 'scripts/policies/ios-18.6.2-22G100'],
        cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-storage.log',
    )
    storage_out = ctx.tree / 'build/sheng-source-storage'
    src_a = storage_out / 'libShengSourceStorage.a'
    src_pol = storage_out / 'root-policies.bin'
    if not src_a.is_file():
        raise RuntimeError(f'Expected board-storage output missing: {src_a}')
    blob_o = _compile_delta_blob(ctx, env, storage_out)
    llvm_ar = shutil.which('llvm-ar')
    if not llvm_ar:
        raise RuntimeError('llvm-ar not found on PATH')
    run_cmd([llvm_ar, 'rcsD', str(src_a), str(blob_o)], cwd=ctx.tree, env=env)
    catalog_output = ctx.tree / 'build/sheng-ufs/libShengUfs.a'
    catalog_output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src_a, catalog_output)
    for src, dst in ((src_a, Path(args.output_archive)), (src_pol, Path(args.output_policies))):
        if not src.is_file():
            raise RuntimeError(f'Expected board-storage output missing: {src}')
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
