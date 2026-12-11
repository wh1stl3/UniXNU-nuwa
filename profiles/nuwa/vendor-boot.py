#!/usr/bin/env python3
"""Pack 96 MiB vendor_boot.img from stock vendor_boot_b.img and payload.img."""

import argparse
import hashlib
import json
from pathlib import Path
import sys


DEVICE = Path(__file__).resolve().parents[2]
BASE = DEVICE.parent.parent / "UniXNU"
STOCK = DEVICE / "out/apple-inputs/vendor_boot_b.img"


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def build(payload_dir, output):
    output.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(BASE / "scripts"))
    from unixnu import vendor_boot

    stock_bytes = STOCK.read_bytes()
    payload_bytes = (payload_dir / "payload.img").read_bytes()
    parts = vendor_boot.parse(stock_bytes)
    image_bytes, layout = vendor_boot.pack(parts, payload_bytes, ramdisk_address=0x01000000)

    out_img = output / "vendor_boot.img"
    out_img.write_bytes(image_bytes)
    record = {
        "scope": "nuwa-vendor-boot",
        "vendor_boot_sha256": sha256_bytes(image_bytes),
        "vendor_boot_bytes": len(image_bytes),
        "stock_sha256": sha256_bytes(stock_bytes),
        "payload_sha256": sha256_bytes(payload_bytes),
        "layout": layout,
    }
    (output / "vendor_boot.json").write_text(json.dumps(record, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--payload", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.payload[0].parent.resolve(), args.output.resolve())


if __name__ == "__main__":
    main()
