#!/usr/bin/env python3
"""Buildkit stage: xnu-objects."""
import argparse
import json
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import assemble_tree, build_env, make_ctx, run_cmd, sha256_file, ux_patches  # noqa: E402


def _snapshot_tree_mtimes(root: Path) -> dict[str, tuple[int, int, int, str]]:
    snap: dict[str, tuple[int, int, int, str]] = {}
    if not root.is_dir():
        return snap
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d != '.git']
        for name in filenames:
            p = Path(dirpath) / name
            if p.is_symlink() or not p.is_file():
                continue
            try:
                st = p.stat()
            except OSError:
                continue
            if st.st_size > 8 * 1024 * 1024:
                continue
            rel = str(p.relative_to(root))
            snap[rel] = (st.st_size, st.st_atime_ns, st.st_mtime_ns, '')
    return snap


def _restore_unchanged_postpatch_mtimes(work: Path, inc_ws: Path | None) -> int:
    """Restore previous (atime_ns, mtime_ns) for post-patch files whose bytes match
    the previous manifest stored in BK_INCREMENTAL_WORKSPACE, so make skips unchanged .c files."""
    if inc_ws is None:
        return 0
    inc_ws.mkdir(parents=True, exist_ok=True)
    manifest_path = inc_ws / 'xnu-postpatch-mtimes.json'
    prev: dict[str, list] = {}
    if manifest_path.is_file():
        try:
            loaded = json.loads(manifest_path.read_text(encoding='utf-8'))
            if isinstance(loaded, dict):
                prev = loaded
        except (OSError, ValueError):
            prev = {}
    cur: dict[str, list] = {}
    restored = 0
    for dirpath, dirnames, filenames in os.walk(work):
        dirnames[:] = [d for d in dirnames if d != '.git']
        for name in filenames:
            if not name.endswith(('.c', '.cpp', '.cc', '.h', '.hpp', '.s', '.S', '.defs', '.mig', '.mk')):
                continue
            p = Path(dirpath) / name
            if p.is_symlink() or not p.is_file():
                continue
            try:
                st = p.stat()
                digest = sha256_file(p)
            except OSError:
                continue
            rel = str(p.relative_to(work))
            entry = prev.get(rel)
            atime_ns, mtime_ns = st.st_atime_ns, st.st_mtime_ns
            if (isinstance(entry, list) and len(entry) == 4
                    and entry[0] == st.st_size and entry[1] == digest):
                old_atime, old_mtime = int(entry[2]), int(entry[3])
                if (atime_ns, mtime_ns) != (old_atime, old_mtime):
                    try:
                        os.utime(p, ns=(old_atime, old_mtime))
                        atime_ns, mtime_ns = old_atime, old_mtime
                        restored += 1
                    except OSError:
                        pass
            cur[rel] = [st.st_size, digest, atime_ns, mtime_ns]
    tmp = manifest_path.with_suffix('.json.tmp')
    tmp.write_text(json.dumps(cur, sort_keys=True) + '\n', encoding='utf-8')
    tmp.replace(manifest_path)
    return restored


def _sync_dir_files(src: Path, dst: Path, only_missing: bool = False) -> int:
    if not src.is_dir():
        return 0
    copied = 0
    for dirpath, _, filenames in os.walk(src):
        rel_dir = Path(dirpath).relative_to(src)
        target_dir = dst / rel_dir
        target_dir.mkdir(parents=True, exist_ok=True)
        for name in filenames:
            sp = Path(dirpath) / name
            if sp.is_symlink() or not sp.is_file():
                continue
            dp = target_dir / name
            if only_missing and dp.exists():
                continue
            try:
                if dp.is_file() and dp.stat().st_size == sp.stat().st_size:
                    continue
                shutil.copy2(sp, dp)
                copied += 1
            except OSError:
                pass
    return copied


def _restore_cached_xnu_headers(tree: Path, inc_ws: Path | None) -> int:
    if inc_ws is None:
        return 0
    cache_root = inc_ws / 'xnu-restored-headers-cache'
    if not cache_root.is_dir():
        return 0
    n = 0
    n += _sync_dir_files(cache_root / 'sources', tree / '.cache/sources', only_missing=True)
    n += _sync_dir_files(cache_root / 'DriverKit', tree / '.cache/xnu-work/iokit/DriverKit', only_missing=True)
    n += _sync_dir_files(cache_root / 'TrustCache', tree / '.cache/xnu-work/EXTERNAL_HEADERS/TrustCache', only_missing=True)
    return n


def _save_cached_xnu_headers(tree: Path, inc_ws: Path | None) -> int:
    if inc_ws is None:
        return 0
    cache_root = inc_ws / 'xnu-restored-headers-cache'
    n = 0
    n += _sync_dir_files(tree / '.cache/sources', cache_root / 'sources')
    n += _sync_dir_files(tree / '.cache/xnu-work/iokit/DriverKit', cache_root / 'DriverKit')
    n += _sync_dir_files(tree / '.cache/xnu-work/EXTERNAL_HEADERS/TrustCache', cache_root / 'TrustCache')
    return n


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()

    inc_ws_raw = os.environ.get('BK_INCREMENTAL_WORKSPACE', '').strip()
    inc_ws = Path(inc_ws_raw) if inc_ws_raw else None
    if inc_ws is not None:
        inc_ws.mkdir(parents=True, exist_ok=True)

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
                 .replace('max_workers=4', 'max_workers=8'))
        if inc_ws is not None and (inc_ws / 'xnu-restored-headers-cache').is_dir():
            local_cache = str(inc_ws / 'xnu-restored-headers-cache')
            ptxt2 = ptxt2.replace(
                "    data = fetch(entry['download_url'])\n",
                f"    _lc = Path({local_cache!r}) / ('TrustCache' if destination.name == 'TrustCache' else 'DriverKit') / name\n"
                "    if _lc.is_file():\n"
                "        data = _lc.read_bytes()\n"
                "    else:\n"
                "        data = fetch(entry['download_url'])\n",
            )
        if ptxt2 != ptxt:
            prep.write_text(ptxt2)
    _restore_cached_xnu_headers(ctx.tree, inc_ws)
    env['UNIXNU_PATCH_LIST'] = str(ux_patches.prepare(ctx, modules, env=env))
    _save_cached_xnu_headers(ctx.tree, inc_ws)
    run_cmd(['python3', ctx.tree / 'scripts/apply-nuwa-bootprogress-build-patch.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-xnu-bootprogress-patch.log')
    restored = _restore_unchanged_postpatch_mtimes(ctx.tree / '.cache/xnu-work', inc_ws)
    if inc_ws is not None:
        (inc_ws / 'last-restore-count.txt').write_text(f'{restored}\n', encoding='utf-8')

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
