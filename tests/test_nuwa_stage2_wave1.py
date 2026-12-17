#!/usr/bin/env python3
"""Host unit tests for Stage 2 Wave 2.1 (AppsSmmuLock, PSCI idle, DSI 0x28+0x10 standby)."""

from pathlib import Path
import importlib.util
import unittest


DEVICE = Path(__file__).resolve().parents[1]


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class TestStage2Wave1(unittest.TestCase):
    def test_boot_args_include_armcpu_psci_idle_within_limit(self):
        payload = load_module("nuwa_payload_w21", DEVICE / "profiles/nuwa/payload.py")
        args = payload.build_boot_args(payload.load_variant())
        self.assertIn("armcpu-psci-idle=1", args)
        self.assertLess(len(args.encode("ascii")), 608)

    def test_apps_smmu_lock_wired_in_sm8550_platform_and_drivers(self):
        arch = (DEVICE / "profiles/nuwa/archives.py").read_text(encoding="utf-8")
        self.assertIn('"Sm8550Gcc.c"', arch)
        for rel in (
            "package/common/AppsSmmuLock.h",
            "package/nuwa-usb-debug/NuwaUsbDebug.cpp",
            "package/adsp/NuwaAdsp.cpp",
            "package/wifi/NuwaWifiMhi.cpp",
        ):
            txt = (DEVICE / rel).read_text(encoding="utf-8")
            self.assertIn("AppsSmmuLock", txt, f"AppsSmmuLock missing in {rel}")

    def test_dsi_standby_0x28_0x10_and_hooks(self):
        bl = (DEVICE / "package/power/NuwaBacklight.cpp").read_text(encoding="utf-8")
        self.assertIn("0x28u", bl)
        self.assertIn("0x10u", bl)
        self.assertIn("0x11u", bl)
        self.assertIn("0x29u", bl)
        self.assertIn("sheng_display_standby_notify", bl)
        self.assertIn("sheng_display_standby_wait_awake", bl)
        self.assertIn("nuwa-dsi-sleep", bl)

    def test_cpufreq_big_cluster_independent_idle(self):
        cpu = (DEVICE / "package/nuwa-gpu/NuwaCpuFreq.cpp").read_text(encoding="utf-8")
        self.assertIn("maxBigUtil", cpu)
        self.assertIn("c = 3u", cpu)


if __name__ == "__main__":
    unittest.main()
