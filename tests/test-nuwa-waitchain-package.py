#!/usr/bin/env python3
"""Check opt-in arguments and marker rejection without creating an image."""
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]
m = runpy.run_path(str(ROOT / "scripts/package-nuwa-crashcap.py"))
change = m["waitchain_boot_args"]
require = m["require_waitchain_kernel"]
marker = m["WAITCHAIN_MARKER"]
args = b"-v build-tag=V1-NODUR nuwa-sb-stack=900 disable-jobs=example"
out = change(args)
assert out == b"-v build-tag=V1-NODUR disable-jobs=example nuwa-waitchain=1"
assert b"sheng-data-reset" not in out
for bad in (args + b" sheng-data-reset=1", args + b" nuwa-waitchain=0",
            args + b" nuwa-sb-stack=900", args.replace(b"nuwa-sb-stack=900 ", b"")):
    try:
        change(bad)
    except ValueError:
        pass
    else:
        raise AssertionError(f"accepted invalid argument set: {bad!r}")
require(marker + b"SBW")
for bad in (b"SBW", *(marker + item for item in m["WAITCHAIN_OLD_ROWS"])):
    try:
        require(bad)
    except SystemExit:
        pass
    else:
        raise AssertionError("accepted a missing marker or removed row")
print("wait-chain package arguments: opt-in, no reset, marker and removed-row negatives")
