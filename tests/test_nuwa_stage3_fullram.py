#!/usr/bin/env python3
"""Host simulation and static gate tests for Stage 3 dynamic full-RAM adoption (8G / 12G / 16G)."""

from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

DEVICE = Path(__file__).resolve().parents[1]
UEFI = DEVICE.parent / "uefi-nuwa"
sys.path.insert(0, str(DEVICE / "profiles/nuwa"))
import payload  # noqa: E402

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include "NuwaRamTier.h"

static constexpr uint64_t kGiB = 1ULL << 30;
static constexpr uint64_t kTwigMask = (2ULL << 20) - 1ULL;
static constexpr uint64_t kMainWin = 0x130000000ULL; /* 4.75 GiB */
static constexpr uint64_t kMaxSpan = 8ULL << 30;

int main(void) {
    // 1. 8G SKU: low bank 0xE0000000..0x150000000 (~1.75 GiB outside) + 4.75 GiB main = 6.5 GiB -> tier 8G (128 MiB BO cap)
    NuwaOutsideRange r8[] = {
        {0x0E0000000ULL, 0x150000000ULL},
    };
    uint64_t lo = 0, hi = 0;
    uint32_t k = nuwa_select_outside_cluster(r8, 1, 0x150000000ULL, 0x150000000ULL + kMainWin, kMaxSpan, kTwigMask, &lo, &hi);
    assert(k == 1);
    uint64_t adopted8 = r8[0].end - r8[0].base;
    uint64_t max8 = kMainWin + adopted8;
    assert(max8 >= 6ULL * kGiB && max8 < 7ULL * kGiB);
    NuwaRamTierPolicy p8 = nuwa_ram_tier_for_max_mem(max8);
    assert(p8.nonCompBoCapMiB == 128u);

    // 2a. 12G SKU (below-window cluster): low bank 0xE0000000..0x280000000 (~6.0 GiB usable across 2 runs)
    //     plus a high-bank run at 0x880000000..0x950000000 (3.25 GiB) separated by a 24 GiB hole.
    //     Selector MUST pick the larger low-bank cluster (~6.0 GiB) without spanning the 24 GiB hole!
    NuwaOutsideRange r12[] = {
        {0x880000000ULL, 0x950000000ULL}, /* 3.25 GiB high bank below gPhysBase */
        {0x0E0000000ULL, 0x200000000ULL}, /* 4.50 GiB low bank part 1 */
        {0x220000000ULL, 0x280000000ULL}, /* 1.50 GiB low bank part 2 */
    };
    k = nuwa_select_outside_cluster(r12, 3, 0x950000000ULL, 0x950000000ULL + kMainWin, kMaxSpan, kTwigMask, &lo, &hi);
    assert(k == 2);
    assert(lo == 0x0E0000000ULL && hi == 0x280000000ULL);
    assert((hi - lo) <= kMaxSpan);
    uint64_t adopted12 = (r12[0].end - r12[0].base) + (r12[1].end - r12[1].base);
    uint64_t max12 = kMainWin + adopted12; /* 4.75 + 6.00 = 10.75 GiB */
    assert(max12 >= 10ULL * kGiB && max12 < 12ULL * kGiB);
    NuwaRamTierPolicy p12 = nuwa_ram_tier_for_max_mem(max12);
    assert(p12.nonCompBoCapMiB == 256u);

    // 2b. 12G SKU (actual nuwa DarwinBoot@59fcf5d layout: main window at bottom of high bank
    //     0x880000000..0x9B0000000, free low bank 0.5 GiB below + free high bank 5.25 GiB ABOVE winEnd).
    //     Selector MUST pick the 5.25 GiB above-window cluster -> 4.75 + 5.25 = 10.0 GiB (tier 12G).
    NuwaOutsideRange r12Above[] = {
        {0x0E0000000ULL, 0x100000000ULL}, /* 0.50 GiB low bank below gPhysBase */
        {0x9B0000000ULL, 0xB00000000ULL}, /* 5.25 GiB high bank above winEnd */
    };
    k = nuwa_select_outside_cluster(r12Above, 2, 0x880000000ULL, 0x880000000ULL + kMainWin, kMaxSpan, kTwigMask, &lo, &hi);
    assert(k == 1);
    assert(lo == 0x9B0000000ULL && hi == 0xB00000000ULL);
    uint64_t max12Above = kMainWin + (r12Above[0].end - r12Above[0].base);
    assert(max12Above == 10ULL * kGiB);
    NuwaRamTierPolicy p12a = nuwa_ram_tier_for_max_mem(max12Above);
    assert(p12a.nonCompBoCapMiB == 256u);

    // 3. 16G SKU: high bank below gPhysBase has 7.5 GiB contiguous -> 4.75 + 7.5 = 12.25 GiB -> tier 16G (384 MiB BO cap)
    NuwaOutsideRange r16[] = {
        {0x0E0000000ULL, 0x280000000ULL}, /* 6.5 GiB low bank */
        {0x880000000ULL, 0xA60000000ULL}, /* 7.5 GiB high bank */
    };
    k = nuwa_select_outside_cluster(r16, 2, 0xA60000000ULL, 0xA60000000ULL + kMainWin, kMaxSpan, kTwigMask, &lo, &hi);
    assert(k == 1);
    assert(lo == 0x880000000ULL && hi == 0xA60000000ULL);
    uint64_t max16 = kMainWin + (r16[0].end - r16[0].base);
    assert(max16 >= 12ULL * kGiB);
    NuwaRamTierPolicy p16 = nuwa_ram_tier_for_max_mem(max16);
    assert(p16.nonCompBoCapMiB == 384u);

    // 4. Fallback (memory-outside=0): stays at 4.75 GiB -> tier 8G
    NuwaRamTierPolicy pFb = nuwa_ram_tier_for_max_mem(kMainWin);
    assert(pFb.nonCompBoCapMiB == 128u);

    printf("ALL_STAGE3_FULLRAM_SIM_TESTS_OK\n");
    return 0;
}
"""


class TestStage3FullRam(unittest.TestCase):
    def test_8g_12g_16g_simulation_cpp(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "test_ram.cpp"
            exe = Path(tmp) / "test_ram"
            src.write_text(HARNESS, encoding="utf-8")
            subprocess.run(
                ["clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(DEVICE / "package/common"), str(src), "-o", str(exe)],
                check=True,
            )
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn("ALL_STAGE3_FULLRAM_SIM_TESTS_OK", out)

    def test_stage3_hard_gates(self):
        # 1. owned_memory_size stays at safe 4.75 GiB (0x130000000)
        board = (DEVICE / "board.toml").read_text(encoding="utf-8")
        self.assertIn('owned_memory_size = "0x130000000"', board)

        # 2. Both 64-bit PA pmap fix and outside adoption patch in series
        series = (DEVICE / "patches/xnu/series").read_text(encoding="utf-8")
        self.assertIn("8796-zzx-pmap-sync-64bit-pa.patch", series)
        self.assertIn("8796-nuwa-window-outside-memory-adoption.patch", series)

        # 3. Hard gate: darwinboot-memory-outside enabled in BOTH make-nuwa-adt.py and profiles/nuwa/adt.py,
        #    darwinboot-memory-excluded NEVER emitted
        mkadt = (DEVICE / "scripts/make-nuwa-adt.py").read_text(encoding="utf-8")
        self.assertIn("'darwinboot-memory-outside'", mkadt)
        self.assertNotIn("'darwinboot-memory-excluded'", mkadt)
        adt_py = (DEVICE / "profiles/nuwa/adt.py").read_text(encoding="utf-8")
        self.assertIn('"darwinboot-memory-outside", 0, bytes(64 * 16)', adt_py)
        self.assertNotIn('"darwinboot-memory-excluded", 0', adt_py)

        # 4. payload-disk-outside=0 in BOOT_ARGS and < 608 bytes
        args = payload.build_boot_args(payload.load_variant())
        self.assertLess(len(args.encode("ascii")), 608)
        self.assertIn("payload-disk-outside=0", args.split())

    def test_uefi_memory_map_zero_overlap(self):
        mm_path = UEFI / "Platforms/Xiaomi/nuwaPkg/Library/MemoryMapLib/MemoryMapLib.c"
        txt = mm_path.read_text(encoding="utf-8")
        entries = []
        for m in re.finditer(r'\{\s*"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+),\s*(\w+),\s*(\w+),\s*(\w+),\s*(\w+),', txt):
            name, base_s, size_s, _hob, _rtype, _attr, mtype = m.groups()
            base, size = int(base_s, 16), int(size_s, 16)
            if base >= 0x80000000:
                entries.append((name, base, base + size, mtype))
        self.assertGreater(len(entries), 15)
        entries.sort(key=lambda e: e[1])
        for a, b in zip(entries, entries[1:]):
            self.assertLessEqual(a[2], b[1], f"UEFI DDR overlap between {a[0]} ({hex(a[1])}..{hex(a[2])}) and {b[0]} ({hex(b[1])}..{hex(b[2])})")


if __name__ == "__main__":
    unittest.main()
