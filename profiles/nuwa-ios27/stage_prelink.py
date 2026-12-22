#!/usr/bin/env python3
"""Buildkit stage: prelink."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    UPSTREAM_ROOT, assemble_tree, build_env, make_ctx, run_cmd,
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
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-prelink-layout-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-prelink-patch.log')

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
