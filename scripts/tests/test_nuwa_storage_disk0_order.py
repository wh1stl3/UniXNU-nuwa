#!/usr/bin/env python3
"""Regression guard for nuwa #64: Data disk (NativeRamBlock) claims disk0 before UFS blocks."""
from pathlib import Path
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]


class TestNuwaStorageDisk0Order(unittest.TestCase):
    def test_defer_register_script_and_wiring(self) -> None:
        script = REPO_ROOT / "scripts" / "apply_nuwa_ufs_defer_register.py"
        self.assertTrue(script.is_file())
        stxt = script.read_text(encoding="utf-8")
        self.assertIn("native_ufs_defer_register", stxt)
        self.assertIn("native_ufs_allow_register", stxt)
        self.assertIn("IOSleep (10);", stxt)

        stage = (REPO_ROOT / "profiles" / "nuwa-ios18" / "stage_board_storage.py").read_text(encoding="utf-8")
        self.assertIn("apply_nuwa_ufs_defer_register.py", stage)

        prof = (REPO_ROOT / "profiles" / "nuwa-ios18" / "profile.json").read_text(encoding="utf-8")
        self.assertIn("scripts/apply_nuwa_ufs_defer_register.py", prof)

    def test_source_storage_defers_ufs_and_marks_internal(self) -> None:
        src = (REPO_ROOT / "package" / "SourceStorage.cpp").read_text(encoding="utf-8")
        defer_pos = src.find("native_ufs_defer_register, 1")
        data_pos = src.find("start_data_disk(provider);")
        allow_pos = src.rfind("native_ufs_allow_register, 1")
        self.assertGreater(defer_pos, 0)
        self.assertGreater(data_pos, defer_pos)
        self.assertGreater(allow_pos, data_pos)
        self.assertIn("mark_internal_storage(disk);", src)
        self.assertIn("wait_for_disk_media(disk, 1000);", src)
        self.assertIn("mark_all_internal_storage();", src)


if __name__ == "__main__":
    unittest.main()
