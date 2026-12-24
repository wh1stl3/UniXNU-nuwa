#!/usr/bin/env python3
"""Generate local CS35L41 Halo DSP firmware C data for nuwa build output.

Reads proprietary firmware strictly from a local cache directory (default:
.cache/nuwa-stock-audio/) and never writes firmware bytes into Git. If the
cache directory or required files are absent, emits an available=0 stub so
AudioProbe cleanly falls back to DSP bypass mode.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

MEMORY = {
    5: (0x2800000, 0x8000, 4),
    6: (0x3400000, 0x1ff8, 4),
    0x10: (0x3800000, 0x4fec, 5),
    0x11: (0x2000000, 0x6000, 3),
    0x12: (0x2c00000, 0x17f4, 3),
}

def sha(data):
    return hashlib.sha256(data).hexdigest()

class Reader:
    def __init__(self, data):
        self.data = data
        self.pos = 0
    def take(self, n):
        if n < 0 or self.pos + n > len(self.data):
            raise ValueError('truncated WMFW/WMDR record')
        out = self.data[self.pos:self.pos + n]
        self.pos += n
        return out
    def words(self, count=1):
        return struct.unpack('<' + 'I' * count, self.take(4 * count))
    def done(self):
        if self.pos != len(self.data):
            raise ValueError('trailing WMFW/WMDR bytes')

def register(kind, words, size):
    base, span, stride = MEMORY[kind]
    offset = words * stride
    if kind in (0x11, 0x12):
        offset &= ~3
    if (offset % 4) or (size % 4) or offset > span or size > span - offset:
        raise ValueError('HALO memory bounds')
    return base + offset

def parse_string(r, size):
    length = int.from_bytes(r.take(size), 'little')
    body = r.take(length)
    r.take(-(length + size) % 4)
    return body.decode('ascii')

def parse_controls(data):
    r, result = Reader(data), []
    algorithm, = r.words()
    parse_string(r, 1)
    parse_string(r, 2)
    count, = r.words()
    for _ in range(count):
        offset, kind, size = struct.unpack('<HHI', r.take(8))
        c = Reader(r.take(size))
        short = parse_string(c, 1)
        parse_string(c, 1)
        parse_string(c, 2)
        _ctl_type, _flags, length = struct.unpack('<HHI', c.take(8))
        c.done()
        if kind in (5, 6) and 0 < length <= 65536:
            result.append(dict(algorithm=algorithm, name=short, words=offset, kind=kind, bytes=length))
    r.done()
    return result

def parse_firmware(data):
    r = Reader(data)
    if r.take(4) != b'WMFW':
        raise ValueError('WMFW magic')
    header, = r.words()
    _rev, core, ver = struct.unpack('<HBB', r.take(4))
    if header != 40 or core != 4 or ver != 3:
        raise ValueError(f'unsupported WMFW header={header} core={core} ver={ver}')
    xm, ym, pm, zm = r.words(4)
    if not (0 < xm <= 8192 and 0 < ym <= 2048 and 0 < pm <= 5115 and zm == 0):
        raise ValueError('WMFW memory sizes')
    r.take(12)
    segments, metadata = [], []
    while r.pos < len(data):
        offset, length = r.words(2)
        kind, words = offset >> 24, offset & 0xffffff
        body = r.take(length)
        if kind in MEMORY:
            segments.append(dict(register=register(kind, words, length), data=body))
        elif kind == 0xf2:
            metadata.extend(parse_controls(body))
        elif kind not in (0xfe, 0xff):
            raise ValueError(f'unsupported WMFW region 0x{kind:x}')
    r.done()
    return dict(segments=segments, controls=metadata)

def parse_coefficients(data):
    r, result = Reader(data), []
    if r.take(4) != b'WMDR':
        raise ValueError('WMDR magic')
    header, = r.words()
    ver, core = r.take(4), r.take(4)
    if header != 16 or ver[3] != 1 or core[3] != 4:
        raise ValueError('WMDR header')
    while r.pos < len(data):
        offset, kind, algorithm, version, _rate, size = struct.unpack('<HHIIII', r.take(20))
        body = r.take(size)
        r.take(-size % 4)
        if kind in MEMORY and kind != 0x10 and algorithm and size and not (size % 4) and not (offset % 4):
            result.append(dict(kind=kind, offset=offset, algorithm=algorithm, version=version, data=body))
        elif kind not in (0xfe00, 0xff00, 0xfc00):
            raise ValueError(f'unsupported WMDR type 0x{kind:x}')
    r.done()
    return result

def generate(fw_dir: Path, out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    c_path = out_dir / 'NuwaStockAudioData.c'
    preamble = '/* Generated local CS35L41 Halo DSP data. Build output only; never commit. */\n#include "NuwaStockAudio.h"\n'
    wmfw_p = fw_dir / 'cs35l41-dsp1-spk-prot.wmfw'
    b_p = fw_dir / 'B-cs35l41-dsp1-spk-prot.bin'
    t_p = fw_dir / 'T-cs35l41-dsp1-spk-prot.bin'
    if not (wmfw_p.is_file() and b_p.is_file() and t_p.is_file()):
        c_path.write_text(preamble + 'const NuwaStockAudio nuwa_stock_audio = {0};\n')
        return dict(available=False, out=str(c_path))
    fw = parse_firmware(wmfw_p.read_bytes())
    co_b = parse_coefficients(b_p.read_bytes())
    co_t = parse_coefficients(t_p.read_bytes())
    ro = '__attribute__((section("__DATA_CONST,__const"))) '
    lines, cache, str_cache = [preamble], {}, {}
    def blob(data):
        d = sha(data)
        if d not in cache:
            sym = f'nuwa_fw_bytes_{len(cache)}'
            cache[d] = sym
            rows = '\n'.join(','.join(str(x) for x in data[i:i+32]) + ',' for i in range(0, len(data), 32))
            lines.append(f'static const uint8_t {sym}[] {ro}= {{\n{rows}\n}};\n')
        return cache[d]
    def cstr(text):
        if text not in str_cache:
            sym = f'nuwa_fw_str_{len(str_cache)}'
            str_cache[text] = sym
            lines.append(f'static const char {sym}[] {ro}= {json.dumps(text)};\n')
        return str_cache[text]
    segs = [f'{{{s["register"]}u,{len(s["data"])}u,{blob(s["data"])}}}' for s in fw['segments']]
    lines.append(f'static const Cs35FirmwareSegment nuwa_fw_segs[] {ro}= {{' + ','.join(segs) + '};\n')
    for label, co in (('B', co_b), ('T', co_t)):
        recs = [f'{{{c["kind"]}u,{c["offset"]}u,{c["algorithm"]}u,{c["version"]}u,{len(c["data"])}u,{blob(c["data"])}}}' for c in co]
        lines.append(f'static const Cs35Coefficient nuwa_co_{label}[] {ro}= {{' + ','.join(recs) + '};\n')
    ctls = [f'{{{c["algorithm"]}u,{c["kind"]}u,{c["words"]}u,{c["bytes"]}u,{cstr(c["name"])}}}' for c in fw['controls']]
    lines.append(f'static const Cs35Control nuwa_fw_ctls[] {ro}= {{' + ','.join(ctls) + '};\n')
    lines.append(
        f'const NuwaStockAudio nuwa_stock_audio {ro}= {{\n'
        f'  1u, nuwa_fw_segs, {len(segs)}u, nuwa_fw_ctls, {len(ctls)}u,\n'
        f'  {{ {{nuwa_co_B, {len(co_b)}u, 1u}}, {{nuwa_co_T, {len(co_t)}u, 0u}} }}\n'
        f'}};\n'
    )
    c_path.write_text(''.join(lines))
    return dict(available=True, out=str(c_path), segments=len(segs), controls=len(ctls), co_b=len(co_b), co_t=len(co_t))

if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--fw-dir', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    print(json.dumps(generate(args.fw_dir, args.out)))
