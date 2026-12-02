#!/usr/bin/env python3
"""Run the actual ARK and UCRT VFS code against bounded host fixtures."""
import argparse
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    source = (ROOT / "package/nuwa-data/NuwaContainerArk.h").read_text()
    for forbidden in ("renameatx_np(", "VNOP_LINK(", "VNOP_REMOVE(",
                      "vn_remove(", "unlink(", "unlink1(", "nuwa_ucrt_mkdir("):
        assert forbidden not in source, forbidden
    assert "nuwa_ucrt_find_visit(" in source and "nuwa_dir_scan(" in source
    assert "O_TRUNC" not in source and "NOCROSSMOUNT" in source
    assert "#define NUWA_ARK_FORCE_MIGRATE 0" in source
    assert "int mode = FWRITE | O_NOFOLLOW;" in source and "mode |= O_CREAT | O_EXCL;" in source
    assert "#if !NUWA_ARK_FORCE_MIGRATE\n\tif (existing) return EINVAL;" in source
    assert "vp != existing" in source and "vnode_setsize(vp, 0, 0, ctx)" in source
    assert "vn_open_auth(" in source and "VNOP_FSYNC(existing, MNT_WAIT, ctx)" in source
    assert source.count("vnode_setattr(vp, &va, ctx)") == 2
    mount = (ROOT / "package/nuwa-data/nuwa_data_mount.c").read_text()
    assert "unlink1(" not in mount
    values = {
        "ark": "com.apple.mobileactivationd",
        "other": "com.apple.other",
        "changed": "com.apple.mobileactivationx",
        "group": "systemgroup.com.apple.mobileactivationd",
    }
    with tempfile.TemporaryDirectory(prefix="nuwa-ark-") as directory:
        temp = Path(directory)
        chunks = []
        for name, value in values.items():
            blob = plistlib.dumps({"MCMMetadataIdentifier": value}, fmt=plistlib.FMT_BINARY)
            chunks.append(f"static const unsigned char plist_{name}[] = {{")
            chunks.append(",".join(str(byte) for byte in blob))
            chunks.append("};")
        fields = {
            "-BuildVersion": "20H392",
            "-ProductVersion": "16.7.16",
            "-ActivationState": "Activated",
        }
        six = {
            "-ActivationState": "Activated",
            "-BrickState": False,
            "-BuildVersion": "20H392",
            "-ProductVersion": "16.7.16",
            "-DataMigrationCompleted": True,
            "-PreSydroDataMigrationCompleted": True,
        }
        with_extra = {**six, "X": "daemon data", "Y": {"nested": [True, "retained"]}}
        data_plists = {
            "data_fields": fields,
            "data_partial": {
                "-BuildVersion": 17,
                "-ProductVersion": "",
                "nested": {"-ActivationState": "not-top-level"},
            },
            "data_long": {"-ActivationState": "A" * 32},
            "data_big": {**fields, "padding": b"x" * 3000},
            "data_good_bin": with_extra,
            "data_bad_state": {**with_extra, "-ActivationState": "Unactivated"},
            "data_bad_brick": {**with_extra, "-BrickState": True},
            "data_bad_build": {**with_extra, "-BuildVersion": "other"},
            "data_bad_product": {**with_extra, "-ProductVersion": "other"},
            "data_bad_migration": {**with_extra, "-DataMigrationCompleted": False},
            "data_bad_presydro": {**with_extra, "-PreSydroDataMigrationCompleted": False},
            "data_wrong_bool_type": {**with_extra, "-BrickState": 0},
            "data_long_extra": {**six, "abcdefghijklmnop": "value"},
        }
        for index, key in enumerate(six, 1):
            data_plists[f"data_missing_{index}"] = {k: v for k, v in with_extra.items() if k != key}
        for name, value in data_plists.items():
            blob = plistlib.dumps(value, fmt=plistlib.FMT_BINARY, sort_keys=False)
            assert len(blob) <= 4096
            chunks.append(f"static const unsigned char plist_{name}[] = {{")
            chunks.append(",".join(str(byte) for byte in blob))
            chunks.append("};")
        for name, value in {
            "data_good_xml": with_extra,
            "data_xml_missing": {k: v for k, v in with_extra.items() if k != "-ProductVersion"},
            "data_xml_bad_bool": {**with_extra, "-BrickState": 0},
            "data_xml_bad_state": {**with_extra, "-ActivationState": "Unactivated"},
        }.items():
            blob = plistlib.dumps(value, fmt=plistlib.FMT_XML, sort_keys=False)
            assert len(blob) <= 4096
            chunks.append(f"static const unsigned char plist_{name}[] = {{")
            chunks.append(",".join(str(byte) for byte in blob))
            chunks.append("};")
        (temp / "NuwaArkPlists.h").write_text("\n".join(chunks))
        flags = ["-O2"]
        if args.sanitize:
            flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
            if sys.platform.startswith("linux"):
                flags.append("-no-pie")
        for force in (False, True):
            exe = temp / ("ark-force-fixture" if force else "ark-fixture")
            defines = ["-DNUWA_ARK_FORCE_MIGRATE=1"] if force else []
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", *flags, *defines, "-Wall",
                            "-Wextra", "-Werror", "-I", str(temp),
                            str(ROOT / "tests/NuwaContainerArkFixture.c"), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
        xml = subprocess.run([str(exe), "--xml"], stdout=subprocess.PIPE, check=True).stdout
        assert xml == (b'<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC '
                       b'"-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">'
                       b'<plist version="1.0"><dict><key>-ActivationState</key><string>Activated</string>'
                       b'<key>-BrickState</key><false/><key>-BuildVersion</key><string>20H392</string>'
                       b'<key>-ProductVersion</key><string>16.7.16</string><key>-DataMigrationCompleted</key>'
                       b'<true/><key>-PreSydroDataMigrationCompleted</key><true/></dict></plist>')
        assert len(xml) == 452
        assert plistlib.loads(xml) == {
            "-ActivationState": "Activated", "-BrickState": False,
            "-BuildVersion": "20H392", "-ProductVersion": "16.7.16",
            "-DataMigrationCompleted": True, "-PreSydroDataMigrationCompleted": True,
        }


if __name__ == "__main__":
    main()
