#!/usr/bin/env python3
"""Check opt-in arguments and marker rejection without creating an image."""
from pathlib import Path
import runpy
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
m = runpy.run_path(str(ROOT / "scripts/package-nuwa-crashcap.py"))
change = m["waitchain_boot_args"]
restore = m["mad_sample_boot_args"]
require = m["require_waitchain_kernel"]
marker = m["WAITCHAIN_MARKER"]
require_madf = m["require_madf_kernel"]
madf_marker = m["MADF_MARKER"]
args = b"-v build-tag=V1-NODUR nuwa-sb-stack=900 disable-jobs=example"
out = change(args)
assert out == b"-v build-tag=V1-NODUR disable-jobs=example nuwa-waitchain=1"
assert b"sheng-data-reset" not in out
icon = b"disable-jobs=com.apple.iconservices.iconservicesagent"
mad = b"com.apple.mobileactivationd"
original = b"-v nuwa-lite=1 disable-watchdogd=1 " + icon + b"," + mad + b" nuwa-waitchain=1"
expected = original.replace(icon + b"," + mad, icon)
assert restore(original) == expected
assert restore(expected) == expected
assert restore(original.replace(icon + b"," + mad,
                                b"disable-jobs=" + mad + b"," + icon.split(b"=", 1)[1])) == expected
for bad in (b"-v", expected + b" " + icon, expected + b" sheng-disable-jobs=x",
            expected.replace(icon, icon + b",com.apple.other"),
            expected.replace(icon, icon + b"," + mad + b"," + mad)):
    try:
        restore(bad)
    except ValueError:
        pass
    else:
        raise AssertionError(f"accepted ambiguous MAD rollback arguments: {bad!r}")
for bad in (args + b" sheng-data-reset=1", args + b" nuwa-waitchain=0",
            args + b" nuwa-sb-stack=900", args.replace(b"nuwa-sb-stack=900 ", b"")):
    try:
        change(bad)
    except ValueError:
        pass
    else:
        raise AssertionError(f"accepted invalid argument set: {bad!r}")
require(marker + b"SBW")
require_madf(marker + madf_marker)
try:
    require_madf(marker + b"SBW")
except SystemExit:
    pass
else:
    raise AssertionError("accepted a waitchain kernel without MADF")
for bad in (b"SBW", *(marker + item for item in m["WAITCHAIN_OLD_ROWS"])):
    try:
        require(bad)
    except SystemExit:
        pass
    else:
        raise AssertionError("accepted a missing marker or removed row")
packer = ROOT / "scripts/package-nuwa-crashcap.py"
common = [sys.executable, "-B", str(packer), "--base", str(ROOT),
          "--kernel", str(ROOT / "out/missing/kernel.macho"),
          "--out", str(ROOT / "out/nuwa-waitchain-invalid-must-not-exist"),
          "--v1-retained-template", "unused", "--post-event"]
for extra, expected in (
        (["--waitchain", "--v1-reset"], "excludes --v1-reset without"),
        (["--allow-reset-with-waitchain"], "requires --waitchain and --v1-reset"),
        (["--waitchain", "--allow-reset-with-waitchain"], "requires --waitchain and --v1-reset")):
    result = subprocess.run(common + extra, text=True, capture_output=True)
    assert result.returncode == 2 and expected in result.stderr, result.stderr
without_retained = common[:-3]
result = subprocess.run(without_retained + ["--reset-seed", "unused"], text=True, capture_output=True)
assert result.returncode == 2 and "--reset-seed requires --v1-retained-template" in result.stderr
result = subprocess.run(common + ["--waitchain", "--reset-seed", "unused"],
                        text=True, capture_output=True)
assert result.returncode != 2 and "missing/kernel.macho" in result.stderr, result.stderr
assert not (ROOT / "out/nuwa-waitchain-invalid-must-not-exist").exists()
for identity, other in ((m["DISPOSABLE_SEED_ID"], m["RESET_SEED_ID"]),
                        (m["RESET_SEED_ID"], m["DISPOSABLE_SEED_ID"])):
    m["require_retained_seed"](b"kernel" + bytes.fromhex(identity), identity)
    for bad_kernel in (b"kernel", b"kernel" + bytes.fromhex(other)):
        try:
            m["require_retained_seed"](bad_kernel, identity)
        except SystemExit:
            pass
        else:
            raise AssertionError(f"accepted kernel without selected seed identity: {identity}")
print("wait-chain package arguments: reset opt-in gate, marker and removed-row negatives")
