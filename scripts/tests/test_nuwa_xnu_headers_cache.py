#!/usr/bin/env python3
"""Host unit tests for offline XNU header cache in stage_xnu_objects.py."""
from pathlib import Path
import sys
import tempfile
import unittest

DEVICE = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(DEVICE / "profiles/nuwa-ios18"))
import stage_xnu_objects  # noqa: E402


class XnuHeadersCacheTests(unittest.TestCase):
    def test_save_and_restore_cached_xnu_headers_preserves_existing(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            inc_ws = root / "inc"
            tree1 = root / "tree1"
            (tree1 / ".cache/sources/verified-git-blobs").mkdir(parents=True)
            (tree1 / ".cache/xnu-work/iokit/DriverKit").mkdir(parents=True)
            (tree1 / ".cache/xnu-work/EXTERNAL_HEADERS/TrustCache").mkdir(parents=True)

            (tree1 / ".cache/sources/manifest.json").write_text('[{"ok":true}]\n', encoding="utf-8")
            (tree1 / ".cache/sources/verified-git-blobs/abcd").write_bytes(b"blob-data")
            (tree1 / ".cache/xnu-work/iokit/DriverKit/foo.h").write_text("#define FOO 1\n", encoding="utf-8")
            (tree1 / ".cache/xnu-work/EXTERNAL_HEADERS/TrustCache/tc.h").write_text("#define TC 1\n", encoding="utf-8")

            saved = stage_xnu_objects._save_cached_xnu_headers(tree1, inc_ws)
            self.assertEqual(saved, 4)

            # Restore into a fresh tree without overwriting pre-existing newer file
            tree2 = root / "tree2"
            (tree2 / ".cache/xnu-work/iokit/DriverKit").mkdir(parents=True)
            (tree2 / ".cache/xnu-work/iokit/DriverKit/foo.h").write_text("#define FOO 2\n", encoding="utf-8")

            restored = stage_xnu_objects._restore_cached_xnu_headers(tree2, inc_ws)
            self.assertEqual(restored, 3)
            self.assertEqual(
                (tree2 / ".cache/sources/manifest.json").read_text(encoding="utf-8"),
                '[{"ok":true}]\n',
            )
            self.assertEqual(
                (tree2 / ".cache/sources/verified-git-blobs/abcd").read_bytes(),
                b"blob-data",
            )
            self.assertEqual(
                (tree2 / ".cache/xnu-work/EXTERNAL_HEADERS/TrustCache/tc.h").read_text(encoding="utf-8"),
                "#define TC 1\n",
            )
            # Pre-existing file must not be overwritten (only_missing=True)
            self.assertEqual(
                (tree2 / ".cache/xnu-work/iokit/DriverKit/foo.h").read_text(encoding="utf-8"),
                "#define FOO 2\n",
            )

    def test_save_and_restore_noop_without_workspace(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / "tree"
            self.assertEqual(stage_xnu_objects._save_cached_xnu_headers(tree, None), 0)
            self.assertEqual(stage_xnu_objects._restore_cached_xnu_headers(tree, None), 0)


if __name__ == "__main__":
    unittest.main()
