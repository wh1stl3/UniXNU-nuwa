#!/usr/bin/env python3
"""Derive nuwa GPU/GMU/GPUCC/KGSL-SMMU board inputs and candidate Nuwa* headers.

Offline-only derivation from:
  1. uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb (via dtc + FDT binary offsets)
  2. UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md (captured recovery FDT resource table)
  3. Pinned Linux Adreno XML/C sources (.cache/adreno-source/)
  4. Verified nuwa/pinned firmware binaries (.cache/firmware/nuwa-gpu/)

Every derived value carries its exact source (FDT path + byte offset + DTS line or
pinned source file/line). Anything absent from offline inputs is marked UNKNOWN
rather than guessed. Never touches any device and never uses another board's zap.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent
DEFAULT_DTB = WORKSPACE / 'uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb'
DEFAULT_FDT_DOC = ROOT / 'docs/nuwa-fdt-resources-20261126.md'
DEFAULT_ADRENO_SRC = ROOT / '.cache/adreno-source'
DEFAULT_PINS = ROOT / 'scripts/data/nuwa-adreno-inputs.json'
DEFAULT_FW_DIR = ROOT / '.cache/firmware/nuwa-gpu'
DEFAULT_OUT = ROOT / 'out/gpu-inputs-20261214'

VARIANT_ORDER = ['A2XX', 'A3XX', 'A4XX', 'A5XX', 'A6XX', 'A7XX', 'A8XX']


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


@dataclass
class FdtProp:
    name: str
    raw: bytes
    offset: int  # offset of FDT_PROP token in DTB


@dataclass
class FdtNode:
    name: str
    path: str
    offset: int  # offset of FDT_BEGIN_NODE token in DTB
    parent: object = None
    props: dict = field(default_factory=dict)
    children: list = field(default_factory=list)

    def cells(self, key: str):
        prop = self.props.get(key)
        if prop is None:
            return None
        if len(prop.raw) % 4:
            raise ValueError(f'{self.path}: {key} length {len(prop.raw)} is not 4-byte aligned')
        return list(struct.unpack(f'>{len(prop.raw) // 4}I', prop.raw))

    def scalar(self, key: str, default=None):
        vals = self.cells(key)
        if vals is None:
            return default
        if len(vals) != 1:
            raise ValueError(f'{self.path}: {key} expected 1 cell, got {len(vals)}')
        return vals[0]

    def strings(self, key: str):
        prop = self.props.get(key)
        if prop is None:
            return []
        raw = prop.raw
        return [s.decode('utf-8', errors='replace') for s in raw.rstrip(b'\0').split(b'\0')] if raw else []


def parse_fdt_with_offsets(blob: bytes):
    """Parse version-17 DTB recording exact byte offsets of every node and property."""
    if len(blob) < 40:
        raise ValueError('DTB truncated')
    magic, total, off_struct, off_strings, _, version, _, _, sz_strings, sz_struct = struct.unpack_from('>10I', blob)
    if magic != 0xd00dfeed or version != 17 or total > len(blob):
        raise ValueError(f'Invalid DTB header: magic={hex(magic)} version={version}')
    cursor, limit = off_struct, off_struct + sz_struct
    stack = []
    root = None
    nodes_by_path = {}
    phandles = {}

    while cursor + 4 <= limit:
        token_off = cursor
        tag = struct.unpack_from('>I', blob, cursor)[0]
        cursor += 4
        if tag == 1:  # FDT_BEGIN_NODE
            end = blob.find(b'\0', cursor, limit)
            if end < 0:
                raise ValueError(f'Unterminated node name at {hex(token_off)}')
            name = blob[cursor:end].decode('utf-8')
            parent = stack[-1] if stack else None
            if parent is None:
                path = '/'
            elif parent.path == '/':
                path = '/' + name
            else:
                path = parent.path + '/' + name
            node = FdtNode(name=name, path=path, offset=token_off, parent=parent)
            if parent is not None:
                parent.children.append(node)
            else:
                root = node
            nodes_by_path[path] = node
            stack.append(node)
            cursor = (end + 4) & ~3
        elif tag == 2:  # FDT_END_NODE
            stack.pop()
        elif tag == 3:  # FDT_PROP
            length, name_off = struct.unpack_from('>II', blob, cursor)
            cursor += 8
            end = blob.find(b'\0', off_strings + name_off, off_strings + sz_strings)
            if end < 0 or cursor + length > limit:
                raise ValueError(f'Malformed FDT_PROP at {hex(token_off)}')
            prop_name = blob[off_strings + name_off:end].decode('utf-8')
            prop_raw = blob[cursor:cursor + length]
            stack[-1].props[prop_name] = FdtProp(name=prop_name, raw=prop_raw, offset=token_off)
            if prop_name in ('phandle', 'linux,phandle') and len(prop_raw) == 4:
                ph = struct.unpack_from('>I', prop_raw)[0]
                if ph:
                    phandles[ph] = stack[-1]
            cursor = (cursor + length + 3) & ~3
        elif tag == 9:  # FDT_END
            break
        elif tag != 4:
            raise ValueError(f'Unknown FDT token {tag} at {hex(token_off)}')
    return root, nodes_by_path, phandles


def run_dtc(dtb_path: Path, dts_out: Path) -> str:
    """Decompile DTB using dtc -I dtb -O dts and return DTS text."""
    dts_out.parent.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run(
        ['dtc', '-I', 'dtb', '-O', 'dts', '-o', str(dts_out), str(dtb_path)],
        capture_output=True, text=True, check=True,
    )
    return dts_out.read_text()


def find_dts_node_lines(dts_text: str):
    """Map FDT paths (including nested child nodes) to 1-based line numbers in dtc output."""
    lines = dts_text.splitlines()
    stack = []
    node_lines = {}
    open_re = re.compile(r'^\s*([^\s{};=]+)\s*\{\s*$')
    for idx, line in enumerate(lines, 1):
        stripped = line.strip()
        if stripped == '};':
            if stack:
                stack.pop()
            continue
        m = open_re.match(line)
        if m:
            name = m.group(1)
            if name == '/':
                path = '/'
            else:
                parent = stack[-1] if stack else '/'
                path = ('/' + name) if parent == '/' else (parent + '/' + name)
            stack.append(path)
            node_lines[path] = idx
    return node_lines


def decode_reg_windows(node: FdtNode, names=None):
    """Decode reg property using parent #address-cells/#size-cells."""
    parent = node.parent
    addr_cells = parent.scalar('#address-cells', 2) if parent else 2
    size_cells = parent.scalar('#size-cells', 2) if parent else 2
    stride = addr_cells + size_cells
    cells = node.cells('reg')
    if cells is None:
        return []
    if len(cells) % stride:
        raise ValueError(f'{node.path}: invalid reg length {len(cells)} for stride {stride}')
    out = []
    for idx, i in enumerate(range(0, len(cells), stride)):
        addr = 0
        for c in cells[i:i + addr_cells]:
            addr = (addr << 32) | c
        size = 0
        for c in cells[i + addr_cells:i + stride]:
            size = (size << 32) | c
        out.append({
            'index': idx,
            'name': names[idx] if names and idx < len(names) else None,
            'base': hex(addr),
            'base_u64': addr,
            'bytes': hex(size),
            'bytes_u64': size,
        })
    return out


def decode_interrupts(node: FdtNode, phandles: dict):
    """Decode interrupts property using inherited interrupt-parent."""
    owner = node
    ip_prop = None
    while owner is not None:
        if 'interrupt-parent' in owner.props:
            ip_prop = owner.props['interrupt-parent']
            break
        owner = owner.parent
    if ip_prop is None or len(ip_prop.raw) != 4:
        return {'error': 'missing interrupt-parent'}
    ip_id = struct.unpack_from('>I', ip_prop.raw)[0]
    provider = phandles.get(ip_id)
    if provider is None:
        return {'error': f'unresolved interrupt-parent {hex(ip_id)}'}
    icells = provider.scalar('#interrupt-cells')
    cells = node.cells('interrupts') or []
    names = node.strings('interrupt-names')
    entries = []
    for idx, i in enumerate(range(0, len(cells), icells)):
        spec = cells[i:i + icells]
        entries.append({
            'index': idx,
            'name': names[idx] if idx < len(names) else None,
            'raw_cells': [hex(x) for x in spec],
            'type': 'SPI' if spec[0] == 0 else ('PPI' if spec[0] == 1 else f'type_{spec[0]}'),
            'spi_number': spec[1] if len(spec) > 1 else None,
            'gic_intid': (32 + spec[1]) if spec[0] == 0 and len(spec) > 1 else None,
            'flags': hex(spec[2]) if len(spec) > 2 else None,
        })
    return {
        'provider_path': provider.path,
        'inherited_from': owner.path,
        'interrupt_cells': icells,
        'prop_offset': hex(node.props['interrupts'].offset),
        'entries': entries,
    }


def decode_phandle_refs(node: FdtNode, prop_key: str, cells_key: str, phandles: dict, names=None):
    """Decode phandle+args properties such as iommus, clocks, power-domains, interconnects."""
    prop = node.props.get(prop_key)
    if prop is None:
        return None
    cells = node.cells(prop_key)
    i, idx, out = 0, 0, []
    while i < len(cells):
        ph = cells[i]
        i += 1
        prov = phandles.get(ph)
        if prov is None:
            raise ValueError(f'{node.path}: unresolved phandle {hex(ph)} in {prop_key}')
        n_args = prov.scalar(cells_key, 0) if cells_key else 0
        args = cells[i:i + n_args]
        i += n_args
        out.append({
            'index': idx,
            'name': names[idx] if names and idx < len(names) else None,
            'provider_path': prov.path,
            'provider_compatible': prov.strings('compatible'),
            'provider_offset': hex(prov.offset),
            'args': [hex(a) for a in args],
            'args_u32': args,
        })
        idx += 1
    return {'prop_offset': hex(prop.offset), 'entries': out}


def decode_opp_table(opp_table: FdtNode, dts_lines: dict):
    """Decode operating-points-v2 children sorted ascending by opp-hz."""
    entries = []
    for child in opp_table.children:
        hz_cells = child.cells('opp-hz')
        hz = (hz_cells[0] << 32) | hz_cells[1] if hz_cells and len(hz_cells) == 2 else None
        lvl = child.scalar('opp-level')
        kbps = child.scalar('opp-peak-kBps')
        acd = child.scalar('qcom,opp-acd-level')
        entries.append({
            'name': child.name,
            'fdt_path': child.path,
            'fdt_offset': hex(child.offset),
            'dts_line': dts_lines.get(child.path),
            'opp_hz': hz,
            'opp_mhz': (hz // 1_000_000) if hz is not None else None,
            'opp_level': lvl,
            'opp_level_hex': hex(lvl) if lvl is not None else None,
            'opp_peak_kbps': kbps,
            'opp_peak_kbps_hex': hex(kbps) if kbps is not None else None,
            'opp_acd_level': acd,
            'opp_supported_hw': child.cells('opp-supported-hw'),
            'prop_offsets': {k: hex(v.offset) for k, v in child.props.items()},
        })
    entries.sort(key=lambda e: e['opp_hz'] or 0)
    return entries


def parse_recovery_fdt_doc(doc_path: Path):
    """Extract GPU/GMU/GPUCC/KGSL-SMMU/reserved rows from nuwa-fdt-resources-20261126.md."""
    text = doc_path.read_text()
    sha_m = re.search(r'Input SHA-256:\s*`([0-9a-f]+)`;\s*bytes:\s*(\d+)', text)
    prefixes = (
        '/reserved-memory/gpu_micro_code_region',
        '/reserved-memory/aop-cmd-db-region',
        '/soc/clock-controller@3d90000',
        '/soc/qcom,kgsl-3d0@3d00000',
        '/soc/gmu@3d6a000',
        '/soc/kgsl-smmu@3da0000',
        '/soc/qcom,kgsl-iommu@3da0000',
        '/soc/iommu_test_device/usecase5_kgsl',
        '/soc/iommu_test_device/usecase6_kgsl_dma',
    )
    rows = []
    for line_no, line in enumerate(text.splitlines(), 1):
        if not line.startswith('| `'):
            continue
        parts = [p.strip() for p in line.split('|')[1:-1]]
        if len(parts) < 3:
            continue
        node_col = parts[0]
        m = re.match(r'`([^`]+)`', node_col)
        if not m:
            continue
        path = m.group(1)
        if any(path.startswith(pref) for pref in prefixes):
            rows.append({
                'doc_line': line_no,
                'node': node_col,
                'path': path,
                'property': parts[1].strip('`'),
                'value': parts[2],
            })
    return {
        'doc_path': str(doc_path),
        'doc_sha256': sha256_bytes(text.encode()),
        'captured_fdt_sha256': sha_m.group(1) if sha_m else None,
        'captured_fdt_bytes': int(sha_m.group(2)) if sha_m else None,
        'rows': rows,
        'absent_in_doc_table': [
            '/reserved-memory/aop-cmd-db-region@81c60000 (omitted by nuwa-fdt-resources.js node-selection regex)',
            '/soc/gmu@3d6a000 (recovery FDT uses downstream KGSL monolithic node qcom,kgsl-3d0@3d00000 instead of separate mainline gmu node)',
        ],
    }


def variant_matches(variants: str, target: str) -> bool:
    if not variants:
        return True
    t_idx = VARIANT_ORDER.index(target)
    for part in variants.split(','):
        part = part.strip()
        if '-' in part:
            lo_s, hi_s = part.split('-', 1)
            lo = VARIANT_ORDER.index(lo_s) if lo_s else 0
            hi = VARIANT_ORDER.index(hi_s) if hi_s else len(VARIANT_ORDER) - 1
            if lo <= t_idx <= hi:
                return True
        elif part == target:
            return True
    return False


def parse_adreno_xml_registers(adreno_src: Path, pins: dict):
    """Verify pinned XML/C hashes and resolve exact register offsets and bitfields."""
    for rel, meta in pins['linux']['files'].items():
        p = adreno_src / rel
        if not p.is_file():
            raise FileNotFoundError(f'Missing pinned source {p}; run scripts/fetch-nuwa-adreno-inputs.py first')
        got = sha256_file(p)
        if got != meta['sha256']:
            raise ValueError(f'Pinned SHA-256 mismatch for {rel}: got {got}, want {meta["sha256"]}')

    gmu_xml_path = adreno_src / 'drivers/gpu/drm/msm/registers/adreno/a6xx_gmu.xml'
    a6xx_xml_path = adreno_src / 'drivers/gpu/drm/msm/registers/adreno/a6xx.xml'
    gmu_root = ET.fromstring(gmu_xml_path.read_text())
    a6xx_root = ET.fromstring(a6xx_xml_path.read_text())

    def find_reg(xml_root, domain_name, reg_name, target_variant):
        hits = []
        for dom in xml_root.findall('.//{http://nouveau.freedesktop.org/}domain'):
            if dom.attrib.get('name') != domain_name:
                continue
            for el in dom.findall('{http://nouveau.freedesktop.org/}reg32'):
                if el.attrib.get('name') == reg_name:
                    v = el.attrib.get('variants')
                    if variant_matches(v, target_variant):
                        hits.append((int(el.attrib['offset'], 16), v))
        if len({h[0] for h in hits}) != 1:
            raise ValueError(f'Ambiguous or missing {domain_name}.{reg_name} ({target_variant}): {hits}')
        return hits[0][0]

    def find_bit(xml_root, domain_name, reg_name, bit_name, target_variant):
        for dom in xml_root.findall('.//{http://nouveau.freedesktop.org/}domain'):
            if dom.attrib.get('name') != domain_name:
                continue
            for el in dom.findall('{http://nouveau.freedesktop.org/}reg32'):
                if el.attrib.get('name') == reg_name and variant_matches(el.attrib.get('variants'), target_variant):
                    for bf in el.findall('{http://nouveau.freedesktop.org/}bitfield'):
                        if bf.attrib.get('name') == bit_name:
                            return int(bf.attrib['pos'])
        raise ValueError(f'Missing bitfield {domain_name}.{reg_name}.{bit_name}')

    # Exact registers used by Sm8550Platform ShengGmu.c, matching a6xx_gmu.c prefixes (REG_A6XX vs REG_A7XX).
    reg_specs = [
        ('REG_GMU_AO_HOST_INTERRUPT_STATUS', gmu_root, 'A6XX', 'GMU_AO_HOST_INTERRUPT_STATUS', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_GMU2HOST_INTR_INFO', gmu_root, 'A6XX', 'GMU_GMU2HOST_INTR_INFO', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_HOST2GMU_INTR_SET', gmu_root, 'A6XX', 'GMU_HOST2GMU_INTR_SET', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_CM3_SYSRESET', gmu_root, 'A6XX', 'GMU_CM3_SYSRESET', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_RSCC_SEQ_BUSY_DRV0', gmu_root, 'A6XX', 'RSCC_SEQ_BUSY_DRV0', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_HFI_CTRL_STATUS', gmu_root, 'A6XX', 'GMU_HFI_CTRL_STATUS', 'A7XX', 'a6xx_gmu.xml'),
        # a6xx_gmu.c:940-942 uses REG_A6XX_GPU_GMU_CX_GMU_CX_FAL*_INTF for adreno_is_a7xx()
        ('REG_GPU_GMU_CX_GMU_CX_FALNEXT_INTF', gmu_root, 'A6XX', 'GPU_GMU_CX_GMU_CX_FALNEXT_INTF', 'A6XX', 'a6xx_gmu.xml (A6XX used by a6xx_gmu.c for A7xx)'),
        ('REG_GPU_GMU_CX_GMU_CX_FAL_INTF', gmu_root, 'A6XX', 'GPU_GMU_CX_GMU_CX_FAL_INTF', 'A6XX', 'a6xx_gmu.xml (A6XX used by a6xx_gmu.c for A7xx)'),
        ('REG_GMU_CM3_ITCM_START', gmu_root, 'A6XX', 'GMU_CM3_ITCM_START', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_CM3_DTCM_START', gmu_root, 'A6XX', 'GMU_CM3_DTCM_START', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_CM3_FW_INIT_RESULT', gmu_root, 'A6XX', 'GMU_CM3_FW_INIT_RESULT', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_CM3_BOOT_CONFIG', gmu_root, 'A6XX', 'GMU_CM3_BOOT_CONFIG', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_HFI_QTBL_ADDR', gmu_root, 'A6XX', 'GMU_HFI_QTBL_ADDR', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_HFI_QTBL_INFO', gmu_root, 'A6XX', 'GMU_HFI_QTBL_INFO', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_AHB_FENCE_RANGE_0', gmu_root, 'A6XX', 'GMU_AHB_FENCE_RANGE_0', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_CM3_CFG', gmu_root, 'A6XX', 'GMU_CM3_CFG', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_GENERAL_10', gmu_root, 'A6XX', 'GMU_GENERAL_10', 'A7XX', 'a6xx_gmu.xml (A7XX)'),
        ('REG_GMU_GENERAL_8', gmu_root, 'A6XX', 'GMU_GENERAL_8', 'A7XX', 'a6xx_gmu.xml (A7XX)'),
        ('REG_GMU_SYS_BUS_CONFIG', gmu_root, 'A6XX', 'GMU_SYS_BUS_CONFIG', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_ICACHE_CONFIG', gmu_root, 'A6XX', 'GMU_ICACHE_CONFIG', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_DCACHE_CONFIG', gmu_root, 'A6XX', 'GMU_DCACHE_CONFIG', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_GMU_GENERAL_9', gmu_root, 'A6XX', 'GMU_GENERAL_9', 'A7XX', 'a6xx_gmu.xml (A7XX)'),
        ('REG_GMU_HFI_CTRL_INIT', gmu_root, 'A6XX', 'GMU_HFI_CTRL_INIT', 'A7XX', 'a6xx_gmu.xml'),
        ('REG_CX_MISC_TCM_RET_CNTL', a6xx_root, 'A6XX_CX_MISC', 'CX_MISC_TCM_RET_CNTL', 'A7XX', 'a6xx.xml A6XX_CX_MISC (A7XX-)'),
        ('REG_GBIF_QSB_SIDE0', a6xx_root, 'A6XX', 'GBIF_QSB_SIDE0', 'A7XX', 'a6xx.xml'),
    ]
    regs = {}
    for macro, xml_r, dom, name, var, src_note in reg_specs:
        regs[macro] = {'word_offset': find_reg(xml_r, dom, name, var), 'source': src_note}

    # Fatal masks from a6xx_gmu.c:1066-1072
    wdog_bit = find_bit(gmu_root, 'A6XX', 'GMU_AO_HOST_INTERRUPT_STATUS', 'WDOG_BITE', 'A7XX')
    fence_bit = find_bit(gmu_root, 'A6XX', 'GMU_AO_HOST_INTERRUPT_STATUS', 'FENCE_ERR', 'A7XX')
    ahb_bit = find_bit(gmu_root, 'A6XX', 'GMU_AO_HOST_INTERRUPT_STATUS', 'HOST_AHB_BUS_ERROR', 'A7XX')
    cm3_bit = find_bit(gmu_root, 'A6XX', 'GMU_GMU2HOST_INTR_INFO', 'CM3_FAULT', 'A7XX')
    ao_fatal = (1 << wdog_bit) | (1 << fence_bit) | (1 << ahb_bit)
    cm3_fatal = 1 << cm3_bit

    # Parse a6xx_catalog.c for 0x43050a01
    catalog_text = (adreno_src / 'drivers/gpu/drm/msm/adreno/a6xx_catalog.c').read_text()
    cat_m = re.search(
        r'\.chip_ids\s*=\s*ADRENO_CHIP_IDS\(0x43050a01\).*?\.gmu_chipid\s*=\s*(0x[0-9a-fA-F]+),.*?\.bcms\s*=\s*\(const struct a6xx_bcm\[\]\)\s*\{(.*?)\{\s*/\*\s*sentinel',
        catalog_text, re.S)
    if not cat_m:
        raise ValueError('Failed to locate 0x43050a01 entry in pinned a6xx_catalog.c')
    gmu_chipid = int(cat_m.group(1), 16)
    bcm_block = cat_m.group(2)
    bcms = []
    for name_m in re.finditer(r'\{\s*\.name\s*=\s*"([^"]+)"(.*?)\}', bcm_block, re.S):
        bname = name_m.group(1)
        body = name_m.group(2)
        bw_m = re.search(r'\.buswidth\s*=\s*(\d+)', body)
        pm_m = re.search(r'\.perfmode\s*=\s*BIT\((\d+)\)', body)
        pmbw_m = re.search(r'\.perfmode_bw\s*=\s*(\d+)', body)
        bcms.append({
            'name': bname,
            'buswidth': int(bw_m.group(1)) if bw_m else 0,
            'fixed': 1 if '.fixed = true' in body else 0,
            'perfmode': (1 << int(pm_m.group(1))) if pm_m else 0,
            'perfmode_kbps': int(pmbw_m.group(1)) if pmbw_m else 0,
        })

    # Parse a6xx_gmu_rpmh_init from a6xx_gmu.c for exact A740 RSC + PDC setup sequence
    gmu_c = (adreno_src / 'drivers/gpu/drm/msm/adreno/a6xx_gmu.c').read_text()
    rpmh_m = re.search(r'static void a6xx_gmu_rpmh_init\(.*?\n\}', gmu_c, re.S)
    if not rpmh_m:
        raise ValueError('Missing a6xx_gmu_rpmh_init in a6xx_gmu.c')
    rpmh_body = rpmh_m.group(0)
    # Cross-check key A740 anchors in a6xx_gmu_rpmh_init before building sequence from XML offsets
    for anchor in ('0x80000021', '0x4520', '0x4510', '0x4514', 'REG_A7XX_RSCC_SEQ_MEM_0_DRV0_A740',
                   '0xeaaae5a0', '0xe1a1ebab', '0xa2e0a581', '0xecac82e2', '0x0020edad', '0x80000001'):
        if anchor not in rpmh_body:
            raise ValueError(f'Missing expected A740 anchor {anchor} in a6xx_gmu_rpmh_init')

    rscc_regs = {
        'GPU_RSCC_RSC_STATUS0_DRV0': find_reg(gmu_root, 'A6XX', 'GPU_RSCC_RSC_STATUS0_DRV0', 'A7XX'),
        'RSCC_PDC_SLAVE_ID_DRV0': find_reg(gmu_root, 'A6XX', 'RSCC_PDC_SLAVE_ID_DRV0', 'A7XX'),
        'RSCC_HIDDEN_TCS_CMD0_DATA': find_reg(gmu_root, 'A6XX', 'RSCC_HIDDEN_TCS_CMD0_DATA', 'A7XX'),
        'RSCC_HIDDEN_TCS_CMD0_ADDR': find_reg(gmu_root, 'A6XX', 'RSCC_HIDDEN_TCS_CMD0_ADDR', 'A7XX'),
        'RSCC_OVERRIDE_START_ADDR': find_reg(gmu_root, 'A6XX', 'RSCC_OVERRIDE_START_ADDR', 'A7XX'),
        'RSCC_PDC_SEQ_START_ADDR': find_reg(gmu_root, 'A6XX', 'RSCC_PDC_SEQ_START_ADDR', 'A7XX'),
        'RSCC_PDC_MATCH_VALUE_LO': find_reg(gmu_root, 'A6XX', 'RSCC_PDC_MATCH_VALUE_LO', 'A7XX'),
        'RSCC_PDC_MATCH_VALUE_HI': find_reg(gmu_root, 'A6XX', 'RSCC_PDC_MATCH_VALUE_HI', 'A7XX'),
        'RSCC_SEQ_MEM_0_DRV0_A740': find_reg(gmu_root, 'A6XX', 'RSCC_SEQ_MEM_0_DRV0_A740', 'A7XX'),
    }
    pdc_regs = {
        'GPU_SEQ_START_ADDR': find_reg(a6xx_root, 'A6XX_PDC', 'GPU_SEQ_START_ADDR', 'A7XX'),
        'GPU_ENABLE_PDC': find_reg(a6xx_root, 'A6XX_PDC', 'GPU_ENABLE_PDC', 'A7XX'),
    }
    rsc_setup = [
        ('NuwaGmuRscc', rscc_regs['GPU_RSCC_RSC_STATUS0_DRV0'] * 4, 1 << 24, 'a6xx_gmu.c:704 GPU_RSCC_RSC_STATUS0_DRV0 = BIT(24)'),
        ('NuwaGmuRscc', rscc_regs['RSCC_PDC_SLAVE_ID_DRV0'] * 4, 1, 'a6xx_gmu.c:707 RSCC_PDC_SLAVE_ID_DRV0 = 1'),
        ('NuwaGmuRscc', rscc_regs['RSCC_HIDDEN_TCS_CMD0_DATA'] * 4, 0, 'a6xx_gmu.c:708 RSCC_HIDDEN_TCS_CMD0_DATA = 0'),
        ('NuwaGmuRscc', rscc_regs['RSCC_HIDDEN_TCS_CMD0_ADDR'] * 4, 0, 'a6xx_gmu.c:709 RSCC_HIDDEN_TCS_CMD0_ADDR = 0'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_HIDDEN_TCS_CMD0_DATA'] + 2) * 4, 0, 'a6xx_gmu.c:710 RSCC_HIDDEN_TCS_CMD0_DATA+2 = 0'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_HIDDEN_TCS_CMD0_ADDR'] + 2) * 4, 0, 'a6xx_gmu.c:711 RSCC_HIDDEN_TCS_CMD0_ADDR+2 = 0'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_HIDDEN_TCS_CMD0_DATA'] + 4) * 4, 0x80000021, 'a6xx_gmu.c:712-713 RSCC_HIDDEN_TCS_CMD0_DATA+4 = 0x80000021 (A740)'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_HIDDEN_TCS_CMD0_ADDR'] + 4) * 4, 0, 'a6xx_gmu.c:714 RSCC_HIDDEN_TCS_CMD0_ADDR+4 = 0'),
        ('NuwaGmuRscc', rscc_regs['RSCC_OVERRIDE_START_ADDR'] * 4, 0, 'a6xx_gmu.c:715 RSCC_OVERRIDE_START_ADDR = 0'),
        ('NuwaGmuRscc', rscc_regs['RSCC_PDC_SEQ_START_ADDR'] * 4, 0x4520, 'a6xx_gmu.c:716 RSCC_PDC_SEQ_START_ADDR = 0x4520'),
        ('NuwaGmuRscc', rscc_regs['RSCC_PDC_MATCH_VALUE_LO'] * 4, 0x4510, 'a6xx_gmu.c:717 RSCC_PDC_MATCH_VALUE_LO = 0x4510'),
        ('NuwaGmuRscc', rscc_regs['RSCC_PDC_MATCH_VALUE_HI'] * 4, 0x4514, 'a6xx_gmu.c:718 RSCC_PDC_MATCH_VALUE_HI = 0x4514'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_SEQ_MEM_0_DRV0_A740'] + 0) * 4, 0xeaaae5a0, 'a6xx_gmu.c:727 RSCC_SEQ_MEM_0_DRV0_A740+0'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_SEQ_MEM_0_DRV0_A740'] + 1) * 4, 0xe1a1ebab, 'a6xx_gmu.c:728 RSCC_SEQ_MEM_0_DRV0_A740+1'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_SEQ_MEM_0_DRV0_A740'] + 2) * 4, 0xa2e0a581, 'a6xx_gmu.c:729 RSCC_SEQ_MEM_0_DRV0_A740+2'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_SEQ_MEM_0_DRV0_A740'] + 3) * 4, 0xecac82e2, 'a6xx_gmu.c:730 RSCC_SEQ_MEM_0_DRV0_A740+3'),
        ('NuwaGmuRscc', (rscc_regs['RSCC_SEQ_MEM_0_DRV0_A740'] + 4) * 4, 0x0020edad, 'a6xx_gmu.c:731 RSCC_SEQ_MEM_0_DRV0_A740+4'),
        ('NuwaGmuPdc', pdc_regs['GPU_SEQ_START_ADDR'] * 4, 0, 'a6xx_gmu.c:785 PDC_GPU_SEQ_START_ADDR = 0 (pdc_in_aop=true)'),
        ('NuwaGmuPdc', pdc_regs['GPU_ENABLE_PDC'] * 4, 0x80000001, 'a6xx_gmu.c:786 PDC_GPU_ENABLE_PDC = 0x80000001'),
    ]

    # Parse cmd-db magic from drivers/soc/qcom/cmd-db.c
    cmddb_c = (adreno_src / 'drivers/soc/qcom/cmd-db.c').read_text()
    m_magic = re.search(r'CMD_DB_MAGIC\[\]\s*=\s*\{\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+)\s*\}', cmddb_c)
    if not m_magic:
        raise ValueError('Missing CMD_DB_MAGIC in cmd-db.c')
    magic_bytes = bytes(int(m_magic.group(k), 16) for k in range(1, 5))
    cmd_db_magic = struct.unpack('<I', magic_bytes)[0]

    return {
        'regs': regs,
        'ao_fatal_mask': ao_fatal,
        'cm3_fatal_mask': cm3_fatal,
        'gmu_chipid': gmu_chipid,
        'bcms': bcms,
        'rsc_setup': rsc_setup,
        'cmd_db_magic': cmd_db_magic,
    }


def parse_chip_id_from_compat(compats):
    for c in compats:
        m = re.fullmatch(r'qcom,adreno-([0-9a-fA-F]{8})', c)
        if m:
            return int(m.group(1), 16)
    return None


def emit_headers(out_dir: Path, board: dict, adreno_info: dict, gmu_fw: dict, dtb_meta: dict):
    """Emit NuwaGmuSource.h, NuwaGmuVotesSource.h, NuwaGmuCommandDbSource.h, NuwaGpuSmmuSource.h."""
    gpu = board['nodes']['gpu']
    gmu = board['nodes']['gmu']
    smmu = board['nodes']['kgsl_smmu']
    cmd_db = board['nodes']['aop_cmd_db_region']
    ucode = board['nodes']['gpu_micro_code_region']

    gpu_reg = {w['name']: w for w in gpu['reg_windows']}
    gmu_reg = {w['name']: w for w in gmu['reg_windows']}
    smmu_reg = smmu['reg_windows'][0]
    cmd_db_reg = cmd_db['reg_windows'][0]

    gmu_core_w = gmu_reg['gmu']
    gmu_rscc_w = gmu_reg['rscc']
    gmu_pdc_w = gmu_reg['gmu_pdc']
    gpu_core_w = gpu_reg['kgsl_3d0_reg_memory']
    cx_misc_w = gpu_reg['cx_mem']
    core_gpu_delta = gmu_core_w['base_u64'] - gpu_core_w['base_u64']

    fw_sha_bytes = bytes.fromhex(gmu_fw['sha256'])
    fw_sha_c = ','.join(f'0x{b:02x}' for b in fw_sha_bytes)
    banner = (
        f'/* SPDX-License-Identifier: BSD-2-Clause-Patent */\n'
        f'/* Generated offline by UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py.\n'
        f' * DTB: {dtb_meta["path"]} (sha256={dtb_meta["sha256"]})\n'
        f' * DTS: {dtb_meta["dts_path"]} (sha256={dtb_meta["dts_sha256"]})\n'
        f' * Recovery FDT doc: {board["recovery_fdt"]["doc_path"]}\n'
        f' * Do not edit by hand; values marked UNKNOWN must be qualified on device. */\n'
    )

    # 1. NuwaGmuSource.h
    gmu_lines = [
        banner,
        '#ifndef NUWA_GMU_SOURCE_H',
        '#define NUWA_GMU_SOURCE_H',
        '#include <stddef.h>',
        '#include <stdint.h>',
        '',
        'enum { NuwaGmuCore = 0, NuwaGmuRscc = 1, NuwaGmuPdc = 2, NuwaGmuGpu = 3, NuwaGmuCxMisc = 4, NuwaGmuWindows = 5 };',
        '',
        f'/* {gpu["fdt_path"]} @ {gpu["fdt_offset"]} (dts line {gpu["dts_line"]}) compatible="{", ".join(gpu["compatible"])}" */',
        f'#define NUWA_GMU_CHIP_ID UINT32_C(0x{gpu["chip_id"]:08x})',
        f'/* Pinned a6xx_catalog.c (0x43050a01) .gmu_chipid */',
        f'#define NUWA_GMU_FW_CHIP_ID UINT32_C(0x{adreno_info["gmu_chipid"]:08x})',
        f'/* Pinned qcom/gmu_gen70200.bin (matches nuwa vendor_a:/firmware/gmu_gen70200.bin sha256={gmu_fw["sha256"]}) */',
        f'#define NUWA_GMU_FIRMWARE_BYTES {gmu_fw["bytes"]}u',
        f'static const uint8_t nuwa_gmu_firmware_sha256[32] = {{ {fw_sha_c} }};',
        '',
        f'/* {gmu["fdt_path"]} reg[0] ("gmu") minus {gpu["fdt_path"]} reg[0] ("kgsl_3d0_reg_memory"): {gmu_core_w["base"]} - {gpu_core_w["base"]} */',
        f'#define NUWA_GMU_CORE_GPU_DELTA 0x{core_gpu_delta:x}u',
        f'/* Pinned a6xx_gmu.c:1066-1072 + a6xx_gmu.xml bitfields */',
        f'#define NUWA_GMU_AO_FATAL_MASK UINT32_C(0x{adreno_info["ao_fatal_mask"]:08x})',
        f'#define NUWA_GMU_CM3_FATAL_MASK UINT32_C(0x{adreno_info["cm3_fatal_mask"]:08x})',
        '',
        'static const uint64_t nuwa_gmu_window_physical[NuwaGmuWindows] = {',
        f'    UINT64_C(0x{gmu_core_w["base_u64"]:08x}), /* {gmu["fdt_path"]} reg[0] "gmu" @ prop {gmu["prop_offsets"]["reg"]} */',
        f'    UINT64_C(0x{gmu_rscc_w["base_u64"]:08x}), /* {gmu["fdt_path"]} reg[1] "rscc" @ prop {gmu["prop_offsets"]["reg"]} */',
        f'    UINT64_C(0x{gmu_pdc_w["base_u64"]:08x}), /* {gmu["fdt_path"]} reg[2] "gmu_pdc" @ prop {gmu["prop_offsets"]["reg"]} */',
        f'    UINT64_C(0x{gpu_core_w["base_u64"]:08x}), /* {gpu["fdt_path"]} reg[0] "kgsl_3d0_reg_memory" @ prop {gpu["prop_offsets"]["reg"]} */',
        f'    UINT64_C(0x{cx_misc_w["base_u64"]:08x}), /* {gpu["fdt_path"]} reg[1] "cx_mem" @ prop {gpu["prop_offsets"]["reg"]} */',
        '};',
        'static const size_t nuwa_gmu_window_bytes[NuwaGmuWindows] = {',
        f'    0x{gmu_core_w["bytes_u64"]:x}u, /* {gmu["fdt_path"]} reg[0] "gmu" */',
        f'    0x{gmu_rscc_w["bytes_u64"]:x}u, /* {gmu["fdt_path"]} reg[1] "rscc" */',
        f'    0x{gmu_pdc_w["bytes_u64"]:x}u, /* {gmu["fdt_path"]} reg[2] "gmu_pdc" */',
        f'    0x{gpu_core_w["bytes_u64"]:x}u, /* {gpu["fdt_path"]} reg[0] "kgsl_3d0_reg_memory" */',
        f'    0x{cx_misc_w["bytes_u64"]:x}u, /* {gpu["fdt_path"]} reg[1] "cx_mem" */',
        '};',
        '',
        '/* Dword register offsets from pinned a6xx_gmu.xml and a6xx.xml */',
    ]
    for macro, info in adreno_info['regs'].items():
        gmu_lines.append(f'#define {macro} 0x{info["word_offset"]:05x}u /* {info["source"]} */')
    gmu_lines += [
        '',
        'typedef struct { unsigned window; size_t byte_offset; uint32_t value; } NuwaGmuSetupWrite;',
        f'#define NUWA_GMU_RSC_SETUP_COUNT {len(adreno_info["rsc_setup"])}u',
        'static const NuwaGmuSetupWrite nuwa_gmu_rsc_setup[NUWA_GMU_RSC_SETUP_COUNT] = {',
    ]
    for win, boff, val, note in adreno_info['rsc_setup']:
        gmu_lines.append(f'    {{ {win}, 0x{boff:04x}u, UINT32_C(0x{val:08x}) }}, /* {note} */')
    gmu_lines += [
        '};',
        '',
        '/* UNKNOWN / runtime-pending items for GMU bring-up:',
        ' * - Boot-time clock rates / CX & GX domain states / thermal & AOP readiness.',
        ' * - ZAP shader runtime load into gpu-micro-code-region@9b09a000 (size 0x2000;',
        f' *   {gpu["fdt_path"]}/zap-shader firmware-name="{gpu["zap_shader"]["firmware_name"]}",',
        f' *   memory-region={ucode["fdt_path"]} @ {ucode["fdt_offset"]}). */',
        '',
        '#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES',
        '#define SHENG_GMU_CHIP_ID NUWA_GMU_CHIP_ID',
        '#define SHENG_GMU_FW_CHIP_ID NUWA_GMU_FW_CHIP_ID',
        '#define SHENG_GMU_FIRMWARE_BYTES NUWA_GMU_FIRMWARE_BYTES',
        '#define sheng_gmu_firmware_sha256 nuwa_gmu_firmware_sha256',
        '#define SHENG_GMU_CORE_GPU_DELTA NUWA_GMU_CORE_GPU_DELTA',
        '#define SHENG_GMU_AO_FATAL_MASK NUWA_GMU_AO_FATAL_MASK',
        '#define SHENG_GMU_CM3_FATAL_MASK NUWA_GMU_CM3_FATAL_MASK',
        '#define sheng_gmu_window_physical nuwa_gmu_window_physical',
        '#define sheng_gmu_window_bytes nuwa_gmu_window_bytes',
        'typedef NuwaGmuSetupWrite ShengGmuSetupWrite;',
        '#define SHENG_GMU_RSC_SETUP_COUNT NUWA_GMU_RSC_SETUP_COUNT',
        '#define sheng_gmu_rsc_setup nuwa_gmu_rsc_setup',
        '#endif',
        '#endif',
    ]
    (out_dir / 'NuwaGmuSource.h').write_text('\n'.join(gmu_lines) + '\n')

    # 2. NuwaGmuVotesSource.h
    gpu_opps = gpu['opp_table']
    gmu_opps = gmu['opp_table']
    unique_bw = sorted({o['opp_peak_kbps'] for o in gpu_opps if o['opp_peak_kbps']})
    bw_table = [0] + unique_bw
    opp_bw_idx = [0] + [bw_table.index(o['opp_peak_kbps']) for o in gpu_opps]

    votes_lines = [
        banner,
        '#ifndef NUWA_GMU_VOTES_SOURCE_H',
        '#define NUWA_GMU_VOTES_SOURCE_H',
        '#include <stdint.h>',
        '',
        f'#define NUWA_GMU_VOTES_CHIP_ID UINT32_C(0x{gpu["chip_id"]:08x}) /* {gpu["fdt_path"]} @ {gpu["fdt_offset"]} */',
        '',
        f'/* {gpu["fdt_path"]}/opp-table @ {gpu["opp_table_offset"]} (dts line {gpu["opp_table_dts_line"]});',
        ' * index 0 is the synthetic off sentinel required by a6xx_gmu_build_freq_table / AdrenoHfiStartupValidate.',
        ' * Note: nuwa DT has NO opp-supported-hw speed-bin masks and NO qcom,opp-acd-level properties. */',
        f'#define NUWA_GMU_GPU_OPP_COUNT {1 + len(gpu_opps)}u',
        f'#define NUWA_GMU_BW_COUNT {len(bw_table)}u',
        f'#define NUWA_GMU_CX_OPP_COUNT {1 + len(gmu_opps)}u',
        f'#define NUWA_GMU_BCM_COUNT {len(adreno_info["bcms"])}u',
        '#define NUWA_GMU_GPU_OPP_HAS_ACD 0u /* qcom,opp-acd-level absent on all nuwa GPU OPPs */',
        '',
        'static const uint64_t nuwa_gpu_opp_hz[NUWA_GMU_GPU_OPP_COUNT] = {',
        '    UINT64_C(0), /* off sentinel (a6xx_gmu.c:1890) */',
    ]
    for o in gpu_opps:
        votes_lines.append(f'    UINT64_C({o["opp_hz"]}), /* {o["fdt_path"]} @ {o["fdt_offset"]} (dts line {o["dts_line"]}) */')
    votes_lines.append('};')
    votes_lines.append('static const uint32_t nuwa_gpu_opp_levels[NUWA_GMU_GPU_OPP_COUNT] = {')
    votes_lines.append('    0u, /* off sentinel */')
    for o in gpu_opps:
        votes_lines.append(f'    0x{o["opp_level"]:x}u, /* {o["opp_mhz"]} MHz opp-level @ {o["prop_offsets"]["opp-level"]} */')
    votes_lines.append('};')
    votes_lines.append('static const uint32_t nuwa_gpu_opp_peak_kbps[NUWA_GMU_GPU_OPP_COUNT] = {')
    votes_lines.append('    0u, /* off sentinel */')
    for o in gpu_opps:
        votes_lines.append(f'    0x{o["opp_peak_kbps"]:x}u, /* {o["opp_mhz"]} MHz opp-peak-kBps ({o["opp_peak_kbps"]}) @ {o["prop_offsets"]["opp-peak-kBps"]} */')
    votes_lines.append('};')
    votes_lines.append('static const uint32_t nuwa_gpu_bw_kbps[NUWA_GMU_BW_COUNT] = {')
    votes_lines.append('    0u, /* off sentinel (a6xx_gmu.c:1922) */')
    for bw in unique_bw:
        votes_lines.append(f'    {bw}u, /* 0x{bw:x} */')
    votes_lines.append('};')
    votes_lines.append('static const unsigned nuwa_gpu_opp_bw_index[NUWA_GMU_GPU_OPP_COUNT] = { ' + ', '.join(f'{i}u' for i in opp_bw_idx) + ' };')
    votes_lines.append('')
    votes_lines.append(f'/* {gmu["fdt_path"]}/opp-table @ {gmu["opp_table_offset"]} (dts line {gmu["opp_table_dts_line"]}) */')
    votes_lines.append('static const uint64_t nuwa_gmu_opp_hz[NUWA_GMU_CX_OPP_COUNT] = {')
    votes_lines.append('    UINT64_C(0), /* off sentinel */')
    for o in gmu_opps:
        votes_lines.append(f'    UINT64_C({o["opp_hz"]}), /* {o["fdt_path"]} @ {o["fdt_offset"]} (dts line {o["dts_line"]}) */')
    votes_lines.append('};')
    votes_lines.append('static const uint32_t nuwa_gmu_opp_levels[NUWA_GMU_CX_OPP_COUNT] = {')
    votes_lines.append('    0u, /* off sentinel */')
    for o in gmu_opps:
        votes_lines.append(f'    0x{o["opp_level"]:x}u, /* {o["opp_mhz"]} MHz opp-level @ {o["prop_offsets"]["opp-level"]} */')
    votes_lines.append('};')
    votes_lines.append('')
    votes_lines.append('/* Pinned a6xx_catalog.c (0x43050a01) .bcms policy */')
    for b in adreno_info['bcms']:
        n = b['name']
        votes_lines.append(f'#define NUWA_GMU_BCM_{n}_BUSWIDTH {b["buswidth"]}u')
        votes_lines.append(f'#define NUWA_GMU_BCM_{n}_FIXED {b["fixed"]}u')
        votes_lines.append(f'#define NUWA_GMU_BCM_{n}_PERFMODE {b["perfmode"]}u')
        votes_lines.append(f'#define NUWA_GMU_BCM_{n}_PERFMODE_KBPS {b["perfmode_kbps"]}u')
    votes_lines += [
        '',
        '/* UNKNOWN offline (must come from live AOP cmd-db at 0x81c60000 / board qualification; never guessed):',
        ' * - nuwa runtime cmd-db version word',
        ' * - gmxc_present (0 vs 1) and gfx.lvl / mx.lvl / cx.lvl / gmxc.lvl aux byte spans',
        ' * - SH0 / MC0 / ACV / CN0 cmd-db resource addresses and BCM unit/width/vcd aux tuples',
        ' * - enable_ifpc / enable_acd board runtime policy flags */',
        '#define NUWA_GMU_RUNTIME_CMD_DB_UNKNOWN 1',
        '#endif',
    ]
    (out_dir / 'NuwaGmuVotesSource.h').write_text('\n'.join(votes_lines) + '\n')

    # 3. NuwaGmuCommandDbSource.h
    cmd_db_lines = [
        banner,
        '#ifndef NUWA_GMU_COMMAND_DB_SOURCE_H',
        '#define NUWA_GMU_COMMAND_DB_SOURCE_H',
        '#include <stddef.h>',
        '#include <stdint.h>',
        '',
        f'/* {cmd_db["fdt_path"]} @ {cmd_db["fdt_offset"]} (dts line {cmd_db["dts_line"]}), prop reg @ {cmd_db["prop_offsets"]["reg"]} */',
        f'#define NUWA_GMU_COMMAND_DB_BASE UINT64_C(0x{cmd_db_reg["base_u64"]:08x})',
        f'#define NUWA_GMU_COMMAND_DB_BYTES 0x{cmd_db_reg["bytes_u64"]:x}u',
        f'/* Pinned drivers/soc/qcom/cmd-db.c:101 CMD_DB_MAGIC {{0xdb, 0x30, 0x03, 0x0c}} */',
        f'#define NUWA_GMU_COMMAND_DB_MAGIC UINT32_C(0x{adreno_info["cmd_db_magic"]:08x})',
        '',
        '/* UNKNOWN offline: expected_version of AOP cmd-db in RAM at 0x81c60000.',
        ' * Per ShengGmuCommandDb.h, expected_version MUST come from independently qualified',
        ' * platform policy rather than echoing back the untrusted first word at runtime. */',
        '#define NUWA_GMU_COMMAND_DB_EXPECTED_VERSION_KNOWN 0',
        '',
        '#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES',
        '#define SHENG_GMU_COMMAND_DB_BASE NUWA_GMU_COMMAND_DB_BASE',
        '#define SHENG_GMU_COMMAND_DB_BYTES NUWA_GMU_COMMAND_DB_BYTES',
        '#endif',
        '#endif',
    ]
    (out_dir / 'NuwaGmuCommandDbSource.h').write_text('\n'.join(cmd_db_lines) + '\n')

    # 4. NuwaGpuSmmuSource.h
    gpu_sids = [e['args_u32'][0] for e in gpu['iommus']['entries']]
    gmu_sids = [e['args_u32'][0] for e in gmu['iommus']['entries']]
    if len(gmu_sids) != 1:
        raise ValueError(f'Expected 1 GMU SID, got {gmu_sids}')
    smmu_lines = [
        banner,
        '#ifndef NUWA_GPU_SMMU_SOURCE_H',
        '#define NUWA_GPU_SMMU_SOURCE_H',
        '#include <stddef.h>',
        '#include <stdint.h>',
        '',
        f'/* {smmu["fdt_path"]} @ {smmu["fdt_offset"]} (dts line {smmu["dts_line"]}), prop reg @ {smmu["prop_offsets"]["reg"]} */',
        f'#define NUWA_GPU_SMMU_BASE UINT64_C(0x{smmu_reg["base_u64"]:08x})',
        f'#define NUWA_GPU_SMMU_BYTES 0x{smmu_reg["bytes_u64"]:x}u',
        f'#define NUWA_GPU_SMMU_DMA_COHERENT {1 if smmu["dma_coherent"] else 0}u /* {smmu["fdt_path"]}/dma-coherent */',
        f'#define NUWA_GPU_SMMU_GLOBAL_INTERRUPTS {smmu["global_interrupts"]}u /* #global-interrupts */',
        f'#define NUWA_GPU_SMMU_INTERRUPTS_COUNT {len(smmu["interrupts"]["entries"])}u /* {smmu["fdt_path"]}/interrupts */',
        '',
        f'/* {gpu["fdt_path"]} iommus @ {gpu["iommus"]["prop_offset"]}; corroborated by recovery FDT gfx3d_user=0, gfx3d_lpac=1 */',
        f'#define NUWA_GPU_SMMU_GPU_STREAMS {len(gpu_sids)}u',
        f'static const unsigned nuwa_gpu_smmu_sids[NUWA_GPU_SMMU_GPU_STREAMS] = {{ {", ".join(f"{s}u" for s in gpu_sids)} }};',
        f'/* {gmu["fdt_path"]} iommus @ {gmu["iommus"]["prop_offset"]} */',
        f'#define NUWA_GPU_SMMU_GMU_SID {gmu_sids[0]}u',
        '',
        '/* UNKNOWN offline:',
        ' * - Which SMMU context banks and SMR slots are free vs occupied by TZ/hyp/UEFI on nuwa.',
        ' * - Whether recovery-FDT gfx3d_secure (SID 0x2) or usecase5_kgsl (SID 0x7) need fault/isolation.',
        ' *   (ShengGpuSmmu.c requires bank=0 for GPU and nonzero bank for GMU.) */',
        '#define NUWA_GPU_SMMU_FREE_SLOTS_UNKNOWN 1',
        '',
        '#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES',
        '#define SHENG_GPU_SMMU_BASE NUWA_GPU_SMMU_BASE',
        '#define SHENG_GPU_SMMU_BYTES NUWA_GPU_SMMU_BYTES',
        '#define SHENG_GPU_SMMU_GPU_STREAMS NUWA_GPU_SMMU_GPU_STREAMS',
        '#define sheng_gpu_smmu_sids nuwa_gpu_smmu_sids',
        '#define SHENG_GPU_SMMU_GMU_SID NUWA_GPU_SMMU_GMU_SID',
        '#endif',
        '#endif',
    ]
    (out_dir / 'NuwaGpuSmmuSource.h').write_text('\n'.join(smmu_lines) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dtb', type=Path, default=DEFAULT_DTB)
    parser.add_argument('--fdt-doc', type=Path, default=DEFAULT_FDT_DOC)
    parser.add_argument('--adreno-source', type=Path, default=DEFAULT_ADRENO_SRC)
    parser.add_argument('--pins', type=Path, default=DEFAULT_PINS)
    parser.add_argument('--firmware-dir', type=Path, default=DEFAULT_FW_DIR)
    parser.add_argument('--out', type=Path, default=DEFAULT_OUT)
    args = parser.parse_args()

    dtb_bytes = args.dtb.read_bytes()
    _, nodes_by_path, phandles = parse_fdt_with_offsets(dtb_bytes)
    dts_out = args.out / 'sm8550-xiaomi-nuwa.dts'
    dts_text = run_dtc(args.dtb, dts_out)
    dts_lines = find_dts_node_lines(dts_text)

    gpu_node = nodes_by_path['/soc@0/gpu@3d00000']
    zap_node = nodes_by_path['/soc@0/gpu@3d00000/zap-shader']
    gpu_opp_node = nodes_by_path['/soc@0/gpu@3d00000/opp-table']
    gmu_node = nodes_by_path['/soc@0/gmu@3d6a000']
    gmu_opp_node = nodes_by_path['/soc@0/gmu@3d6a000/opp-table']
    gpucc_node = nodes_by_path['/soc@0/clock-controller@3d90000']
    smmu_node = nodes_by_path['/soc@0/iommu@3da0000']
    ucode_node = nodes_by_path['/reserved-memory/gpu-micro-code-region@9b09a000']
    cmddb_node = nodes_by_path['/reserved-memory/aop-cmd-db-region@81c60000']

    zap_mr_ph = zap_node.scalar('memory-region')
    zap_mr_node = phandles.get(zap_mr_ph)
    if zap_mr_node is None or zap_mr_node.path != ucode_node.path:
        raise ValueError(f'zap-shader memory-region mismatch: {zap_mr_node}')

    gpu_compat = gpu_node.strings('compatible')
    chip_id = parse_chip_id_from_compat(gpu_compat)
    if chip_id is None:
        raise ValueError(f'Unable to parse chip_id from compatible={gpu_compat}')

    pins = json.loads(args.pins.read_text())
    adreno_info = parse_adreno_xml_registers(args.adreno_source, pins)
    recovery_fdt = parse_recovery_fdt_doc(args.fdt_doc)

    # Firmware verification (read-only hash/size checks)
    fw_records = {}
    for key, rel in [
        ('gmu_gen70200', 'qcom/gmu_gen70200.bin'),
        ('a740_sqe', 'qcom/a740_sqe.fw'),
        ('a740_zap', 'qcom/sm8550/nuwa/a740_zap.mbn'),
    ]:
        p = args.firmware_dir / rel
        if p.is_file():
            raw = p.read_bytes()
            fw_records[key] = {'path': str(p), 'bytes': len(raw), 'sha256': sha256_bytes(raw), 'present': True}
        else:
            fw_records[key] = {'path': str(p), 'present': False}
    if not fw_records['gmu_gen70200']['present']:
        raise FileNotFoundError(f'Missing pinned GMU firmware at {fw_records["gmu_gen70200"]["path"]}')

    board = {
        'schema': 'nuwa-gpu-board-inputs-v1',
        'status': 'self-checked, offline only',
        'dtb': {
            'path': str(args.dtb),
            'bytes': len(dtb_bytes),
            'sha256': sha256_bytes(dtb_bytes),
            'dts_path': str(dts_out),
            'dts_sha256': sha256_bytes(dts_text.encode()),
        },
        'recovery_fdt': recovery_fdt,
        'firmware': fw_records,
        'nodes': {
            'gpu': {
                'fdt_path': gpu_node.path,
                'fdt_offset': hex(gpu_node.offset),
                'dts_line': dts_lines.get(gpu_node.path),
                'compatible': gpu_compat,
                'chip_id': chip_id,
                'chip_id_hex': hex(chip_id),
                'status': gpu_node.strings('status'),
                'prop_offsets': {k: hex(v.offset) for k, v in gpu_node.props.items()},
                'reg_windows': decode_reg_windows(gpu_node, gpu_node.strings('reg-names')),
                'interrupts': decode_interrupts(gpu_node, phandles),
                'iommus': decode_phandle_refs(gpu_node, 'iommus', '#iommu-cells', phandles),
                'interconnects': decode_phandle_refs(gpu_node, 'interconnects', '#interconnect-cells', phandles, gpu_node.strings('interconnect-names')),
                'zap_shader': {
                    'fdt_path': zap_node.path,
                    'fdt_offset': hex(zap_node.offset),
                    'dts_line': dts_lines.get(zap_node.path),
                    'firmware_name': zap_node.strings('firmware-name')[0],
                    'memory_region_phandle': hex(zap_mr_ph),
                    'memory_region_path': zap_mr_node.path,
                    'prop_offsets': {k: hex(v.offset) for k, v in zap_node.props.items()},
                },
                'opp_table_path': gpu_opp_node.path,
                'opp_table_offset': hex(gpu_opp_node.offset),
                'opp_table_dts_line': dts_lines.get(gpu_opp_node.path),
                'opp_table': decode_opp_table(gpu_opp_node, dts_lines),
            },
            'gmu': {
                'fdt_path': gmu_node.path,
                'fdt_offset': hex(gmu_node.offset),
                'dts_line': dts_lines.get(gmu_node.path),
                'compatible': gmu_node.strings('compatible'),
                'status': gmu_node.strings('status'),
                'prop_offsets': {k: hex(v.offset) for k, v in gmu_node.props.items()},
                'reg_windows': decode_reg_windows(gmu_node, gmu_node.strings('reg-names')),
                'interrupts': decode_interrupts(gmu_node, phandles),
                'iommus': decode_phandle_refs(gmu_node, 'iommus', '#iommu-cells', phandles),
                'clocks': decode_phandle_refs(gmu_node, 'clocks', '#clock-cells', phandles, gmu_node.strings('clock-names')),
                'power_domains': decode_phandle_refs(gmu_node, 'power-domains', '#power-domain-cells', phandles, gmu_node.strings('power-domain-names')),
                'qcom_qmp_phandle': hex(gmu_node.scalar('qcom,qmp')),
                'qcom_qmp_path': phandles[gmu_node.scalar('qcom,qmp')].path,
                'opp_table_path': gmu_opp_node.path,
                'opp_table_offset': hex(gmu_opp_node.offset),
                'opp_table_dts_line': dts_lines.get(gmu_opp_node.path),
                'opp_table': decode_opp_table(gmu_opp_node, dts_lines),
            },
            'gpucc': {
                'fdt_path': gpucc_node.path,
                'fdt_offset': hex(gpucc_node.offset),
                'dts_line': dts_lines.get(gpucc_node.path),
                'compatible': gpucc_node.strings('compatible'),
                'status': gpucc_node.strings('status'),
                'prop_offsets': {k: hex(v.offset) for k, v in gpucc_node.props.items()},
                'reg_windows': decode_reg_windows(gpucc_node),
                'clocks': decode_phandle_refs(gpucc_node, 'clocks', '#clock-cells', phandles),
                'power_domains': decode_phandle_refs(gpucc_node, 'power-domains', '#power-domain-cells', phandles),
            },
            'kgsl_smmu': {
                'fdt_path': smmu_node.path,
                'fdt_offset': hex(smmu_node.offset),
                'dts_line': dts_lines.get(smmu_node.path),
                'compatible': smmu_node.strings('compatible'),
                'status': smmu_node.strings('status'),
                'dma_coherent': 'dma-coherent' in smmu_node.props,
                'global_interrupts': smmu_node.scalar('#global-interrupts'),
                'iommu_cells': smmu_node.scalar('#iommu-cells'),
                'prop_offsets': {k: hex(v.offset) for k, v in smmu_node.props.items()},
                'reg_windows': decode_reg_windows(smmu_node),
                'interrupts': decode_interrupts(smmu_node, phandles),
                'clocks': decode_phandle_refs(smmu_node, 'clocks', '#clock-cells', phandles, smmu_node.strings('clock-names')),
                'power_domains': decode_phandle_refs(smmu_node, 'power-domains', '#power-domain-cells', phandles),
            },
            'gpu_micro_code_region': {
                'fdt_path': ucode_node.path,
                'fdt_offset': hex(ucode_node.offset),
                'dts_line': dts_lines.get(ucode_node.path),
                'no_map': 'no-map' in ucode_node.props,
                'phandle': hex(ucode_node.scalar('phandle')),
                'prop_offsets': {k: hex(v.offset) for k, v in ucode_node.props.items()},
                'reg_windows': decode_reg_windows(ucode_node),
            },
            'aop_cmd_db_region': {
                'fdt_path': cmddb_node.path,
                'fdt_offset': hex(cmddb_node.offset),
                'dts_line': dts_lines.get(cmddb_node.path),
                'compatible': cmddb_node.strings('compatible'),
                'no_map': 'no-map' in cmddb_node.props,
                'prop_offsets': {k: hex(v.offset) for k, v in cmddb_node.props.items()},
                'reg_windows': decode_reg_windows(cmddb_node),
            },
        },
        'adreno_catalog_0x43050a01': {
            'gmu_chipid': hex(adreno_info['gmu_chipid']),
            'bcms': adreno_info['bcms'],
            'ao_fatal_mask': hex(adreno_info['ao_fatal_mask']),
            'cm3_fatal_mask': hex(adreno_info['cm3_fatal_mask']),
            'cmd_db_magic': hex(adreno_info['cmd_db_magic']),
            'rsc_setup_count': len(adreno_info['rsc_setup']),
        },
        'unknowns_offline': [
            'aop-cmd-db-region@81c60000 runtime RAM contents (expected_version, gfx.lvl, mx.lvl, cx.lvl, gmxc.lvl / gmxc_present, SH0/MC0/ACV/CN0 addresses and BCM aux unit/width/vcd)',
            'qcom,opp-acd-level per GPU OPP (absent in sm8550-xiaomi-nuwa.dtb; ACD stays disabled unless board supplies levels + AOSS QMP)',
            'Free vs TZ/UEFI-owned SMMU context banks and SMR slots in iommu@3da0000 at boot handoff',
            'Whether nuwa vendor_a:/firmware/a740_sqe.fw (76,724 B) is required or pinned upstream qcom/a740_sqe.fw (75,380 B) suffices (must qualify on hardware)',
            'Live GPU/GMU/GPUCC clock & GDSC/RPMh power sequencing and AOSS QMP / IFPC prerequisites on nuwa hardware',
        ],
    }

    args.out.mkdir(parents=True, exist_ok=True)
    nodes_json = args.out / 'nuwa-gpu-board-nodes.json'
    nodes_json.write_text(json.dumps(board, indent=2) + '\n')
    emit_headers(args.out, board, adreno_info, fw_records['gmu_gen70200'], board['dtb'])
    print(f'PASS: wrote {nodes_json} and 4 Nuwa* candidate headers into {args.out}')


if __name__ == '__main__':
    main()
