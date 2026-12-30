#!/usr/bin/env python3
"""Classify XNU patch series entries into header/build-metadata vs pure .c patches.

Shared by stage_xnu_headers.py, profile.json maintenance, and unit tests so the
xnu-headers node inputs and the patches applied by stage_xnu_headers.py never drift.
"""
from __future__ import annotations

from pathlib import Path
import re

HEADER_META_EXTS = (
    '.h',
    '.hpp',
    '.defs',
    '.mig',
    '.exports',
    '.inc',
    '.config',
    '.mk',
    '.modulemap',
)
HEADER_META_NAMES = ('Makefile', 'files', 'MASTER', 'MakeInc')
_DIFF_PATH_RE = re.compile(r'^(?:\+\+\+|---) [ab]/(.+)$', re.MULTILINE)


def read_series_entries(patches_dir: Path) -> list[str]:
    series_path = patches_dir / 'series'
    entries: list[str] = []
    for line in series_path.read_text(encoding='utf-8').splitlines():
        entry = line.strip()
        if not entry or entry.startswith('#'):
            continue
        entries.append(entry)
    return entries


def is_header_or_meta_path(rel: str) -> bool:
    if not rel or rel == '/dev/null':
        return False
    if rel.endswith(HEADER_META_EXTS):
        return True
    name = Path(rel).name
    return any(token in name for token in HEADER_META_NAMES)


def extract_header_meta_diff(patch_path: Path) -> str:
    """Return a unified diff containing only file sections touching headers/metadata.
    Supports both 'diff --git' patches and plain '--- a/...\\n+++ b/...' patches."""
    lines = patch_path.read_text(encoding='utf-8', errors='replace').splitlines(keepends=True)
    sections: list[list[str]] = []
    cur: list[str] = []
    for i, line in enumerate(lines):
        is_git_hdr = line.startswith('diff --git ')
        is_plain_hdr = (
            (line.startswith('--- a/') or line.startswith('--- /dev/null'))
            and i + 1 < len(lines)
            and (lines[i + 1].startswith('+++ b/') or lines[i + 1].startswith('+++ /dev/null'))
            and not any(x.startswith('diff --git ') for x in cur[-4:])
        )
        if is_git_hdr or is_plain_hdr:
            if cur:
                sections.append(cur)
            cur = [line]
        else:
            cur.append(line)
    if cur:
        sections.append(cur)
    kept: list[str] = []
    for sec in sections:
        sec_text = ''.join(sec)
        touched = _DIFF_PATH_RE.findall(sec_text)
        if any(is_header_or_meta_path(rel) for rel in touched):
            kept.append(sec_text)
    return ''.join(kept)


def patch_touches_headers_or_meta(patch_path: Path) -> bool:
    text = patch_path.read_text(encoding='utf-8', errors='replace')
    touched = _DIFF_PATH_RE.findall(text)
    if not touched:
        # Treat empty/non-standard patch metadata conservatively as header-affecting.
        return True
    return any(is_header_or_meta_path(rel) for rel in touched)


def classify_xnu_patches(patches_dir: Path) -> tuple[list[Path], list[Path]]:
    header_patches: list[Path] = []
    c_only_patches: list[Path] = []
    for entry in read_series_entries(patches_dir):
        patch_path = patches_dir / entry
        if not patch_path.is_file():
            raise FileNotFoundError(f'XNU patch missing: {patch_path}')
        if patch_touches_headers_or_meta(patch_path):
            header_patches.append(patch_path)
        else:
            c_only_patches.append(patch_path)
    return header_patches, c_only_patches
