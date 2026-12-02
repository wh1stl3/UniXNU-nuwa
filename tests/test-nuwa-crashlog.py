#!/usr/bin/env python3
"""Compile the actual crash-log scanner against the existing VFS fixture."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    header = (ROOT / "package/nuwa-data/NuwaCrashLog.h").read_text()
    for forbidden in ("UIO_WRITE", "vnode_setattr(", "vnode_setsize(", "vn_open_auth(",
                      "VNOP_WRITE(", "VNOP_REMOVE(", "vn_create(", "unlink("):
        assert forbidden not in header, forbidden
    mount = (ROOT / "package/nuwa-data/nuwa_data_mount.c").read_text()
    assert "MNT_NOATIME" not in mount
    assert "uint64_t mount_flags = 0;" in mount
    assert "mount_flags = MNT_RDONLY;" in mount
    assert "readonly == (mount_flags != 0)" in mount
    snapshot = (ROOT / "package/nuwa-data/NuwaContainerSnapshot.h").read_text()
    assert snapshot.index("NUWA_ARK_CAPTURE(root, ctx)") < snapshot.index(
        "NUWA_CRASH_CAPTURE(root, ctx)") < snapshot.index(
        "__atomic_store_n(&nuwa_container_ready, 1, __ATOMIC_RELEASE)")
    with tempfile.TemporaryDirectory(prefix="nuwa-crashlog-") as tmp:
        temp = Path(tmp)
        names = ("ark", "other", "changed", "data_fields", "data_partial", "data_long", "data_big",
                 "data_good_bin", "data_bad_state", "data_bad_brick", "data_bad_build",
                 "data_bad_product", "data_bad_migration", "data_bad_presydro",
                 "data_wrong_bool_type", "data_long_extra", "data_good_xml", "data_xml_missing",
                 "data_xml_bad_bool", "data_xml_bad_state",
                 *(f"data_missing_{i}" for i in range(1, 7)))
        (temp / "NuwaArkPlists.h").write_text(
            "".join(f"static const unsigned char plist_{name}[] = {{0}};\n" for name in names))
        exe = temp / "crashlog-fixture"
        flags = ["-O2"]
        if args.sanitize:
            flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
            if sys.platform.startswith("linux"):
                flags.append("-no-pie")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", *flags, "-Wall", "-Wextra",
                        "-Werror", "-I", str(temp),
                        str(ROOT / "tests/NuwaCrashLogFixture.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
