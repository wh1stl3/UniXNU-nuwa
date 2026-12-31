#!/usr/bin/env python3
"""Verify every board header included by board-display sources is declared in profile.json."""
import json
from pathlib import Path
import re
import unittest

BOARD_ROOT = Path(__file__).resolve().parents[2]
PROFILE_PATH = BOARD_ROOT / 'profiles/nuwa-ios18/profile.json'
PACKAGE_DIR = BOARD_ROOT / 'package'

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)
SRC_EXTS = {'.c', '.cc', '.cpp', '.h', '.hpp'}

# Include search directories used by scripts/build-nuwa-legacy-display-27.py
SEARCH_DIRS = [
    PACKAGE_DIR,
    PACKAGE_DIR / 'common',
    PACKAGE_DIR / 'power',
    PACKAGE_DIR / 'baseband',
    PACKAGE_DIR / 'nuwa-usb-debug',
    PACKAGE_DIR / 'nuwa-touch',
    PACKAGE_DIR / 'nuwa-ufs',
    PACKAGE_DIR / 'sensors',
    PACKAGE_DIR / 'passcode',
    PACKAGE_DIR / 'video',
]


def load_board_display_inputs():
    profile = json.loads(PROFILE_PATH.read_text(encoding='utf-8'))
    raw_inputs = profile['nodes']['board-display']['inputs']
    paths = []
    for item in raw_inputs:
        if isinstance(item, dict) and 'path' in item:
            p = item['path']
            if p.startswith('package/') or p == 'package':
                paths.append(p.rstrip('/'))
    return paths


def is_covered(rel_path: str, declared: list[str]) -> bool:
    for d in declared:
        if rel_path == d or rel_path.startswith(d + '/'):
            return True
    return False


def resolve_include(inc_name: str, src_file: Path) -> Path | None:
    cand = (src_file.parent / inc_name).resolve()
    if cand.is_file() and cand.is_relative_to(PACKAGE_DIR):
        return cand
    for sdir in SEARCH_DIRS:
        cand = (sdir / inc_name).resolve()
        if cand.is_file() and cand.is_relative_to(PACKAGE_DIR):
            return cand
    return None


def find_missing_headers() -> list[tuple[str, str]]:
    declared = load_board_display_inputs()
    declared_set = set(declared)
    queue: list[Path] = []
    for d in declared:
        p = (BOARD_ROOT / d).resolve()
        if p.is_file() and p.suffix in SRC_EXTS:
            queue.append(p)
        elif p.is_dir():
            for child in sorted(p.rglob('*')):
                if child.is_file() and child.suffix in SRC_EXTS and 'tests' not in child.parts:
                    queue.append(child)

    visited: set[Path] = set()
    missing: dict[str, str] = {}
    while queue:
        cur = queue.pop(0)
        if cur in visited:
            continue
        visited.add(cur)
        try:
            text = cur.read_text(encoding='utf-8', errors='ignore')
        except OSError:
            continue
        cur_rel = cur.relative_to(BOARD_ROOT).as_posix()
        for inc in INCLUDE_RE.findall(text):
            resolved = resolve_include(inc, cur)
            if resolved is None:
                continue
            inc_rel = resolved.relative_to(BOARD_ROOT).as_posix()
            if not is_covered(inc_rel, declared):
                missing.setdefault(inc_rel, cur_rel)
            if resolved not in visited and resolved.as_posix() not in declared_set:
                queue.append(resolved)
    return sorted(missing.items())


class TestBoardDisplayIncludes(unittest.TestCase):
    def test_all_included_board_headers_declared(self):
        missing = find_missing_headers()
        if missing:
            lines = [f'  {hdr}  (included by {src})' for hdr, src in missing]
            self.fail(
                'Missing board-display header inputs in profiles/nuwa-ios18/profile.json:\n'
                + '\n'.join(lines)
            )


if __name__ == '__main__':
    unittest.main()
