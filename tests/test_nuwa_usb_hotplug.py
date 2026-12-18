#!/usr/bin/env python3
"""Host C++ behavioral unit tests for Wave 2.1b DWC3 hot-plug VBUS/APSD state machine."""

from pathlib import Path
import subprocess
import tempfile
import unittest


DEVICE = Path(__file__).resolve().parents[1]
HEADER = DEVICE / "package/nuwa-usb-debug/NuwaUsbHotplugCore.h"

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include "NuwaUsbHotplugCore.h"

int main(void) {
    NuwaUsbHpMachine m = {};

    // 1. Unplugged stays idle
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 100000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpUnplugged);

    // 2. Plug-in VBUS=1 while APSD not done -> stays WaitApsd, no D+ pull-up yet
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 200000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpWaitApsd);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 500000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpWaitApsd);

    // 3. APSD_DONE=1 with CDP (0x04) -> Connect!
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x04, 600000000ULL) == kNuwaHpActConnect);
    assert(m.state == kNuwaHpHostData);
    assert(m.attachCnt == 1u);

    // 4. Steady connected -> no-op
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x04, 700000000ULL) == kNuwaHpActNone);

    // 5. Transient 1-2 poll VBUS=0 glitch (e.g. ADSP APSD SDP->CDP) is absorbed; 3rd poll disconnects!
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 750000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpHostData);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x04, 760000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpHostData);
    assert(m.vbusDropStreak == 0u);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 780000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 790000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 800000000ULL) == kNuwaHpActDisconnect);
    assert(m.state == kNuwaHpUnplugged);
    assert(m.unplugCnt == 1u);

    // 6. Plug-in pure DCP wall charger (0x08) -> stays WallDcp, NEVER pulls D+ up
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 1000000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x08, 1200000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpWallDcp);
    assert(m.dcpCnt == 1u);

    // 7. Unplug DCP -> no disconnect action needed since D+ was never pulled up
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 1300000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpUnplugged);

    // 8. Plug-in APSD hangs past 800 ms -> timeout fallback connects COM3
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 2000000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 2799999999ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 2800000000ULL) == kNuwaHpActConnect);
    assert(m.state == kNuwaHpHostData);
    assert(m.attachCnt == 2u);

    // 9. Unplug (3 polls) -> Plug-in SDP (0x01) -> Connect
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 2880000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 2890000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 2900000000ULL) == kNuwaHpActDisconnect);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x01, 3000000000ULL) == kNuwaHpActConnect);
    assert(m.state == kNuwaHpHostData);
    assert(m.attachCnt == 3u);

    // 10. Unplug (3 polls) -> Plug-in mixed DCP|CDP (0x0C) -> NOT pure DCP -> Connect
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3080000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3090000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3100000000ULL) == kNuwaHpActDisconnect);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x01, 0x0C, 3200000000ULL) == kNuwaHpActConnect);
    assert(m.state == kNuwaHpHostData);
    assert(m.attachCnt == 4u);

    // 11. Rapid unplug during WaitApsd before APSD_DONE -> returns to Unplugged with no disconnect
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3280000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3290000000ULL) == kNuwaHpActNone);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3300000000ULL) == kNuwaHpActDisconnect);
    assert(nuwa_usb_hp_step(&m, 0x02, 0x00, 0x00, 3400000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpWaitApsd);
    assert(nuwa_usb_hp_step(&m, 0x00, 0x00, 0x00, 3500000000ULL) == kNuwaHpActNone);
    assert(m.state == kNuwaHpUnplugged);

    // 12. Null pointer safety
    assert(nuwa_usb_hp_step(nullptr, 0x02, 0x01, 0x04, 3600000000ULL) == kNuwaHpActNone);

    // 13. nuwa-usb-force=1 overrides pure DCP suppression and pulls D+ up
    NuwaUsbHpMachine mf = {};
    mf.forcePullup = 1u;
    assert(nuwa_usb_hp_step(&mf, 0x02, 0x01, 0x08, 3700000000ULL) == kNuwaHpActConnect);
    assert(mf.state == kNuwaHpHostData);
    assert(mf.dcpCnt == 0u);

    printf("ALL_USB_HOTPLUG_TESTS_OK\n");
    return 0;
}
"""


class TestNuwaUsbHotplug(unittest.TestCase):
    def test_hotplug_state_machine_cpp(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "test_hp.cpp"
            exe = Path(tmp) / "test_hp"
            src.write_text(HARNESS, encoding="utf-8")
            subprocess.run(
                ["clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(HEADER.parent), str(src), "-o", str(exe)],
                check=True,
            )
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn("ALL_USB_HOTPLUG_TESTS_OK", out)

    def test_no_pmic_scpq_writes_in_usb_debug(self):
        txt = (DEVICE / "package/nuwa-usb-debug/NuwaUsbDebug.cpp").read_text(encoding="utf-8")
        self.assertIn("NuwaUsbHotplugCore.h", txt)
        self.assertIn("nuwa-usb-hotplug", txt)
        self.assertIn("nuwa-usb-force", txt)
        self.assertNotIn("0x2945", txt)

    def test_adsp_usb_set_prop5_only_and_xm_mtbf(self):
        txt = (DEVICE / "package/adsp/NuwaAdsp.cpp").read_text(encoding="utf-8")
        self.assertIn("kOpBoardPropSet       = 0x51u", txt)
        self.assertIn("kXmPropMtbfCurrent    = 0x55u", txt)
        self.assertIn("setBattmgrProp(kOpUsbPropSet, kUsbPropInputCurrLim", txt)
        self.assertNotIn("setBattmgrProp(kOpUsbPropSet, kUsbPropCurrMax", txt)
        self.assertIn("wantMa = (sdpMa > 900u) ? 900u : sdpMa;", txt)
        self.assertIn("setBattmgrProp(kOpBoardPropSet, kXmPropMtbfCurrent", txt)


if __name__ == "__main__":
    unittest.main()
