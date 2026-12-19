#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host ASan+UBSan unit tests for ShengSleep.h and NuwaSleepPolicy.h."""

from pathlib import Path
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[1]

CPP_TEST = r'''
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>

extern "C" {
#include "ShengSleep.h"
#include "NuwaSleepPolicy.h"
}

int main() {
  // 1. Reserved GPIO range [32..39] must never be touched; out-of-range >= 210 rejected.
  for (uint32_t g = 0; g < 220; ++g) {
    bool expected = (g < SHENG_SLEEP_GPIO_COUNT) && !(g >= 32u && g < 40u);
    assert((sheng_sleep_pin_usable(g) != 0) == expected);
  }

  // 2. TLMM mask-all masks AP-targeted pins only, preserves non-AP pins.
  uint32_t cfg[SHENG_SLEEP_GPIO_COUNT];
  uint32_t out[SHENG_SLEEP_GPIO_COUNT];
  for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
    cfg[i] = (i % 2 == 0) ? ((SHENG_SLEEP_TARGET_AP << 5) | SHENG_SLEEP_INTR_ENABLE | 0xCu)
                          : ((1u << 5) | SHENG_SLEEP_INTR_ENABLE | 0x4u);
  }
  sheng_sleep_tlmm_mask_all(cfg, out);
  for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
    if (i % 2 == 0) {
      assert((out[i] & SHENG_SLEEP_INTR_ENABLE) == 0u);
      assert((out[i] & ~SHENG_SLEEP_INTR_ENABLE) == (cfg[i] & ~SHENG_SLEEP_INTR_ENABLE));
    } else {
      assert(out[i] == cfg[i]);
    }
  }

  // 3. Power key wake & swallow state machine.
  assert(sheng_sleep_power_wakes(SHENG_SLEEP_POWER_BIT, 0u) == 1);
  assert(sheng_sleep_power_wakes(0u, SHENG_SLEEP_POWER_BIT) == 1);
  assert(sheng_sleep_power_wakes(0x7fu, 0x7fu) == 0);

  int pending = 1;
  assert(sheng_sleep_swallow(&pending, 1) == 0);
  assert(pending == 1);
  assert(sheng_sleep_swallow(&pending, 0) == 0);
  assert(pending == 0);
  assert(sheng_sleep_swallow(&pending, 1) == 1);

  // 4. NuwaSleepPolicy: default enabled, battery vs USB sleep entry, duplicate entry guard, wake accumulation.
  NuwaSleepState st{};
  nuwa_sleep_policy_init(&st, 1u);
  assert(st.enabled == 1u && st.phase == NUWA_SLEEP_ARMED);

  // Battery-only sleep entry at 10s, wake at 25s -> 15000 ms asleep.
  assert(nuwa_sleep_policy_enter(&st, false, 10000000000ULL) == true);
  assert(st.phase == NUWA_SLEEP_ASLEEP && st.entries == 1u && st.usb_inhibited == 0u);
  // Duplicate enter while asleep is a no-op.
  assert(nuwa_sleep_policy_enter(&st, false, 12000000000ULL) == false);
  assert(st.entries == 1u);

  assert(nuwa_sleep_policy_wake(&st, true, 25000000000ULL) == true);
  assert(st.phase == NUWA_SLEEP_ARMED && st.pwr_wakes == 1u && st.total_asleep_ms == 15000ULL);
  // Duplicate wake while awake is a no-op.
  assert(nuwa_sleep_policy_wake(&st, true, 26000000000ULL) == false);

  // USB-connected sleep entry increments usb_inhibited while still transitioning.
  assert(nuwa_sleep_policy_enter(&st, true, 30000000000ULL) == true);
  assert(st.entries == 2u && st.usb_inhibited == 1u);
  assert(nuwa_sleep_policy_wake(&st, true, 35000000000ULL) == true);
  assert(st.total_asleep_ms == 20000ULL);

  // Disabled policy (platform-sleep=0) never enters sleep.
  NuwaSleepState off{};
  nuwa_sleep_policy_init(&off, 0u);
  assert(off.phase == NUWA_SLEEP_OFF);
  assert(nuwa_sleep_policy_enter(&off, false, 1000000000ULL) == false);
  assert(off.entries == 0u);

  printf("NUWA_SLEEP_HOST_TESTS_PASS\n");
  return 0;
}
'''


def main():
    with tempfile.TemporaryDirectory() as d:
        cpp = Path(d) / "test_sleep.cpp"
        exe = Path(d) / "test_sleep"
        cpp.write_text(CPP_TEST, encoding="utf-8")
        subprocess.run(
            [
                "clang++", "-std=c++20", "-O1", "-g",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-Wall", "-Wextra", "-Werror",
                "-I", str(REPO / "package/power"),
                str(cpp), "-o", str(exe),
            ],
            check=True,
        )
        out = subprocess.check_output(["setarch", "x86_64", "-R", str(exe)], text=True)
        assert "NUWA_SLEEP_HOST_TESTS_PASS" in out
        print(out.strip())


if __name__ == "__main__":
    main()
