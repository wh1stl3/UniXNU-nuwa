#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host ASan+UBSan unit tests for package/nuwa-gpu/NuwaCpuFreqPolicy.h."""
from __future__ import annotations

import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HDR_DIR = ROOT / "package" / "nuwa-gpu"

TEST_C = r"""
#include <assert.h>
#include <stdio.h>
#include "NuwaCpuFreqPolicy.h"

int main(void) {
    /* 1. Light 10 fps web animation: framing=1, boost=0, low util -> no heavy_framing, L3=0, floor=0 */
    assert(nuwa_cpufreq_heavy_framing(1, 0, 50, 20, 120) == 0);
    assert(nuwa_cpufreq_l3_tier(1, 0, 0, 80, 50, 20, 150) == 0);
    assert(nuwa_cpufreq_domain_floor_pct(0, 0, 0, 1, 250000000ULL) == 0);
    assert(nuwa_cpufreq_domain_floor_pct(1, 0, 0, 1, 250000000ULL) == 0);
    assert(nuwa_cpufreq_domain_floor_pct(2, 0, 0, 1, 250000000ULL) == 0);

    /* 2. Touch boost: d0=0%, d1/d2=75%, L3=1 (mid, not 100%) */
    assert(nuwa_cpufreq_heavy_framing(1, 1, 100, 50, 200) == 0);
    assert(nuwa_cpufreq_l3_tier(1, 0, 1, 50, 100, 50, 200) == 1);
    assert(nuwa_cpufreq_domain_floor_pct(0, 0, 1, 1, 0) == 0);
    assert(nuwa_cpufreq_domain_floor_pct(1, 0, 1, 1, 0) == 75);
    assert(nuwa_cpufreq_domain_floor_pct(2, 0, 1, 1, 0) == 75);

    /* 3. Heavy rendering: framing=1, d1=450, d2=400 -> heavy_framing=1, d1=50%, d2=100%, L3=2 */
    assert(nuwa_cpufreq_heavy_framing(1, 0, 450, 400, 1000) == 1);
    assert(nuwa_cpufreq_l3_tier(1, 1, 0, 100, 450, 400, 1000) == 2);
    assert(nuwa_cpufreq_domain_floor_pct(1, 1, 0, 1, 0) == 50);
    assert(nuwa_cpufreq_domain_floor_pct(2, 1, 0, 1, 0) == 100);

    /* 4. Post-touch 192 ms cooldown */
    assert(nuwa_cpufreq_domain_floor_pct(1, 0, 0, 1, 100000000ULL) == 50);
    assert(nuwa_cpufreq_domain_floor_pct(2, 0, 0, 1, 191999999ULL) == 50);
    assert(nuwa_cpufreq_domain_floor_pct(1, 0, 0, 1, 192000000ULL) == 0);
    assert(nuwa_cpufreq_domain_floor_pct(2, 0, 0, 1, 192000000ULL) == 0);

    /* 5. Handheld E-cluster thermal shedding (d0 sheds at 72/76/80 C while d1/d2 stay at 100%) */
    assert(nuwa_cpufreq_domain_thermal_cap_pct(0, 710, 750, 100) == 100);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(0, 720, 750, 100) == 75);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(0, 760, 750, 100) == 50);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(0, 800, 750, 100) == 0);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(1, 760, 750, 100) == 100);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(2, 760, 750, 100) == 100);
    assert(nuwa_cpufreq_domain_thermal_cap_pct(0, 720, 750, 60) == 60);

    /* 6. Quiet-idle gating: never clamp during active flips or active VPU video decode */
    assert(nuwa_cpufreq_quiet_idle(0, 0, 0, 1, 0) == 1);
    assert(nuwa_cpufreq_quiet_idle(0, 1, 1, 0, 1) == 1);
    assert(nuwa_cpufreq_quiet_idle(1, 0, 0, 0, 0) == 0);
    assert(nuwa_cpufreq_quiet_idle(1, 0, 0, 1, 1) == 0);
    assert(nuwa_cpufreq_quiet_idle(1, 1, 0, 1, 0) == 0);
    assert(nuwa_cpufreq_quiet_idle(1, 0, 1, 1, 0) == 0);
    assert(nuwa_cpufreq_quiet_idle(1, 0, 0, 1, 0) == 1);

    printf("ALL 6/6 NuwaCpuFreqPolicy tests PASS\n");
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "test.c"
        exe = Path(td) / "test"
        src.write_text(TEST_C, encoding="utf-8")
        subprocess.check_call([
            "clang", "-fsanitize=address,undefined", "-O1", "-g",
            "-Wall", "-Wextra", "-Werror", f"-I{HDR_DIR}", str(src), "-o", str(exe),
        ])
        subprocess.check_call([str(exe)])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
