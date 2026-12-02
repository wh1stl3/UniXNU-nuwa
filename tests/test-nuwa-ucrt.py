#!/usr/bin/env python3
"""Exercise the real UCRT VFS implementation; no kernel or image build."""
import argparse
import io
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
IDENTIFIER = "systemgroup.com.apple.mobileactivationd"
KEY = "MCMMetadataIdentifier"


def fixture_header(directory):
    # plistlib produces genuine binary plists; override only the string
    # encoding in one positive case to exercise an ASCII-valued UTF-16 object.
    class Utf16Writer(plistlib._BinaryPlistWriter):
        def _write_object(self, value):
            if isinstance(value, str) and value in (IDENTIFIER, KEY, "-BuildVersion", "20H392"):
                self._object_offsets[self._getrefnum(value)] = self._fp.tell()
                encoded = value.encode("utf-16be")
                self._write_size(0x60, len(encoded) // 2)
                self._fp.write(encoded)
            else:
                super()._write_object(value)

    def binary(value):
        return plistlib.dumps(value, fmt=plistlib.FMT_BINARY, sort_keys=False)

    data = {KEY: IDENTIFIER, "Extra": ["supported", 42, True, b"data"]}
    stream = io.BytesIO()
    Utf16Writer(stream, sort_keys=False, skipkeys=False).write(data)
    utf16 = stream.getvalue()
    assert plistlib.loads(utf16) == data
    ark_values = {
        "-BuildVersion": "20H392",
        "-ProductVersion": "16.7.16",
        "-ActivationState": "Activated",
    }
    stream = io.BytesIO()
    Utf16Writer(stream, sort_keys=False, skipkeys=False).write(ark_values)
    ark_utf16 = stream.getvalue()
    assert plistlib.loads(ark_utf16) == ark_values

    # Two root keys referencing the same string are ambiguous, even if both
    # values happen to agree. This mutation is deliberately not a valid dict.
    duplicate = bytearray(binary({KEY: IDENTIFIER, "Other": "something"}))
    trailer = duplicate[-32:]
    offsize, refsize = trailer[6:8]
    top = int.from_bytes(trailer[16:24], "big")
    table = int.from_bytes(trailer[24:32], "big")
    root = int.from_bytes(duplicate[table + top * offsize:
                                    table + (top + 1) * offsize], "big")
    assert duplicate[root] == 0xD2 and refsize == 1
    duplicate[root + 2] = duplicate[root + 1]

    invalid_ref = bytearray(binary({KEY: IDENTIFIER, "Other": "something"}))
    invalid_ref[root + 3] = 0xff  # first root value reference
    duplicate_offset = bytearray(binary({KEY: IDENTIFIER, "Other": "something"}))
    duplicate_offset[table + offsize:table + 2 * offsize] = duplicate_offset[table:table + offsize]
    cycle = bytearray(binary({KEY: IDENTIFIER, "Other": "something"}))
    cycle[root + 4] = top  # second root value points back to the root
    limit = next(binary({KEY: IDENTIFIER, "padding": b"x" * n}) for n in range(3800, 4097)
                 if len(binary({KEY: IDENTIFIER, "padding": b"x" * n})) == 4096)
    fixtures = {
        "ascii": binary(data),
        "utf16": utf16,
        "limit": limit,
        "prefix": binary({KEY: "other." + IDENTIFIER}),
        "suffix": binary({KEY: IDENTIFIER + "-test"}),
        "unrelated": binary({KEY: "unrelated", "Other": IDENTIFIER}),
        "other_key": binary({"other." + KEY: IDENTIFIER, KEY: "unrelated"}),
        "suffix_key": binary({KEY + "-test": IDENTIFIER, KEY: "unrelated"}),
        "nested": binary({KEY: "unrelated", "nested": {KEY: IDENTIFIER}}),
        "missing_key": binary({"Other": IDENTIFIER}),
        "wrong_type": binary({KEY: IDENTIFIER.encode()}),
        "duplicate_key": duplicate,
        "invalid_ref": invalid_ref,
        "duplicate_offset": duplicate_offset,
        "cycle": cycle,
        "non_dict": binary([KEY, IDENTIFIER]),
        "ark_values": binary(ark_values),
        "ark_utf16": ark_utf16,
        "ark_partial": binary({
            "-BuildVersion": 17,
            "-ProductVersion": "",
            "nested": {"-ActivationState": "not-top-level"},
        }),
        "ark_long": binary({"-ActivationState": "A" * 32}),
    }
    header = []
    for name, contents in fixtures.items():
        assert len(contents) <= 4096
        header.append(f"static const unsigned char plist_{name}[] = {{")
        header.extend("  " + ", ".join(f"0x{v:02x}" for v in contents[i:i + 16]) + ","
                      for i in range(0, len(contents), 16))
        header.append("};")
    (directory / "NuwaUcrtPlistFixtures.h").write_text("\n".join(header) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true",
                        help="run host fixture with ASan and UBSan")
    args = parser.parse_args()
    code = (ROOT / "package/nuwa-data/NuwaContainerUcrt.h").read_text()
    for forbidden in ("vnode_open(", "VNOP_OPEN(", "VNOP_WRITE(", "UIO_WRITE",
                      "nuwa_ucrt_mkdir(", "vn_create(", "namei("):
        assert forbidden not in code, forbidden
    mount = (ROOT / "package/nuwa-data/nuwa_data_mount.c").read_text()
    assert mount.index("if (!nuwa_data_verify_result)") < mount.index("nuwa_container_capture(vp)")
    snapshot = (ROOT / "package/nuwa-data/NuwaContainerSnapshot.h").read_text()
    assert "NUWA_UCRT_VISIT(parent, name, length, isdir, ctx)" in snapshot
    assert "NUWA_UCRT_FINISH(ctx, nuwa_sgd.error, nuwa_sgd.truncated,\n" \
           "\t    &nuwa_sgd.budget_used, NUWA_SGD_LIMIT)" in snapshot
    assert "#define NUWA_UCRT_VISIT nuwa_ucrt_visit" in mount
    assert "#define NUWA_UCRT_FINISH nuwa_ucrt_finish" in mount
    assert "__atomic_compare_exchange_n(&nuwa_container_claim" in snapshot
    with tempfile.TemporaryDirectory(prefix="nuwa-ucrt-") as directory:
        temp = Path(directory)
        fixture_header(temp)
        exe = temp / "ucrt-fixture"
        flags = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
                 if args.sanitize else ["-O2"])
        # WSL ASan/PIE can SIGSEGV during runtime initialization even for hello.c.
        if args.sanitize and sys.platform.startswith("linux"):
            flags.append("-no-pie")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", *flags, "-Wall",
                        "-Wextra", "-Werror", "-I", str(temp),
                        str(ROOT / "tests/NuwaContainerUcrtFixture.c"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
