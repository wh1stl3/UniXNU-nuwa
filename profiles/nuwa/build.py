#!/usr/bin/env python3
"""Build the nuwa package using buildkit with shared cache and automatic work cleanup.

Builds depend only on `.bk-cache`, `.bk-work`, source trees, and declared external inputs.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


DEVICE = Path(__file__).resolve().parents[2]
WORKSPACE = DEVICE.parent
BUILDKIT = WORKSPACE.parent / "buildkit"
PROFILE = DEVICE / "profiles/nuwa/profile.json"
ENVIRONMENT = DEVICE / "profiles/nuwa/environment.json"
DEFAULT_CACHE_ROOT = DEVICE / ".bk-cache"
DEFAULT_WORK_ROOT = DEVICE / ".bk-work"
DEFAULT_OUTPUT = DEVICE / "out/latest"
SLOW_FS_TYPES = frozenset({"9p", "v9fs", "drvfs"})


def fstype_for_path(path, mounts_path="/proc/mounts"):
    mounts = Path(mounts_path)
    if not mounts.is_file():
        return None
    target = str(Path(path).resolve())
    best_len = -1
    best_fs = None
    for line in mounts.read_text(encoding="utf-8", errors="ignore").splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        mnt = parts[1].replace("\\040", " ")
        fs = parts[2]
        if target == mnt or (mnt == "/" and target.startswith("/")) or target.startswith(mnt.rstrip("/") + "/"):
            if len(mnt) > best_len:
                best_len = len(mnt)
                best_fs = fs
    return best_fs


def check_fast_fs(label, path):
    fs = fstype_for_path(path)
    if fs in SLOW_FS_TYPES:
        raise SystemExit(
            f"ERROR: {label} ({path}) is on slow filesystem '{fs}' (NTFS/9P), not ext4.\n"
            f"Use the WSL ext4 bind-mount: --cache-root {DEFAULT_CACHE_ROOT} --work-root {DEFAULT_WORK_ROOT}\n"
            f"(or pass --allow-9p to override)."
        )


def list_build_dirs(work_root):
    if not work_root.is_dir():
        return set()
    return {
        entry.name
        for entry in work_root.iterdir()
        if entry.is_dir() and not entry.is_symlink() and entry.name.startswith("build-")
    }


def cleanup_new_build_dirs(work_root, existing):
    if not work_root.is_dir():
        return
    resolved_root = work_root.resolve()
    for entry in work_root.iterdir():
        if (
            entry.is_dir()
            and not entry.is_symlink()
            and entry.name.startswith("build-")
            and entry.name not in existing
            and entry.parent.resolve() == resolved_root
        ):
            shutil.rmtree(entry)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--to",
        choices=("headers", "xnu-objects", "archives", "kernel-link", "prelink", "adt", "firmware", "payload", "vendor-boot"),
        default="vendor-boot",
    )
    parser.add_argument("--cache", choices=("on", "off"), default="on")
    parser.add_argument("--environment", type=Path, default=ENVIRONMENT)
    parser.add_argument("--work-root", type=Path, default=DEFAULT_WORK_ROOT)
    parser.add_argument("--cache-root", type=Path, default=DEFAULT_CACHE_ROOT)
    parser.add_argument("--out", "--output", dest="output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--keep-work", action="store_true")
    parser.add_argument("--why-rebuild", action="store_true")
    parser.add_argument("--allow-9p", action="store_true")
    args = parser.parse_args()

    out_dir = args.output.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    work_root = args.work_root.resolve()
    work_root.mkdir(parents=True, exist_ok=True)
    cache_root = args.cache_root.resolve()
    cache_root.mkdir(parents=True, exist_ok=True)
    if not args.allow_9p:
        check_fast_fs("--cache-root", cache_root)
        check_fast_fs("--work-root", work_root)

    env = dict(os.environ)
    existing_pp = env.get("PYTHONPATH", "")
    env["PYTHONPATH"] = f"{BUILDKIT}:{existing_pp}" if existing_pp else str(BUILDKIT)

    command = [
        sys.executable, "-B", "-m", "bk", "build",
        "--profile", str(PROFILE.resolve()),
        "--environment", str(args.environment.resolve()),
        "--to", args.to,
        "--cache", args.cache,
        "--work-root", str(work_root),
        "--cache-root", str(cache_root),
    ]
    if args.json:
        command.append("--json")
    if args.why_rebuild:
        command.append("--why-rebuild")

    existing_build_dirs = list_build_dirs(work_root)
    returncode = subprocess.run(command, cwd=out_dir, env=env, check=False).returncode
    if returncode == 0 and not args.keep_work:
        cleanup_new_build_dirs(work_root, existing_build_dirs)
    return returncode


if __name__ == "__main__":
    sys.exit(main())
