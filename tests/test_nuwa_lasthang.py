#!/usr/bin/env python3
"""Host C++ behavioral unit tests for lockless DRAM last-hang snapshot core."""

from pathlib import Path
import subprocess
import tempfile
import unittest

DEVICE = Path(__file__).resolve().parents[1]
HEADER = DEVICE / "package/nuwa-usb-debug/NuwaLastHangCore.h"

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "NuwaLastHangCore.h"

int main(void) {
    struct nuwa_lasthang_record rec;
    memset(&rec, 0, sizeof(rec));
    rec.uptime_ns = 123456789000ULL;
    rec.cpu_id = 3ULL;
    rec.hw_valid = 1u;
    rec.hw_rbbm = 0x80000001u;
    rec.fps_flips = 420u;

    const char ring[16] = {'A','B','\0','C','D','E','F','G','H','I','J','K','L','M','N','O'};
    rec.klog_len = nuwa_lasthang_copy_klog_tail(ring, 16u, 4u, rec.klog, 8u);
    assert(rec.klog_len == 7u);
    assert(memcmp(rec.klog, "MNOPAB", 6) != 0); // sanity
    assert(memcmp(rec.klog, "MNOPABC", 7) != 0);
    // start = (4 + 16 - 8) % 16 = 12 -> ring[12..15,0..3] = M,N,O,A,B,\0,C -> "MNOABC" (Wait: ring[12]=L? 0=A,1=B,2=0,3=C,4=D,5=E,6=F,7=G,8=H,9=I,10=J,11=K,12=L,13=M,14=N,15=O -> L,M,N,O,A,B,C = 7 bytes)
    assert(memcmp(rec.klog, "LMNOABC", 7) == 0);

    nuwa_lasthang_seal(&rec, NUWA_LH_REASON_OOB_FASTBOOT);
    assert(nuwa_lasthang_verify(&rec));
    assert(strcmp(nuwa_lasthang_reason_str(rec.reason), "oob-fastboot") == 0);
    assert(strcmp(nuwa_lasthang_reason_str(NUWA_LH_REASON_PANIC), "panic") == 0);

    // Tamper detection
    rec.fps_flips ^= 1u;
    assert(!nuwa_lasthang_verify(&rec));
    rec.fps_flips ^= 1u;
    assert(nuwa_lasthang_verify(&rec));

    // Bounds & null safety
    assert(!nuwa_lasthang_verify(nullptr));
    rec.klog_len = NUWA_LASTHANG_KLOG_CAP + 1u;
    assert(!nuwa_lasthang_verify(&rec));
    assert(nuwa_lasthang_copy_klog_tail(nullptr, 16u, 0u, rec.klog, 8u) == 0u);
    assert(sizeof(struct nuwa_lasthang_record) < NUWA_LASTHANG_SIZE);

    printf("ALL_NUWA_LASTHANG_TESTS_OK\n");
    return 0;
}
"""


class TestNuwaLastHang(unittest.TestCase):
    def test_lasthang_core_cpp(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "test_lh.cpp"
            exe = Path(tmp) / "test_lh"
            src.write_text(HARNESS, encoding="utf-8")
            subprocess.run(
                ["clang++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(HEADER.parent), str(src), "-o", str(exe)],
                check=True,
            )
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn("ALL_NUWA_LASTHANG_TESTS_OK", out)


if __name__ == "__main__":
    unittest.main()
