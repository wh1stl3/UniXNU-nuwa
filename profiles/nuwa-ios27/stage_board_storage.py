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

_DELTA_BIN_REL = Path('.cache/data-deltas-24A446.bin')
_DELTA_BIN_SHA256 = '9b3d4bec63d35a5faf40d2923ad9bc97e0392408c883e0c771cdf295a6a61cb1'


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
    parser.add_argument('--xnu-objects', nargs='+', required=True)
    parser.add_argument('--output-archive', required=True)
    parser.add_argument('--output-policies', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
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
    sync_private_copy(UPSTREAM_ROOT / 'drivers/RamBlock', ctx.tree / 'drivers/RamBlock')
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-auto-init.patch',
        'NativeRamBlock.cpp',
        'persistent store initialised for this seed',
    )
    shutil.copy2(
        BOARD_ROOT / 'package/nuwa-ramblock/NuwaDataDelta.h',
        ctx.tree / 'drivers/RamBlock/NuwaDataDelta.h',
    )
    apply_patch_in_private_dir(
        ctx.tree / 'drivers/RamBlock',
        BOARD_ROOT / 'patches/components/RamBlock-nuwa-data-deltas.patch',
        'NativeRamBlock.cpp',
        'nuwa_data_deltas_blob',
    )
    run_cmd(
        ['python3', ctx.tree / 'scripts/build-sheng-source-storage.py',
         '--policy-dir', 'scripts/policies/ios-27.0.1-24A446'],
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
    run_cmd([llvm_ar, 'rcs', str(src_a), str(blob_o)], cwd=ctx.tree, env=env)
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
