#!/usr/bin/env python3
"""Host regression tests for Stage 2 Wave 2.2 (corecrypto HW SHA-256, 50us UFS spin, primelist, upstream sync)."""

from pathlib import Path
import hashlib
import struct
import subprocess
import sys
import unittest
import zlib

DEVICE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(DEVICE / "profiles/nuwa"))
import payload  # noqa: E402


class TestStage2Wave2(unittest.TestCase):
    def test_corecrypto_armv8_hw_sha256_and_no_implicit_float(self):
        txt = (DEVICE / "profiles/nuwa/archives.py").read_text(encoding="utf-8")
        self.assertIn("sha256_compress_arm64.s", txt)
        self.assertIn("sha256_compress_arm64neon.s", txt)
        self.assertIn("-march=armv8-a+crypto", txt)
        self.assertIn("-DBUILDKERNEL=1", txt)
        self.assertIn("-mno-implicit-float", txt)
        self.assertIn("-fno-vectorize", txt)
        self.assertIn("-fno-slp-vectorize", txt)
        self.assertIn("-DCC_USE_ASM=0", txt)
        self.assertIn('cc_sha256_hw_names = {"ccsha256_di.c", "ccsha256_vng_arm_di.c"}', txt)

    def test_ufs_50us_fast_spin_and_no_pinned_unixnu_shadow(self):
        txt = (DEVICE / "profiles/nuwa/archives.py").read_text(encoding="utf-8")
        self.assertIn("if (spinPolls < 50U)", txt)
        self.assertIn("IODelay (1);", txt)
        self.assertIn("IOSleep (1);", txt)
        self.assertNotIn('DEVICE / ".bk-cache/pinned-unixnu"', txt)

    def test_primelist_extracted_and_packed_in_gpuaddon(self):
        plist = DEVICE / "out/gpu-ios16-20261214/ios16-20H392.primelist"
        self.assertTrue(plist.is_file(), f"missing {plist}")
        lines = [ln for ln in plist.read_text(encoding="utf-8").splitlines() if ln.strip()]
        self.assertGreaterEqual(len(lines), 100)
        self.assertTrue(all(ln.startswith("/") and ln.endswith(".metallib") for ln in lines))

        addon = payload.GPU_ADDON
        data = addon.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), payload.GPU_ADDON_SHA256)
        self.assertEqual(data[:8], b"NGPUADD2")
        cnt = struct.unpack_from("<I", data, 8)[0]
        at = 24
        found_primelist = None
        for _ in range(cnt):
            plen, _fmode, fsize, packed = struct.unpack_from("<IIQQ", data, at)
            at += 24
            name = data[at : at + plen - 1].decode()
            at += (plen + 7) & ~7
            body = zlib.decompress(data[at : at + packed])
            self.assertEqual(len(body), fsize)
            at += (packed + 7) & ~7
            if name == "addons/NativeAdrenoMetal.primelist":
                found_primelist = body
        self.assertIsNotNone(found_primelist, "addons/NativeAdrenoMetal.primelist not packed in gpuaddon")
        self.assertEqual(found_primelist, plist.read_bytes())

    def test_upstream_boot_args_and_limit(self):
        var = payload.load_variant()
        args = payload.build_boot_args(var)
        self.assertLess(len(args.encode("ascii")), 608)
        for tok in ("smp=1", "fb-gpu=1", "vsync=120", "dpu-scanout=2", "armcpu-psci-idle=1"):
            self.assertIn(tok, args.split())


if __name__ == "__main__":
    unittest.main()
