#!/usr/bin/env python3
"""Defer NativeUfsBlock::registerService() until NativeRamBlock claims disk0 (nuwa #64)."""
from __future__ import annotations

import sys
from pathlib import Path

MARKER = "native_ufs_defer_register"

START_SIG = "bool NativeUfsBlock::start (IOService *provider)"
START_REPL = """extern "C" volatile int native_ufs_defer_register = 0;
extern "C" volatile int native_ufs_allow_register = 0;

bool NativeUfsBlock::start (IOService *provider)"""

NEEDLE = "  online = true;\n  registerService ();\n  return true;\n}"
REPLACEMENT = """  online = true;
  // nuwa (#64): wait for NativeRamBlock (Data disk) to claim disk0 before publishing
  // UFS windows so MobileGestalt reads the real 210 GiB TotalDiskCapacity from disk0.
  if (__atomic_load_n (&native_ufs_defer_register, __ATOMIC_ACQUIRE)) {
    for (unsigned waited = 0; waited < 5000 && !__atomic_load_n (&native_ufs_allow_register, __ATOMIC_ACQUIRE); waited += 10) {
      IOSleep (10);
    }
  }
  registerService ();
  return true;
}"""


def main() -> int:
    if len(sys.argv) != 2:
        raise SystemExit("usage: apply_nuwa_ufs_defer_register.py <NativeUfs.cpp>")
    path = Path(sys.argv[1])
    text = path.read_text(encoding="utf-8")
    if MARKER in text:
        return 0
    if text.count(START_SIG) != 1:
        raise SystemExit(f"{path}: expected 1 match for NativeUfsBlock::start signature, got {text.count(START_SIG)}")
    if text.count(NEEDLE) != 1:
        raise SystemExit(f"{path}: expected 1 match for NativeUfsBlock::start tail, got {text.count(NEEDLE)}")
    text = text.replace(START_SIG, START_REPL, 1).replace(NEEDLE, REPLACEMENT, 1)
    path.write_text(text, encoding="utf-8")
    print(f"Patched {path} ({MARKER})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
