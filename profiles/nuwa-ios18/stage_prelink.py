#!/usr/bin/env python3
"""Buildkit stage: prelink."""
import argparse
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, assemble_tree, build_env, make_ctx, run_cmd,
    sha256_file, sync_private_copy, ux_kernel,
)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', nargs='+', required=True)
    parser.add_argument('--upstream-archives', nargs='+', required=True)
    parser.add_argument('--kernelcache', required=True)
    parser.add_argument('--fileset-reference', required=True)
    parser.add_argument('--output-kernel', required=True)
    parser.add_argument('--output-json', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)

    sync_private_copy(UPSTREAM_ROOT / 'kits/XnuPrelink', ctx.tree / 'kits/XnuPrelink')
    sym_22g = BOARD_ROOT / 'scripts/fileset-22G100-d64ap-symbols.json'
    if sym_22g.is_file():
        shutil.copy2(sym_22g, ctx.tree / 'kits/XnuPrelink/fixtures' / sym_22g.name)
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-prelink-layout-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-prelink-patch.log')

    # Defer oversized native __TEXT_EXEC/__KLD/__LAST to a dedicated RX root segment (__NATIVE_EXEC)
    # when the vacated __DATA prefix is smaller than native code (iOS 18.6.2 22G100 non-LTO kernel).
    fl_path = ctx.tree / 'kits/XnuPrelink/fileset_layout.py'
    fl_txt = fl_path.read_text(encoding='utf-8')
    old_raise = (
        "            if code_end > moved:\n"
        "                raise ValueError(\n"
        "                    f'Native code would collide with collection data: '\n"
        "                    f'code_end={code_end:#x} > data_va={data_root[\"va\"]:#x} '\n"
        "                    f'(excess={code_end - data_root[\"va\"]:#x})'\n"
        "                )\n"
        "            delta = moved - data_root['va']\n"
        "            if moved < data_root['va'] or delta > data_root['filesize']:\n"
        "                raise ValueError(\n"
        "                    f'Cannot shift __DATA root past native code: '\n"
        "                    f'moved={moved:#x}, data_va={data_root[\"va\"]:#x}, '\n"
        "                    f'delta={delta:#x}, filesize={data_root[\"filesize\"]:#x}'\n"
        "                )\n"
        "            data_root['va'] += delta\n"
        "            data_root['fileoff'] += delta\n"
        "            data_root['size'] -= delta\n"
        "            data_root['filesize'] -= delta"
    )
    new_defer = (
        "            if code_end > moved:\n"
        "                exec_deferred = True\n"
        "                code_end = align(end_kept)\n"
        "            else:\n"
        "                delta = moved - data_root['va']\n"
        "                if moved < data_root['va'] or delta > data_root['filesize']:\n"
        "                    raise ValueError(\n"
        "                        f'Cannot shift __DATA root past native code: '\n"
        "                        f'moved={moved:#x}, data_va={data_root[\"va\"]:#x}, '\n"
        "                        f'delta={delta:#x}, filesize={data_root[\"filesize\"]:#x}'\n"
        "                    )\n"
        "                data_root['va'] += delta\n"
        "                data_root['fileoff'] += delta\n"
        "                data_root['size'] -= delta\n"
        "                data_root['filesize'] -= delta"
    )
    if old_raise in fl_txt:
        fl_txt = fl_txt.replace(old_raise, new_defer, 1)
    old_const = (
        "        const = self.roots['__DATA_CONST']\n"
        "        self.reserve('__DATA_CONST', const['va'])\n"
        "        self.reserve('__LASTDATA_CONST', align(self.end('__DATA_CONST')))"
    )
    new_const = (
        "        exec_deferred = False\n"
        "        dconst_deferred = False\n"
        "        const = self.roots['__DATA_CONST']\n"
        "        dc_size = align(self.segment('__DATA_CONST')['size']) + align(self.segment('__LASTDATA_CONST')['size'])\n"
        "        if any(const['va'] < e and b < const['va'] + dc_size for b, e in self.occupied):\n"
        "            dconst_deferred = True\n"
        "        else:\n"
        "            self.reserve('__DATA_CONST', const['va'])\n"
        "            self.reserve('__LASTDATA_CONST', align(self.end('__DATA_CONST')))"
    )
    if old_const in fl_txt:
        fl_txt = fl_txt.replace(old_const, new_const, 1)
    old_after_data = (
        "        if data_deferred:\n"
        "            segment = self.segment('__DATA')\n"
        "            address = self.allocate(segment['size'])\n"
        "            self.reserve('__DATA', address)\n"
        "            self.roots['__NATIVE_DATA'] = dict(segment, name='__NATIVE_DATA', va=address,\n"
        "                                               fileoff=address - cache.base, filesize=segment['size'])"
    )
    new_after_data = (
        old_after_data + "\n"
        "        if dconst_deferred:\n"
        "            dc_size = align(self.segment('__DATA_CONST')['size']) + align(self.segment('__LASTDATA_CONST')['size'])\n"
        "            dc_va = self.allocate(dc_size)\n"
        "            self.reserve('__DATA_CONST', dc_va)\n"
        "            self.reserve('__LASTDATA_CONST', align(self.end('__DATA_CONST')))\n"
        "            self.roots['__NATIVE_DCONST'] = dict(const, name='__NATIVE_DCONST', va=dc_va,\n"
        "                                                 fileoff=dc_va - cache.base, size=dc_size, filesize=dc_size)\n"
        "        if exec_deferred:\n"
        "            exec_size = align(self.segment('__TEXT_EXEC')['size']) + align(self.segment('__KLD')['size'])\n"
        "            exec_va = self.allocate(exec_size)\n"
        "            self.placements['__TEXT_EXEC'] = exec_va\n"
        "            self.placements['__KLD'] = align(exec_va + self.segment('__TEXT_EXEC')['size'])\n"
        "            self.placements['__LAST'] = self.placements['__KLD'] + self.segment('__KLD')['size']\n"
        "            self.roots['__NATIVE_EXEC'] = dict(code, name='__NATIVE_EXEC', va=exec_va,\n"
        "                                               fileoff=exec_va - cache.base, size=exec_size, filesize=exec_size)"
    )
    if old_after_data in fl_txt:
        fl_txt = fl_txt.replace(old_after_data, new_after_data, 1)
    old_dconst_chk = "        if self.end('__LASTDATA_CONST') > min(b for b, e in self.occupied"
    new_dconst_chk = "        if '__NATIVE_DCONST' not in self.roots and self.end('__LASTDATA_CONST') > min(b for b, e in self.occupied"
    if old_dconst_chk in fl_txt:
        fl_txt = fl_txt.replace(old_dconst_chk, new_dconst_chk, 1)
    fl_path.write_text(fl_txt, encoding='utf-8')
    fs_path = ctx.tree / 'kits/XnuPrelink/fileset_segmented.py'
    fs_txt = fs_path.read_text(encoding='utf-8')
    old_src = "source = self.layout.segment('__DATA' if name == '__NATIVE_DATA' else name)"
    new_src = "source = self.layout.segment({'__NATIVE_DATA': '__DATA', '__NATIVE_EXEC': '__TEXT_EXEC', '__NATIVE_DCONST': '__DATA_CONST'}.get(name, name))"
    if old_src in fs_txt:
        fs_path.write_text(fs_txt.replace(old_src, new_src, 1), encoding='utf-8')

    native_kernel = Path(args.kernel[0]).resolve()
    kernelcache = Path(args.kernelcache).resolve()
    spec = ctx.board['kernel']['prelink']
    wanted_kc = spec.get('kernelcache_sha256')
    if wanted_kc and sha256_file(kernelcache) != wanted_kc:
        raise RuntimeError(f'kernelcache sha256 mismatch: expected {wanted_kc}')

    out_macho = Path(args.output_kernel).resolve()
    out_json = Path(args.output_json).resolve()
    out_macho.parent.mkdir(parents=True, exist_ok=True)

    cmd = [
        'python3', str(ctx.tree / spec['tool']),
        '--kernel', str(native_kernel),
        '--prelinked', str(kernelcache),
        f'--slide={spec.get("slide", "0")}',
    ]
    for root_kext in spec.get('roots', []):
        cmd += ['--root', root_kext]
    if spec.get('early_security_init'):
        cmd += ['--early-security-init', spec['early_security_init']]
    extra_args = []
    raw_extra = list(spec.get('extra_args', []))
    idx = 0
    while idx < len(raw_extra):
        if raw_extra[idx] == '--fileset-reference' and idx + 1 < len(raw_extra):
            idx += 2
            continue
        extra_args.append(raw_extra[idx])
        idx += 1
    if args.fileset_reference:
        extra_args += ['--fileset-reference', str(Path(args.fileset_reference).resolve())]
    if not any(a == '--page-size' or str(a).startswith('--page-size=') for a in extra_args):
        extra_args += ['--page-size', '16384']
    cmd += extra_args + ['--output', str(out_macho)]

    run_cmd(cmd, cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-prelink.log')
    if not out_macho.is_file() or not out_json.is_file():
        raise RuntimeError('prelink did not produce kernel.macho and kernel.json')

    record = json.loads(out_json.read_text(encoding='utf-8'))
    if not record.get('mapping_complete'):
        raise RuntimeError('prelink mapping_complete is not true')
    missing = record.get('missing', {})
    if missing:
        raise RuntimeError(f'prelink has unresolved references: {missing}')
    stubbed = record.get('stubbed', {})
    stub_targets = {t for targets in stubbed.values() for t in targets}
    if len(stub_targets) > 4 or set(stubbed.keys()) - {'com.apple.security.Image4'}:
        raise RuntimeError(f'unexpected prelink stubs: {stubbed}')
    policy = json.loads((ctx.tree / spec['regression_policy']).read_text(encoding='utf-8'))
    ux_kernel.check_prelink_regressions(record, policy)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
