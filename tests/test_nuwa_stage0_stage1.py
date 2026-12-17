#!/usr/bin/env python3
"""Host unit tests for Stage 0 (UEFI fastboot fallback) and Stage 1 (CDP/power saving)."""

from pathlib import Path
import re
import unittest


DEVICE = Path(__file__).resolve().parents[1]
UEFI = DEVICE.parent / "uefi-nuwa"


class TestStage0UefiFallback(unittest.TestCase):
    def test_reset_system_lib_wired_and_supports_bootloader(self):
        dsc = (UEFI / "Platforms/Xiaomi/nuwaPkg/nuwa.dsc").read_text(encoding="utf-8")
        self.assertIn("ResetSystemLib|nuwaPkg/Library/NuwaResetSystemLib/NuwaResetSystemLib.inf", dsc)
        self.assertIn("HwResetSystemLib|nuwaPkg/Library/NuwaResetSystemLib/NuwaResetSystemLib.inf", dsc)
        self.assertIn("nuwaPkg/Drivers/NuwaCrashFallbackDxe/NuwaCrashFallbackDxe.inf", dsc)

        src = (UEFI / "Platforms/Xiaomi/nuwaPkg/Library/NuwaResetSystemLib/NuwaResetSystemLib.c").read_text(encoding="utf-8")
        self.assertIn("NUWA_SPMI_CORE_BASE", src)
        self.assertIn("NUWA_SDAM_PPID", src)
        self.assertIn("ARM_SMC_ID_PSCI_SYSTEM_RESET2_AARCH64", src)
        self.assertIn("ResetStatus == EFI_TIMEOUT", src)

    def test_crash_fallback_dxe_hooks_exceptions_and_darwinboot(self):
        src = (UEFI / "Platforms/Xiaomi/nuwaPkg/Drivers/NuwaCrashFallbackDxe/NuwaCrashFallbackDxe.c").read_text(encoding="utf-8")
        self.assertIn("EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS", src)
        self.assertIn("EXCEPT_AARCH64_SERROR", src)
        self.assertIn("gUniXNULoaderProtocolGuid", src)
        self.assertIn("gEfiResetNotificationProtocolGuid", src)
        self.assertIn("mExceptionDepth", src)
        self.assertIn("SetWatchdogTimer", src)
        self.assertIn("EfiResetPlatformSpecific", src)

    def test_uefi_fd_contains_crash_fallback_driver(self):
        fd = UEFI / "Build/nuwaPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"
        self.assertTrue(fd.is_file())
        self.assertEqual(fd.stat().st_size, 0x300000)
        fv_inf = (UEFI / "Build/nuwaPkg/DEBUG_CLANGPDB/FV/FVMAIN.inf").read_text(encoding="utf-8")
        self.assertIn("NuwaCrashFallbackDxe", fv_inf)


class TestStage1PowerAndCharging(unittest.TestCase):
    def test_usb_cdp_delay_and_no_apps_scpq_writes(self):
        usb = (DEVICE / "package/nuwa-usb-debug/NuwaUsbDebug.cpp").read_text(encoding="utf-8")
        self.assertIn("nuwa-usb-cdp-delay-ms", usb)
        self.assertIn("cdpDelayMs = 500u", usb)
        adsp = (DEVICE / "package/adsp/NuwaAdsp.cpp").read_text(encoding="utf-8")
        self.assertIn("kOpUsbPropSet", adsp)
        self.assertNotIn("0x2945", adsp)

    def test_wave_b1_idle_floors(self):
        cpu = (DEVICE / "package/nuwa-gpu/NuwaCpuFreq.cpp").read_text(encoding="utf-8")
        self.assertIn("nuwa-cpufreq-idle-save", cpu)
        self.assertIn("499200u", cpu)
        self.assertIn("595200u", cpu)
        gpu = (DEVICE / "package/nuwa-gpu/NuwaGpuProbe.cpp").read_text(encoding="utf-8")
        self.assertIn("unsigned floor = 1u", gpu)

    def test_wifi_aspm_l1_ordering(self):
        wifi = (DEVICE / "package/wifi/NuwaWifiNw.cpp").read_text(encoding="utf-8")
        self.assertIn("wifi-aspm", wifi)
        # Upstream (gDbi[kRcLinkCtl / 4]) must be enabled before downstream (gCfg[(gPcieCap + 0x10u) / 4])
        m_en = re.search(
            r"if \(enable\) \{.*?gDbi\[kRcLinkCtl / 4\].*?gCfg\[\(gPcieCap \+ 0x10u\) / 4\].*?\} else \{.*?gCfg\[\(gPcieCap \+ 0x10u\) / 4\].*?gDbi\[kRcLinkCtl / 4\]",
            wifi,
            re.S,
        )
        self.assertIsNotNone(m_en, "PCIe ASPM L1 enable/disable ordering mismatch")

    def test_cs35l41_ondemand_boost_and_otp_check(self):
        spk = (DEVICE / "package/audio/NuwaSpeaker.cpp").read_text(encoding="utf-8")
        self.assertIn("kCsRegOtpId", spk)
        self.assertIn("kCsRegTrimOsc", spk)
        self.assertIn("0x30u, 0x00u", spk)
        self.assertIn("2u << 4", spk)


if __name__ == "__main__":
    unittest.main()
