#!/usr/bin/env python3
"""Stage nuwaPkg firmware FD, DTB, and DarwinBoot EFI loader."""

import argparse
from pathlib import Path
import shutil


DEVICE = Path(__file__).resolve().parents[2]
WORKSPACE = DEVICE.parent
UEFI = WORKSPACE / "uefi-nuwa"
FD = UEFI / "Build/nuwaPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"
DTB = UEFI / "Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb"
LOADER = DEVICE / "out/apple-inputs/boot-stage12-v4-r4.img"


def build(output):
    output.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(FD, output / "SILICIUM_UEFI.fd")
    shutil.copyfile(DTB, output / "sm8550-xiaomi-nuwa.dtb")
    shutil.copyfile(LOADER, output / "boot-loader.img")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    build(parser.parse_args().output.resolve())


if __name__ == "__main__":
    main()
