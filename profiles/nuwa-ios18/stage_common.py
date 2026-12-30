#!/usr/bin/env python3
"""Shared build-tree assembly helpers for nuwa ios-27.0.1-24A446 buildkit stages.

Keep board-specific patch lists and per-stage logic in stage_*.py so changing
one stage never invalidates unrelated buildkit cache nodes (especially xnu-objects).
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import types

BOARD_ROOT = Path(__file__).resolve().parents[2]
NUWA_ROOT = BOARD_ROOT.parent
UPSTREAM_ROOT = (NUWA_ROOT.parent / 'UniXNU-upstream').resolve()
XNU_SRC = (NUWA_ROOT / 'offline-sources' / 'xnu-11417.140.69').resolve()
SM8550_SRC = (NUWA_ROOT / 'UniXNU-sm8550-common').resolve()
UEFI_SRC = Path(os.environ.get('UNIXNU_UEFI', str(NUWA_ROOT / 'uefi-nuwa'))).resolve()
FEEDS_DIR = (UPSTREAM_ROOT / 'out' / 'feeds').resolve()
BK_UNIXNU_OUT = Path(os.environ.get('NUWA_BK_OUT', '/root/nuwa-ios18-bk/unixnu-out')).resolve()
LOCAL_OS_PROFILE = (Path(__file__).resolve().parent / 'os-profile').resolve()

sys.path.insert(0, str(UPSTREAM_ROOT / 'scripts'))
from unixnu import components, feeds, kernel as ux_kernel, patches as ux_patches, profiles as ux_profiles  # noqa: E402,F401
from unixnu import tree as ux_tree  # noqa: E402
from unixnu.config import Context, load_toml, parse_config  # noqa: E402
from unixnu.profiles import resolve_path as resolve_profile_path  # noqa: E402
from unixnu.util import sha256_file  # noqa: E402,F401

# Allow private board-local os-profile (ios-18.6.2-22G100) without modifying read-only UniXNU-upstream.
_orig_profiles_load = ux_profiles.load
def _nuwa_ios18_profiles_load(ctx, allow_fetch=False):
    board = ctx.raw_board.get('board', {})
    os_name = board.get('os_profile')
    if os_name != 'ios-18.6.2-22G100' or not (LOCAL_OS_PROFILE / 'profile.toml').is_file():
        return _orig_profiles_load(ctx, allow_fetch)
    ctx.soc = feeds.resolve_soc(ctx, board.get('soc_source'), allow_fetch)
    os_root = LOCAL_OS_PROFILE
    arch_name = load_toml(os_root / 'profile.toml').get('os', {}).get('arch', 'arm64e')
    ctx.profile_roots = {'arch': ctx.root / 'profiles/arch' / arch_name, 'soc': ctx.soc.path,
                         'os': os_root, 'device': ctx.device}
    ctx.profile_files = [ctx.profile_roots['arch'] / 'profile.toml', ctx.soc.path / 'soc.toml',
                         ctx.profile_roots['os'] / 'profile.toml', ctx.device / 'board.toml']
    result = {}
    for p in ctx.profile_files:
        result = ux_profiles.merge(result, load_toml(p))
    overrides = result.pop('os_overrides', {})
    chosen = dict(overrides.get(os_name, {}))
    removed = chosen.pop('remove', [])
    result = ux_profiles.merge(result, chosen)
    for dotted in removed:
        *parents, leaf = dotted.split('.')
        node = result
        for key in parents:
            node = node.get(key, {})
        node.pop(leaf, None)
    result.setdefault('board', {})['os_profile'] = os_name
    return result
ux_profiles.load = _nuwa_ios18_profiles_load


def _local_feed_modules() -> list[str]:
    mapping = [
        ('refer', 'xnu', XNU_SRC),
        ('soc', 'sm8550', SM8550_SRC),
    ]
    prefixes = {
        ('refer', 'AvailabilityVersions'): 'AvailabilityVersions-*',
        ('refer', 'IOHIDFamily'): 'IOHIDFamily-*',
        ('refer', 'IOStorageFamily'): 'IOStorageFamily-*',
        ('refer', 'corecrypto-2023'): 'corecrypto-2023-*',
        ('refer', 'libdispatch'): 'libdispatch-*',
        ('refer', 'libplatform'): 'libplatform-*',
        ('refer', 'libpthread'): 'libpthread-*',
        ('refer', 'edk2'): 'mu_basecore-*',
        ('driver', 'ShengUfs'): 'ShengUfs-*',
        ('driver', 'Ath12kWifi'): 'Ath12kWifi-*',
    }
    ios18_refer = (NUWA_ROOT / 'offline-sources' / 'ios18-refer').resolve()
    for (kind, name), pattern in prefixes.items():
        pinned = ios18_refer / name
        if pinned.is_dir():
            mapping.append((kind, name, pinned))
            continue
        if FEEDS_DIR.is_dir():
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
        local=None,
        local_driver=None,
        local_kit=None,
        local_patch=None,
        local_script=None,
        local_package=None,
        local_refer=None,
        local_soc=None,
        local_module=_local_feed_modules(),
        uefi=str(UEFI_SRC),
        clang_bin=None,
        edk2=None,
        kernel_sdk=None,
        kernel_tools=None,
        kernelcache=None,
        skip_prelink=False,
        skip_preflight=False,
        kernel=None,
        kernel_arg=[],
        boot_menu_theme=None,
        trust_cache=None,
        owner_trust_cache=None,
        skip_setup=False,
        data_ramdisk=None,
        init_data=False,
        gpu_addon=None,
        gpu_backend=None,
        unique_chip_id=None,
        ipsw=None,
        dry_run=False,
        object=[],
        target='RELEASE',
    )
    ctx = Context(args)
    defconfig_name = ctx.board.get('kernel', {}).get('defconfig', 'nuwa_ios27_defconfig')
    source = ctx.device / 'configs' / defconfig_name
    inputs = [resolve_profile_path(ctx, entry) for entry in ctx.board.get('kernel', {}).get('config_fragments', [])]
    inputs.append(source)
    chunks = []
    for path in inputs:
        contents = path.read_text(encoding='utf-8')
        parse_config(contents)
        chunks.append(contents.rstrip() + '\n')
    merged = '\n'.join(chunks)
    ctx.work.mkdir(parents=True, exist_ok=True)
    ctx.logs.mkdir(parents=True, exist_ok=True)
    if not ctx.config_path.is_file() or ctx.config_path.read_text(encoding='utf-8') != merged:
        ctx.config_path.write_text(merged, encoding='utf-8')
    ctx.remember_config(defconfig_name)
    return ctx


def _isolate_private_copy(target: Path) -> None:
    """Replace a symlinked directory in the build tree with an isolated copy (no .git)."""
    if target.is_symlink():
        origin = target.resolve()
        staging = target.with_name(f'.{target.name}.private-copy')
        if staging.exists() or staging.is_symlink():
            shutil.rmtree(staging) if staging.is_dir() and not staging.is_symlink() else staging.unlink()
        shutil.copytree(origin, staging, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))
        target.unlink()
        staging.rename(target)


def sync_private_copy(origin: Path, target: Path) -> None:
    """Refresh an isolated copy of origin at target without touching origin or copying .git."""
    if target.is_symlink():
        target.unlink()
    elif target.exists():
        shutil.rmtree(target)
    shutil.copytree(origin.resolve(), target, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))


def apply_patch_in_private_dir(target: Path, patch_file: Path, marker_rel: str, marker_text: str) -> None:
    if target.is_symlink():
        raise RuntimeError(f'Refusing to patch symlink: {target}')
    if (target / '.git').exists():
        raise RuntimeError(f'Refusing to patch git checkout in place: {target}')
    env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(target.parent.resolve()))
    rev = subprocess.run(['git', 'apply', '--reverse', '--check', str(patch_file.resolve())],
                         cwd=str(target), env=env, capture_output=True)
    if rev.returncode != 0:
        subprocess.run(['git', 'apply', '--check', str(patch_file.resolve())],
                       cwd=str(target), env=env, check=True)
        subprocess.run(['git', 'apply', str(patch_file.resolve())],
                       cwd=str(target), env=env, check=True)
    subprocess.run(['git', 'apply', '--reverse', '--check', str(patch_file.resolve())],
                   cwd=str(target), env=env, check=True)
    if marker_text not in (target / marker_rel).read_text(encoding='utf-8'):
        raise RuntimeError(f'Expected marker {marker_text!r} missing in {target / marker_rel}')


def assemble_tree(ctx):
    modules = feeds.resolve(ctx)
    ctx.modules = modules
    for rel in ('drivers/ShengUfs', 'drivers/RamBlock', 'drivers/Adreno740', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        p = ctx.tree / rel
        if p.exists() and not p.is_symlink() and p.is_dir():
            shutil.rmtree(p)
    ux_tree.assemble(ctx, modules)
    for rel in ('drivers/ShengUfs', 'drivers/RamBlock', 'drivers/Adreno740', 'drivers/GopFramebuffer', 'drivers/ShengHidInput', 'kits/XnuPrelink'):
        _isolate_private_copy(ctx.tree / rel)
    mirror = BK_UNIXNU_OUT.parent / 'offline-downloads'
    if mirror.is_dir():
        for rel in ('linux/Libc', 'linux/llvm-project', 'adreno-source', 'linux-dts', 'sources'):
            src = mirror / rel
            dst = ctx.tree / '.cache' / rel
            if src.is_dir() and not dst.exists():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copytree(src, dst, symlinks=True)
    return modules


def build_env(ctx, modules):
    home = Path(os.environ.get('HOME', '/tmp'))
    gitconfig = home / '.gitconfig'
    if not gitconfig.is_file() or 'directory = *' not in gitconfig.read_text(encoding='utf-8', errors='replace'):
        home.mkdir(parents=True, exist_ok=True)
        gitconfig.write_text('[safe]\n\tdirectory = *\n', encoding='utf-8')
    env = dict(os.environ)
    env['ZERO_AR_DATE'] = '1'
    env['UNIXNU_DEVICE'] = str(ctx.device)
    env['UNIXNU_UEFI'] = str(UEFI_SRC)
    env.update(ux_kernel.linux_env(ctx))
    env.update(ux_kernel.xnu_env(ctx))
    env.update(ux_kernel.version_env(modules, ctx))
    os_profile = ctx.profile_roots['os'] / 'profile.toml'
    if os_profile.is_file():
        import tomllib
        doc = tomllib.loads(os_profile.read_text(encoding='utf-8'))
        name_map = {
            'libplatform': 'LIBPLATFORM',
            'libdispatch': 'LIBDISPATCH',
            'AvailabilityVersions': 'AVAILABILITYVERSIONS',
            'libpthread': 'LIBPTHREAD',
            'IOStorageFamily': 'IOSTORAGEFAMILY',
        }
        for src in doc.get('source', []):
            prefix = name_map.get(src.get('name'))
            if not prefix:
                continue
            if src.get('ref'):
                env.setdefault(f'UNIXNU_{prefix}_TAG', src['ref'])
            if src.get('commit'):
                env.setdefault(f'UNIXNU_{prefix}_COMMIT', src['commit'])
    env['JOBS'] = str(ctx.jobs)
    generated = ctx.tree / 'build/generated'
    generated.mkdir(parents=True, exist_ok=True)
    env['UNIXNU_GENERATED_DIR'] = str(generated)
    env['PATH'] = ux_kernel.toolchain_path(env.get('PATH'))
    ccache_bin = env.get('BK_OBJECT_CACHE_WRAPPER', '').strip()
    ccache_dir = env.get('CCACHE_DIR', '').strip()
    real_cross_clang = env.get('CROSS_CLANG', '').strip()
    if ccache_bin and ccache_dir and real_cross_clang and Path(ccache_bin).is_file():
        env['CCACHE_BASEDIR'] = '/'
        env['CCACHE_NOHASHDIR'] = '1'
        env['CCACHE_COMPILERCHECK'] = 'content'
        env['CCACHE_SLOPPINESS'] = 'locale,time_macros'
        wrap_dir = ctx.work / '.nuwa-ccache-bin'
        wrap_dir.mkdir(parents=True, exist_ok=True)
        wrap_path = wrap_dir / 'cross-clang'
        wrap_body = (
            '#!/bin/sh\n'
            f'exec {shlex.quote(ccache_bin)} {shlex.quote(real_cross_clang)} "$@"\n'
        )
        if not wrap_path.is_file() or wrap_path.read_text(encoding='utf-8') != wrap_body:
            wrap_path.write_text(wrap_body, encoding='utf-8')
            wrap_path.chmod(0o755)
        env['CROSS_CLANG'] = str(wrap_path)
    return env


def run_cmd(cmd, cwd, env, log_file=None):
    if log_file is not None:
        Path(log_file).parent.mkdir(parents=True, exist_ok=True)
        with open(log_file, 'wb') as stream:
            done = subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env,
                                  stdout=stream, stderr=subprocess.STDOUT)
        if done.returncode != 0:
            tail = Path(log_file).read_text(errors='replace')[-6000:]
            raise RuntimeError(f'Command failed ({done.returncode}): {cmd}\n{tail}')
        return
    subprocess.run([str(x) for x in cmd], cwd=str(cwd), env=env, check=True)


def run_archive_entry(ctx, modules, env, kind, entry, label):
    if kind == 'component':
        spec = entry
        module = modules[(spec['kind'], spec['id'])]
        replacements = {'tree': str(ctx.tree), 'component': str(module.path), 'out': str(ctx.work)}
        parts = [part.format(**replacements) for part in spec['build']]
    else:
        parts = shlex.split(entry)
    executable = Path(parts[0])
    if executable.suffix in ('.py', '.sh'):
        script = executable if executable.is_absolute() else ctx.tree / 'scripts' / executable
        if not script.is_file():
            raise RuntimeError(f'{label}: build script missing: {script}')
        parts = ['python3' if executable.suffix == '.py' else 'bash', str(script), *parts[1:]]
    run_cmd(parts, cwd=ctx.tree, env=env, log_file=ctx.logs / f'{label}.log')
    components.sync_outputs(ctx, modules)
