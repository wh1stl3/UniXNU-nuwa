#!/usr/bin/env python3
"""Buildkit stage: xnu-objects."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import assemble_tree, build_env, make_ctx, run_cmd, sha256_file, ux_patches  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()

    ctx = make_ctx()
    modules = assemble_tree(ctx)
    env = build_env(ctx, modules)
    prep = ctx.tree / 'scripts/prepare-xnu-source.py'
    if prep.is_file() and not prep.is_symlink():
        ptxt = prep.read_text()
        ptxt2 = (ptxt
                 .replace('except (OSError, EOFError, http.client.IncompleteRead) as error:',
                          'except (OSError, EOFError, http.client.HTTPException) as error:')
                 .replace('for attempt in range(3):', 'for attempt in range(6):')
                 .replace('if attempt == 2:', 'if attempt == 5:')
                 .replace('max_workers=4', 'max_workers=1'))
        if ptxt2 != ptxt:
            prep.write_text(ptxt2)
    env['UNIXNU_PATCH_LIST'] = str(ux_patches.prepare(ctx, modules, env=env))
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-bootprogress-build-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-xnu-bootprogress-patch.log')

    obj_dir = ctx.tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    record = obj_dir / 'osfmk/DEVELOPMENT/startup.o.json'
    framework = ctx.tree / '.cache/fakeroot/System/Library/Frameworks/Kernel.framework/Versions/A'
    script = ctx.tree / 'scripts/build-xnu-4k-baseline.sh'

    bootstrap_env = {**env, 'XNU_BOOT_PROGRESS': '0', 'XNU_BOOTSTRAP': '1'}
    try:
        run_cmd(['bash', script], cwd=ctx.tree, env=bootstrap_env, log_file=ctx.logs / 'bk-xnu-bootstrap.log')
    except RuntimeError:
        headers_ok = any((framework / d / 'kern/clock.h').is_file() for d in ('Headers', 'PrivateHeaders'))
        if not record.is_file() or not (obj_dir / 'link.filelist').is_file() or not headers_ok:
            raise

    if (ctx.tree / 'refer/IOStorageFamily').is_dir():
        run_cmd(['python3', ctx.tree / 'scripts/prepare-storage-headers.py'],
                cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-storage-headers.log')

    key_files = {
        'startup_o_json': obj_dir / 'osfmk/DEVELOPMENT/startup.o.json',
        'iokit_cpo_json': obj_dir / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json',
        'kern_exec_o_json': obj_dir / 'bsd/DEVELOPMENT/kern_exec.o.json',
        'link_filelist': obj_dir / 'link.filelist',
        'patch_list': Path(env['UNIXNU_PATCH_LIST']),
    }
    manifest = {
        'tree': str(ctx.tree),
        'obj_dir': str(obj_dir),
        'digests': {k: sha256_file(p) for k, p in key_files.items() if p.is_file()},
    }
    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
