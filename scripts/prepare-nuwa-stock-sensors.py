#!/usr/bin/env python3
"""Generate local SSCPACK1 sensor config C data for nuwa build output.

Reads stock configs strictly from local cache directories (default:
.cache/nuwa-stock-sensors/odm_extracted/config/ and sibling
vendor_extracted/sensors/) and packs them into an in-memory SSCPACK1 image
inside NuwaStockSensorsData.c (zero vendor binaries committed to Git).
"""
import argparse
import json
from pathlib import Path
import struct


def _build_sscpack1(entries: list[tuple[str, bytes | None]]) -> bytes:
    """Build SSCPACK1 matching package/sensors/SensorsPack.h."""
    # Deduplicate by path and sort byte-by-byte (UTF-8).
    by_path: dict[str, bytes | None] = {}
    for path, data in entries:
        by_path[path] = data
    sorted_items = sorted(by_path.items(), key=lambda kv: kv[0].encode('utf-8'))

    names_buf = bytearray()
    name_offs: list[int] = []
    for path, _ in sorted_items:
        name_offs.append(len(names_buf))
        names_buf += path.encode('utf-8') + b'\x00'

    data_start = 32 + 24 * len(sorted_items) + len(names_buf)
    table = bytearray()
    blob = bytearray()
    for (path, raw), noff in zip(sorted_items, name_offs):
        if raw is None:
            table += struct.pack('<QQII', 0, 0, noff, 1)  # SSP_DIRECTORY
        else:
            off = data_start + len(blob)
            blob += raw
            table += struct.pack('<QQII', off, len(raw), noff, 0)

    table_and_names = bytes(table) + bytes(names_buf)
    checksum = sum(table_and_names) & 0xFFFFFFFF
    total = 32 + len(table_and_names) + len(blob)
    hdr = struct.pack('<8sIIQII', b'SSCPACK1', len(sorted_items), len(names_buf), total, checksum, 0)
    return hdr + table_and_names + bytes(blob)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--cfg-dir', type=Path, required=True)
    ap.add_argument('--vendor-dir', type=Path, default=None)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()

    args.out.parent.mkdir(parents=True, exist_ok=True)
    entries: list[tuple[str, bytes | None]] = [
        ('/odm', None),
        ('/odm/etc', None),
        ('/odm/etc/sensors', None),
        ('/odm/etc/sensors/config', None),
        ('/vendor', None),
        ('/vendor/etc', None),
        ('/vendor/etc/sensors', None),
        ('/vendor/etc/sensors/config', None),
    ]
    odm_count = 0
    odm_bytes = 0
    if args.cfg_dir.is_dir():
        for p in sorted(args.cfg_dir.iterdir()):
            if p.is_file() and p.suffix == '.json' and p.stat().st_size > 0:
                raw = p.read_bytes()
                entries.append((f'/odm/etc/sensors/config/{p.name}', raw))
                odm_count += 1
                odm_bytes += len(raw)

    vendor_dir = args.vendor_dir
    if vendor_dir is None:
        cand = args.cfg_dir.parent.parent / 'vendor_extracted' / 'sensors'
        if cand.is_dir():
            vendor_dir = cand

    vendor_count = 0
    vendor_bytes = 0
    if vendor_dir is not None and vendor_dir.is_dir():
        for rel in ('sns_reg_config', 'hals.conf', 'config/chre_dynamic_sensors.json'):
            p = vendor_dir / rel
            if p.is_file() and p.stat().st_size > 0:
                raw = p.read_bytes()
                entries.append((f'/vendor/etc/sensors/{rel}', raw))
                vendor_count += 1
                vendor_bytes += len(raw)

    pack = _build_sscpack1(entries) if (odm_count or vendor_count) else b''

    lines = [
        '/* Generated locally by scripts/prepare-nuwa-stock-sensors.py - do not commit. */',
        '#include "NuwaStockSensors.h"',
        '',
        f'const uint32_t nuwa_stock_sensors_pack_size = {len(pack)}u;',
        'const uint8_t nuwa_stock_sensors_pack[] = {',
    ]
    if pack:
        for off in range(0, len(pack), 16):
            chunk = ', '.join(f'0x{b:02x}' for b in pack[off:off + 16])
            lines.append(f'    {chunk},')
    else:
        lines.append('    0x00,')
    lines.append('};')
    lines.append('')

    args.out.write_text('\n'.join(lines), encoding='utf-8')
    print(json.dumps({
        'available': bool(pack),
        'pack_bytes': len(pack),
        'files': odm_count,
        'bytes': odm_bytes,
        'vendor_files': vendor_count,
        'vendor_bytes': vendor_bytes,
    }))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
