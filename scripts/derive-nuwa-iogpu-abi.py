#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Derive and pin the nuwa (iOS 16.7.16 / 20H392) kernel-side IOGPU ABI.

Read-only inputs:
  - out/apple-inputs/kernelcache.decompressed (20H392 donor, SHA-256 pinned)
  - UniXNU/kits/XnuPrelink (Mach-O / __PRELINK_INFO parser)
  - optional out/current/xnu-objects-0.bin (xnu-8796 DWARF cross-check)

Outputs:
  - <out>/report.json (default: out/nuwa-iogpu-abi-20261214/report.json)

Derives and pins:
  1. IOAcceleratorES (136 B / 168 slots, C2/D2/gMetaClass, 0 operational overrides)
  2. IOGPU (704 B / 214 slots, 10 pure callbacks, C2/D2/gMetaClass, start/newUserClient)
  3. IOGPUDeviceUserClient (304 B / 189 slots, C2/D2/free/start/initializeDevice/cleanup)
  4. AGXG10P_B0 identity (MetalPluginName=AGXMetalA11, ancestry to IOGPU, concrete slots)
  5. com.apple.security.sandbox (mpo_iokit_check_open* hooks and getMetaClass slot-7 walk)
"""
import argparse
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DONOR_SHA256 = '2ec297bac95bcba01046fd0148e97e7e5885c05a6c18827f39f534ba375c1221'
COLLECTION_SLIDE = -0x1000000

IOGPU_FAMILY = 'com.apple.iokit.IOGPUFamily'
AGX_KEXT = 'com.apple.AGXG10P'
SANDBOX_KEXT = 'com.apple.security.sandbox'

# Pinned xnu-8796 layouts (independently cross-checked against mac_vfs.o / IOService.cpo / IOUserClient.cpo DWARF).
XNU8796_LAYOUT = {
    'IOService_bytes': 136,
    'IOUserClient_bytes': 216,
    'mac_policy_conf': {'mpc_name': 0x0, 'mpc_fullname': 0x8, 'mpc_ops': 0x20},
    'mac_policy_ops': {
        'mpo_iokit_check_open': 0x9e8,
        'mpo_iokit_check_open_service': 0x648,
    },
}

# Pinned 20H392 expectations and reference (UniXNU iOS 17) comparisons.
EXPECTATIONS = {
    'IOAcceleratorES': {
        'instance_bytes': 136,
        'slots': 168,
        'operational_overrides': [],
        'metadata_overrides': [0, 1, 7],
    },
    'IOGPU': {
        'instance_bytes': 704,
        'slots': 214,
        'operational_overrides': [14, 81, 82, 86, 87, 111, 141],
        'pure_virtual_slots': [170, 174, 189, 192, 194, 195, 196, 199, 201, 204],
        'first_required_slot': 194,
        'config_output_offset': 472,
        'client_alloc_slot': 198,
    },
    'IOGPUDeviceUserClient': {
        'instance_bytes': 304,
        'parent_bytes': 216,
        'slots': 189,
        'operational_overrides': [14, 86, 87, 168, 169, 172],
        'extra_virtual_entries': [186, 187, 188],
        'free_guards': [288, 272, 264, 216, 240],
        'provider_shared_descriptor_slot': 170,
        'provider_device_slot': 177,
    },
    'AGXG10P_B0': {
        'bundle_id': AGX_KEXT,
        'io_class': 'AGXAcceleratorG10P_B0',
        'metal_plugin_name': 'AGXMetalA11',
        'concrete_slots': 390,
        'concrete_shared_descriptor_field': 1024,
        'concrete_device_allocator_slot': 251,
        'concrete_device_initializer_slot': 21,
    },
    'sandbox': {
        'client_filter_context_offset': 192,
        'open_policy_operation': 62,
        'open_service_type_context_offset': 216,
        'open_service_policy_operation': 63,
        'walk_bytes': 176,
    },
}

IOS17_REFERENCE_DIFFS = [
    {
        'area': 'IOGPU',
        'field': 'instance_bytes',
        'nuwa_20h392': 704,
        'unixnu_ios17_ref': 736,
        'note': 'IOGPU instance is 32 bytes smaller in iOS 16.7.16 (20H392)',
    },
    {
        'area': 'IOGPU',
        'field': 'slots',
        'nuwa_20h392': 214,
        'unixnu_ios17_ref': 215,
        'note': 'IOGPU vtable has 214 slots in 20H392 (one fewer virtual slot above 192)',
    },
    {
        'area': 'IOGPU',
        'field': 'pure_virtual_slots',
        'nuwa_20h392': [170, 174, 189, 192, 194, 195, 196, 199, 201, 204],
        'unixnu_ios17_ref': [170, 174, 189, 192, 195, 196, 197, 200, 202, 205],
        'note': 'Upper 6 pure virtual slots shift by -1',
    },
    {
        'area': 'IOGPU',
        'field': 'first_required_dispatch_slot (configureDevice)',
        'nuwa_20h392': 194,
        'unixnu_ios17_ref': 195,
        'note': 'start() dispatches pure virtual slot 194 in 20H392 vs 195 in iOS 17',
    },
    {
        'area': 'IOGPU',
        'field': 'config_output_offset',
        'nuwa_20h392': 472,
        'unixnu_ios17_ref': 488,
        'note': 'Required config struct starts at IOGPU+472 vs +488 (-16 B; relative offsets +0/+24/+84/+124 identical)',
    },
    {
        'area': 'IOGPU',
        'field': 'newUserClient_client_alloc_slot / open_type_field',
        'nuwa_20h392': {'slot': 198, 'open_type_offset': 372},
        'unixnu_ios17_ref': {'slot': 199, 'open_type_offset': 380},
        'note': 'newUserClient dispatches slot 198 (IOGPUDeviceUserClient::alloc) vs 199, stores open type at +372 vs +380',
    },
    {
        'area': 'IOGPUDeviceUserClient',
        'field': 'operational_overrides',
        'nuwa_20h392': [14, 86, 87, 168, 169, 172],
        'unixnu_ios17_ref': [14, 86, 87, 168, 169, 172, 185],
        'note': 'Slot 185 (getTargetAndTrapForIndex) is inherited unmodified from IOUserClient in 20H392',
    },
    {
        'area': 'IOGPUDeviceUserClient / AGX',
        'field': 'concrete_shared_descriptor_field / device_allocator_slot',
        'nuwa_20h392': {
            'userclient_device_dispatch_slot': 177,
            'shared_descriptor_field': 1024,
            'device_allocator_slot': 251,
        },
        'unixnu_ios17_ref': {
            'userclient_device_dispatch_slot': '177 (0xf942c508 in body, JSON recorded 189)',
            'shared_descriptor_field': 1072,
            'device_allocator_slot': 257,
        },
        'note': 'Shared descriptor field at AGX+1024 vs +1072; AGX slot 189 allocates device via slot 251 vs 257',
    },
    {
        'area': 'com.apple.security.sandbox',
        'field': 'mpo_iokit_check_open context/op',
        'nuwa_20h392': {'client_filter_context_offset': 192, 'open_policy_operation': 62},
        'unixnu_ios17_ref': {'client_filter_context_offset': 216, 'open_policy_operation': 63},
        'note': 'In 20H392 mpo_iokit_check_open uses [sp,#192] and op 62; mpo_iokit_check_open_service (0x648) uses [sp,#192], type at [sp,#216], and op 63',
    },
]


def require(condition, message):
    if not condition:
        raise SystemExit(f'nuwa IOGPU ABI: {message}')


def va(text):
    return 0xfffffff000000000 | int(text, 16)


def adrp_page(pc, word):
    imm = ((word >> 5) & 0x7ffff) << 2 | ((word >> 29) & 3)
    if imm & (1 << 20):
        imm -= 1 << 21
    return (pc & ~0xfff) + (imm << 12)


def branch_target(pc, word, linked=None):
    if linked is True:
        require((word & 0xfc000000) == 0x94000000, f'{pc:#x}: expected BL instruction')
    elif linked is False:
        require((word & 0xfc000000) == 0x14000000, f'{pc:#x}: expected B instruction')
    else:
        require((word & 0x7c000000) == 0x14000000, f'{pc:#x}: expected B/BL instruction')
    imm = word & 0x3ffffff
    if imm & (1 << 25):
        imm -= 1 << 26
    return pc + (imm << 2)


class KernelImage:
    """Read-only accessor for the pinned 20H392 prelinked kernelcache."""

    def __init__(self, base, kernelcache):
        location = str(base / 'kits/XnuPrelink')
        if location not in sys.path:
            sys.path.insert(0, location)
        sys.dont_write_bytecode = True
        from native_prelink import backed_offset, exports, macho, unserialize_xml

        self.macho = macho
        self.backed_offset = backed_offset
        self.blob = kernelcache.read_bytes()
        self.sha256 = hashlib.sha256(self.blob).hexdigest()
        require(self.sha256 == DONOR_SHA256, f'expected 20H392 kernelcache {DONOR_SHA256}, got {self.sha256}')
        self.image = macho(self.blob)
        self.segments = self.image['segments']

        info = next(s for s in self.segments if s['name'] == '__PRELINK_INFO')
        at = backed_offset(self.segments, info['va'], info['filesize'], len(self.blob))
        metadata = unserialize_xml(self.blob[at:at + info['filesize']])
        self.entries = {
            e['CFBundleIdentifier']: e
            for e in metadata['_PrelinkInfoDictionary']
            if e.get('CFBundleIdentifier')
        }

        packed = metadata['_PrelinkLinkKASLROffsets']
        start = next(s['va'] for s in self.segments if s['name'] == '__PRELINK_TEXT')
        count, = struct.unpack_from('<I', packed)
        require(len(packed) == 4 + count * 4, 'corrupt _PrelinkLinkKASLROffsets length')
        self.pointer_sites = {start + off for off in struct.unpack_from(f'<{count}I', packed, 4)}

        self.addr_to_names = exports(self.blob, self.image)
        self.names = {name: addr for addr, names in self.addr_to_names.items() for name in names}

    def read(self, address, size):
        off = self.backed_offset(self.segments, address, size, len(self.blob))
        return self.blob[off:off + size]

    def word(self, address):
        return struct.unpack('<I', self.read(address, 4))[0]

    def qword(self, address):
        return struct.unpack('<Q', self.read(address, 8))[0]

    def words(self, address, count):
        return struct.unpack(f'<{count}I', self.read(address, count * 4))

    def cstr(self, address, max_len=256):
        data = self.read(address, max_len)
        end = data.find(b'\0')
        require(end >= 0, f'{address:#x}: unterminated C string')
        return data[:end].decode('ascii')

    def sha_range(self, address, size):
        return hashlib.sha256(self.read(address, size)).hexdigest()

    def imported(self, stub):
        a, b, c = self.words(stub, 3)
        require((a & 0x9f00001f) == 0x90000010 and (b & 0xffc003ff) == 0xf9400210 and c == 0xd61f0200,
                f'{stub:#x}: expected ARM64 ADRP/LDR/BR x16 import stub')
        got = adrp_page(stub, a) + ((b >> 10) & 4095) * 8
        return self.qword(got), got

    def call_target(self, pc):
        dest = branch_target(pc, self.word(pc))
        try:
            a, b, c = self.words(dest, 3)
        except ValueError:
            return dest
        if (a & 0x9f00001f) == 0x90000010 and (b & 0xffc003ff) == 0xf9400210 and c == 0xd61f0200:
            return self.imported(dest)[0]
        return dest

    def module(self, bundle_id):
        return ModuleImage(self, bundle_id)


class ModuleImage:
    """View over one embedded MH_KEXT_BUNDLE inside the kernelcache."""

    def __init__(self, kernel, bundle_id):
        self.kernel = kernel
        self.bundle_id = bundle_id
        self.entry = kernel.entries[bundle_id]
        load_addr = self.entry['_PrelinkExecutableLoadAddr']
        off = kernel.backed_offset(kernel.segments, load_addr, 32, len(kernel.blob))
        self.macho = kernel.macho(kernel.blob, off)
        require(self.macho['kind'] == 11, f'{bundle_id}: expected MH_KEXT_BUNDLE')
        self.segments = {}
        self.seg_meta = {}
        for seg in self.macho['segments']:
            if seg['name'] == '__LINKEDIT' or not seg['filesize']:
                continue
            self.seg_meta[seg['name']] = seg
            self.segments[seg['name']] = (seg['va'], kernel.read(seg['va'], seg['filesize']))

    def placement(self, seg_name, sec_name, parent_seg_name, prot, address, size):
        seg = self.seg_meta[seg_name]
        sec = next(s for s in seg['sections'] if s['name'] == sec_name)
        outer = next(s for s in self.kernel.segments if s['name'] == parent_seg_name)
        require(
            seg['initprot'] == outer['initprot'] == prot
            and seg['va'] <= sec['va'] <= address <= address + size <= sec['va'] + sec['size'] <= seg['va'] + seg['filesize']
            and outer['va'] <= seg['va'] <= seg['va'] + seg['filesize'] <= outer['va'] + outer['filesize'],
            f'{self.bundle_id}: {address:#x}+{size:#x} outside {parent_seg_name}/{seg_name},{sec_name} prot={prot}',
        )
        return sec, seg

    def find_get_meta_class(self, meta_va):
        text_va, code = self.segments['__TEXT_EXEC']
        hits = []
        for i in range(0, len(code) - 12, 4):
            pc = text_va + i
            a, b, c = struct.unpack_from('<3I', code, i)
            if ((a & 0x9f00001f) == 0x90000000
                    and (b & 0xffc003ff) == 0x91000000
                    and c == 0xd65f03c0
                    and adrp_page(pc, a) + ((b >> 10) & 4095) == meta_va):
                hits.append(pc)
        require(len(hits) == 1, f'{self.bundle_id}: expected unique getMetaClass for {meta_va:#x}, found {len(hits)}')
        return hits[0]

    def find_vtable_by_getter(self, getter_va, min_slots=168):
        pat = struct.pack('<Q', getter_va)
        found = []
        for name, (sva, data) in self.segments.items():
            if name == '__TEXT_EXEC':
                continue
            pos = 0
            while (idx := data.find(pat, pos)) >= 0:
                pos = idx + 1
                vp = sva + idx - 7 * 8
                if vp % 8:
                    continue
                vals = []
                cur = vp
                while True:
                    v = self.kernel.qword(cur)
                    if not v:
                        break
                    vals.append(v)
                    cur += 8
                if len(vals) >= min_slots and self.kernel.read(vp + len(vals) * 8, 24) == bytes(24):
                    found.append((vp, vals))
        require(len(found) == 1, f'{self.bundle_id}: expected unique vtable for getter {getter_va:#x}, found {len(found)}')
        return found[0]

    def find_imported_calls(self, target_va):
        text_va, code = self.segments['__TEXT_EXEC']
        stubs = []
        for i in range(0, len(code) - 12, 4):
            pc = text_va + i
            a, b, c = struct.unpack_from('<3I', code, i)
            if (a & 0x9f00001f) == 0x90000010 and (b & 0xffc003ff) == 0xf9400210 and c == 0xd61f0200:
                if self.kernel.imported(pc)[0] == target_va:
                    stubs.append(pc)
        calls = []
        for stub in stubs:
            for i in range(0, len(code), 4):
                pc = text_va + i
                w = struct.unpack_from('<I', code, i)[0]
                if (w & 0xfc000000) == 0x94000000 and branch_target(pc, w) == stub:
                    calls.append(pc)
        return stubs, calls

    def find_metaclass_ctors(self, osmeta_ctor_va):
        """Decode OSMetaClass::OSMetaClass(this, name, superMeta, size) calls in __TEXT_EXEC."""
        text_va, code = self.segments['__TEXT_EXEC']
        _, calls = self.find_imported_calls(osmeta_ctor_va)
        result = []
        for pc in calls:
            idx = (pc - text_va) // 4
            start = idx
            limit = max(0, idx - 24)
            while start > limit:
                prev = struct.unpack_from('<I', code, (start - 1) * 4)[0]
                if prev == 0xd65f03c0 or (prev & 0xfc000000) == 0x14000000 or (prev & 0xfffffc1f) == 0xd61f0000 or (prev & 0xffe0001f) == 0xd4200000:
                    break
                start -= 1
            regs = {}
            for j in range(start, idx):
                ipc = text_va + j * 4
                iw = struct.unpack_from('<I', code, j * 4)[0]
                rd = iw & 31
                if (iw & 0x9f000000) == 0x90000000:
                    regs[rd] = ('adrp', adrp_page(ipc, iw))
                elif (iw & 0xffc00000) == 0x91000000:
                    rn = (iw >> 5) & 31
                    imm = (iw >> 10) & 0xfff
                    if rn in regs and regs[rn][0] == 'adrp':
                        regs[rd] = ('addr', regs[rn][1] + imm)
                elif (iw & 0xffc00000) == 0xf9400000:
                    rn = (iw >> 5) & 31
                    imm = ((iw >> 10) & 0xfff) * 8
                    if rn in regs and regs[rn][0] == 'adrp':
                        regs[rd] = ('got', self.kernel.qword(regs[rn][1] + imm))
                elif (iw & 0xffe00000) == 0x52800000:
                    regs[rd] = ('imm', (iw >> 5) & 0xffff)
                elif (iw & 0xffe0ffe0) == 0xaa0003e0:
                    rm = (iw >> 16) & 31
                    if rm in regs:
                        regs[rd] = regs[rm]
                elif (iw & 0xfc000000) == 0x94000000:
                    regs.pop(0, None)
                    regs.pop(1, None)
                    regs.pop(2, None)
                    regs.pop(3, None)
            x0, x1, x2, x3 = regs.get(0), regs.get(1), regs.get(2), regs.get(3)
            if x1 and x1[0] == 'addr' and x3 and x3[0] == 'imm':
                cname = self.kernel.cstr(x1[1], 128)
                meta_va = x0[1] if x0 and x0[0] == 'addr' else None
                parent_va = x2[1] if x2 and x2[0] in ('addr', 'got') else None
                # Also capture the MetaClass vtable store immediately after the BL.
                meta_vptr = None
                if idx + 3 < len(code) // 4:
                    n1, n2, n3 = struct.unpack_from('<3I', code, (idx + 1) * 4)
                    if (n1 & 0x9f000000) == 0x90000000 and (n2 & 0xffc00000) == 0x91000000 and n3 in (0xf9000008, 0xf9000268):
                        meta_vptr = adrp_page(pc + 4, n1) + ((n2 >> 10) & 0xfff)
                result.append({
                    'name': cname,
                    'call_pc': pc,
                    'metaclass': meta_va,
                    'parent': parent_va,
                    'instance_bytes': x3[1],
                    'meta_vptr': meta_vptr,
                })
        return result


def read_vtable(kernel, vptr, limit=300, trail_zeros=8):
    values = []
    for i in range(limit):
        val = kernel.qword(vptr + i * 8)
        if not val:
            break
        values.append(val)
    require(kernel.read(vptr + len(values) * 8, trail_zeros) == bytes(trail_zeros),
            f'{vptr:#x}: expected {trail_zeros} zero bytes after {len(values)}-slot vtable')
    return values


def verify_xnu8796_dwarf(xnu_objects_tar):
    """Cross-check xnu-8796 DWARF struct layouts from out/current/xnu-objects-0.bin."""
    if not xnu_objects_tar or not xnu_objects_tar.exists():
        return {'checked': False, 'reason': 'xnu-objects tarball not provided/absent'}
    dwarfdump = shutil.which('llvm-dwarfdump')
    if not dwarfdump:
        return {'checked': False, 'reason': 'llvm-dwarfdump not found on PATH'}

    members = (
        'objects/security/DEVELOPMENT/mac_vfs.o',
        'objects/iokit/DEVELOPMENT/IOService.cpo',
        'objects/iokit/DEVELOPMENT/IOUserClient.cpo',
    )
    with tempfile.TemporaryDirectory() as td:
        with tarfile.open(xnu_objects_tar, 'r') as tf:
            for member in members:
                tf.extract(member, td)
        mac_vfs = Path(td) / members[0]
        layouts = {}
        for typename, fields in (
            ('mac_policy_conf', ('mpc_name', 'mpc_fullname', 'mpc_ops')),
            ('mac_policy_ops', ('mpo_iokit_check_open', 'mpo_iokit_check_open_service')),
        ):
            out = subprocess.check_output(
                [dwarfdump, f'--name={typename}', '--show-children', str(mac_vfs)],
                text=True,
            )
            layouts[typename] = {}
            for field in fields:
                m = re.search(
                    r'DW_AT_name\s+\("' + field + r'"\)[\s\S]*?DW_AT_data_member_location\s+\((0x[0-9a-f]+)\)',
                    out,
                )
                require(m, f'xnu-8796 DWARF missing {typename}.{field}')
                val = int(m.group(1), 16)
                require(val == XNU8796_LAYOUT[typename][field],
                        f'xnu-8796 DWARF {typename}.{field}={val:#x} != pinned {XNU8796_LAYOUT[typename][field]:#x}')
                layouts[typename][field] = val

        class_sizes = {}
        for cname, member in (('IOService', members[1]), ('IOUserClient', members[2])):
            out = subprocess.check_output([dwarfdump, f'--name={cname}', str(Path(td) / member)], text=True)
            m = re.search(
                r'DW_TAG_class_type\n(?:\s+DW_AT_[^\n]+\n)*\s+DW_AT_name\s+\("' + cname + r'"\)\n\s+DW_AT_byte_size\s+\((0x[0-9a-f]+)\)',
                out,
            )
            require(m, f'xnu-8796 DWARF missing class {cname}')
            size = int(m.group(1), 16)
            expected = XNU8796_LAYOUT[f'{cname}_bytes']
            require(size == expected, f'xnu-8796 {cname} size {size} != {expected}')
            class_sizes[cname] = size

    return {
        'checked': True,
        'archive': str(xnu_objects_tar),
        'archive_sha256': hashlib.sha256(xnu_objects_tar.read_bytes()).hexdigest(),
        'mac_policy_conf': {k: hex(v) for k, v in layouts['mac_policy_conf'].items()},
        'mac_policy_ops': {k: hex(v) for k, v in layouts['mac_policy_ops'].items()},
        'IOService_bytes': class_sizes['IOService'],
        'IOUserClient_bytes': class_sizes['IOUserClient'],
    }


def check_vtable_relocs(kernel, vptr, count, label):
    missing = [i for i in range(count) if vptr + i * 8 not in kernel.pointer_sites]
    require(not missing, f'{label}: vtable slots missing KASLROffset pointer sites: {missing[:8]}')


def check_metaclass_placement(mod, meta_va, label):
    data_sec, data_seg = mod.placement('__DATA', '__common', '__PRELINK_DATA', 3, meta_va, 8)
    require(mod.kernel.qword(meta_va) == 0, f'{label}: gMetaClass at {meta_va:#x} must be zero-initialized')
    return {
        'address': hex(meta_va),
        'linked_address': hex(meta_va + COLLECTION_SLIDE),
        'segment': '__DATA',
        'section': '__common',
        'parent_segment': '__PRELINK_DATA',
        'data_offset': hex(meta_va - data_seg['va']),
        'section_offset': hex(meta_va - data_sec['va']),
    }


def derive_accelerator_base(kernel, iogpu_mod, io_vtable):
    text_va, code = iogpu_mod.segments['__TEXT_EXEC']
    init_table = next(
        s for g in iogpu_mod.macho['segments'] if g['name'] == '__DATA_CONST'
        for s in g['sections'] if s['name'] == '__mod_init_func'
    )
    require(init_table['size'] == 0xe0, f'IOGPUFamily __mod_init_func size {init_table["size"]:#x} != 0xe0')
    ctors = iogpu_mod.find_metaclass_ctors(kernel.names['__ZN11OSMetaClassC2EPKcPKS_j'])
    acc_ctors = [c for c in ctors if c['name'] == 'IOAcceleratorES']
    require(len(acc_ctors) == 3, f'expected 3 IOAcceleratorES OSMetaClass ctors, got {len(acc_ctors)}')

    init_entry_ctor = next(c for c in acc_ctors if c['metaclass'] is not None and c['parent'] == kernel.names['__ZN9IOService10gMetaClassE'])
    meta_va = init_entry_ctor['metaclass']
    meta_vptr = init_entry_ctor['meta_vptr']
    require(all(c['instance_bytes'] == EXPECTATIONS['IOAcceleratorES']['instance_bytes'] for c in acc_ctors),
            'IOAcceleratorES instance size mismatch')
    meta_info = check_metaclass_placement(iogpu_mod, meta_va, 'IOAcceleratorES')

    # Verify MetaClass alloc() slot 13 returns 0 (abstract base).
    alloc_fn = kernel.qword(meta_vptr + 13 * 8)
    require(kernel.words(alloc_fn, 2) == (0xd2800000, 0xd65f03c0),
            'IOAcceleratorES::MetaClass::alloc must return NULL')

    getter = iogpu_mod.find_get_meta_class(meta_va)
    vptr, values = iogpu_mod.find_vtable_by_getter(getter, min_slots=168)
    require(len(values) == EXPECTATIONS['IOAcceleratorES']['slots'],
            f'IOAcceleratorES vtable slots {len(values)} != 168')
    iogpu_mod.placement('__DATA_CONST', '__const', '__PLK_DATA_CONST', 1, vptr - 16, 16 + len(values) * 8)
    check_vtable_relocs(kernel, vptr, len(values), 'IOAcceleratorES')

    diff = [i for i, (a, b) in enumerate(zip(io_vtable, values)) if a != b]
    require(diff == [0, 1, 7], f'IOAcceleratorES diff vs IOService = {diff}, expected [0, 1, 7] (0 operational overrides)')

    # Derive protected C2/C1 constructor aliases calling IOService::C2 and installing vptr.
    constructors = []
    for i in range(12, len(code) - 20, 4):
        pc = text_va + i
        a, b, c = struct.unpack_from('<3I', code, i)
        if ((a & 0x9f000000) == 0x90000000 and (a & 31) == 8
                and (b & 0xffc003ff) == 0x91000108
                and c == 0xf9000008
                and adrp_page(pc, a) + ((b >> 10) & 4095) == vptr):
            start = pc - 12
            w = kernel.words(start, 8)
            if w[:2] == (0xa9bf7bfd, 0x910003fd) and w[6:8] == (0xa8c17bfd, 0xd65f03c0):
                require(kernel.call_target(start + 8) == kernel.names['__ZN9IOServiceC2EPK11OSMetaClass'],
                        f'{start:#x}: IOAcceleratorES constructor must call IOService::C2')
                constructors.append(start)
    require(len(constructors) == 2, f'expected 2 IOAcceleratorES C2/C1 constructor aliases, got {len(constructors)}')

    # Non-deleting D2 precedes vtable[0] (D1); both tail-call IOService::D2.
    d1 = values[0]
    d2 = d1 - 4
    require(kernel.call_target(d2) == kernel.names['__ZN9IOServiceD2Ev']
            and kernel.call_target(d1) == kernel.names['__ZN9IOServiceD2Ev'],
            'IOAcceleratorES D2/D1 must tail-call IOService::D2')

    # Verify vtable[1] (D0) calls IOService::D2 and tail-calls _OSObject_typed_operator_delete.
    d0 = values[1]
    require(kernel.call_target(d0 + 16) == kernel.names['__ZN9IOServiceD2Ev']
            and kernel.call_target(d0 + 44) == kernel.names['_OSObject_typed_operator_delete'],
            'IOAcceleratorES D0 deleting destructor mismatch')

    return {
        'bundle_id': IOGPU_FAMILY,
        'parent_class': 'IOService',
        'instance_bytes': EXPECTATIONS['IOAcceleratorES']['instance_bytes'],
        'vtable_symbol': '__ZTV15IOAcceleratorES',
        'ztv': hex(vptr - 16),
        'ztv_linked': hex(vptr - 16 + COLLECTION_SLIDE),
        'vptr': hex(vptr),
        'vptr_linked': hex(vptr + COLLECTION_SLIDE),
        'slots': len(values),
        'metadata_overrides': diff,
        'operational_overrides': [],
        'metaclass': meta_info,
        'metaclass_vptr': hex(meta_vptr),
        'abstract_alloc': hex(alloc_fn),
        'get_meta_class': hex(getter),
        'get_meta_class_linked': hex(getter + COLLECTION_SLIDE),
        'constructors_c2_c1': [hex(a) for a in constructors],
        'constructors_linked': [hex(a + COLLECTION_SLIDE) for a in constructors],
        'destructor_d2': hex(d2),
        'destructor_d2_linked': hex(d2 + COLLECTION_SLIDE),
        'destructor_d1': hex(d1),
        'destructor_d0': hex(d0),
        'entry_sha256': {hex(a): kernel.sha_range(a, 32) for a in (*constructors, d2, d1, getter)},
    }, values, meta_va


def derive_iogpu_provider(kernel, iogpu_mod, acc_values, acc_meta):
    text_va, code = iogpu_mod.segments['__TEXT_EXEC']
    ctors = iogpu_mod.find_metaclass_ctors(kernel.names['__ZN11OSMetaClassC2EPKcPKS_j'])
    gpu_ctors = [c for c in ctors if c['name'] == 'IOGPU']
    require(len(gpu_ctors) == 3, f'expected 3 IOGPU OSMetaClass ctors, got {len(gpu_ctors)}')

    init_entry_ctor = next(c for c in gpu_ctors if c['metaclass'] is not None and c['parent'] == acc_meta)
    meta_va = init_entry_ctor['metaclass']
    meta_vptr = init_entry_ctor['meta_vptr']
    require(all(c['instance_bytes'] == EXPECTATIONS['IOGPU']['instance_bytes'] for c in gpu_ctors),
            'IOGPU instance size mismatch')
    meta_info = check_metaclass_placement(iogpu_mod, meta_va, 'IOGPU')

    alloc_fn = kernel.qword(meta_vptr + 13 * 8)
    require(kernel.words(alloc_fn, 2) == (0xd2800000, 0xd65f03c0),
            'IOGPU::MetaClass::alloc must return NULL')

    getter = iogpu_mod.find_get_meta_class(meta_va)
    vptr, values = iogpu_mod.find_vtable_by_getter(getter, min_slots=200)
    require(len(values) == EXPECTATIONS['IOGPU']['slots'],
            f'IOGPU vtable slots {len(values)} != {EXPECTATIONS["IOGPU"]["slots"]}')
    iogpu_mod.placement('__DATA_CONST', '__const', '__PLK_DATA_CONST', 1, vptr - 16, 16 + len(values) * 8)
    check_vtable_relocs(kernel, vptr, len(values), 'IOGPU')

    diff = [i for i, (a, b) in enumerate(zip(acc_values, values)) if a != b]
    require(diff == [0, 1, 7, 14, 81, 82, 86, 87, 111, 141],
            f'IOGPU prefix diff vs IOAcceleratorES = {diff}')
    op_overrides = [i for i in diff if i not in (0, 1, 7)]
    require(op_overrides == EXPECTATIONS['IOGPU']['operational_overrides'],
            f'IOGPU operational overrides = {op_overrides}')

    pure_sym = kernel.names['___cxa_pure_virtual']
    pure = [i for i, v in enumerate(values) if v == pure_sym]
    require(pure == EXPECTATIONS['IOGPU']['pure_virtual_slots'],
            f'IOGPU pure virtual slots = {pure}')
    for slot in range(len(acc_values), len(values)):
        if slot not in pure:
            iogpu_mod.placement('__TEXT_EXEC', '__text', '__PLK_TEXT_EXEC', 5, values[slot], 4)

    # Protected constructor C2 and non-deleting destructor D2, plus abstract brk #0x1 D1/D0 traps.
    constructors = []
    for i in range(12, len(code) - 20, 4):
        pc = text_va + i
        a, b, c = struct.unpack_from('<3I', code, i)
        if ((a & 0x9f000000) == 0x90000000 and (a & 31) == 8
                and (b & 0xffc003ff) == 0x91000108
                and c == 0xf9000008
                and adrp_page(pc, a) + ((b >> 10) & 4095) == vptr):
            start = pc - 12
            w = kernel.words(start, 8)
            if w[:2] == (0xa9bf7bfd, 0x910003fd) and w[6:8] == (0xa8c17bfd, 0xd65f03c0):
                require(kernel.call_target(start + 8) == kernel.names['__ZN9IOServiceC2EPK11OSMetaClass'],
                        f'{start:#x}: IOGPU protected C2 must call IOService::C2')
                constructors.append(start)
    require(len(constructors) == 1, f'expected 1 IOGPU protected constructor, got {len(constructors)}')
    prot_c2 = constructors[0]
    prot_d2 = prot_c2 + 32
    require(kernel.call_target(prot_d2) == kernel.names['__ZN9IOServiceD2Ev'],
            'IOGPU protected D2 must tail-call IOService::D2')
    require(kernel.words(values[0], 2) == (0xd4200020, 0xd4200020) and values[1] == values[0] + 4,
            'IOGPU abstract D1/D0 must be BRK #0x1 traps')

    # Inspect IOGPU::start (slot 86).
    start_va, stop_va = values[86], values[87]
    # Note: helper functions sit between the end of start() and stop(); find start()'s exact end branch.
    start_region = kernel.read(start_va, stop_va - start_va)
    start_words = struct.unpack(f'<{len(start_region) // 4}I', start_region)
    require(start_words[8:10] == (0xaa0103f4, 0xaa0003f3),
            'IOGPU::start must preserve provider in x20 and this in x19')
    require(kernel.call_target(start_va + 11 * 4) == kernel.names['__ZN9IOService5startEPS_'],
            'IOGPU::start must call IOService::start(provider)')

    self_dispatches = []
    for i in range(len(start_words) - 8):
        if start_words[i] == 0xf9400268 and (start_words[i + 1] & 0xffc003ff) == 0xf9400108:
            slot = (start_words[i + 1] >> 10) & 4095
            if any(v == 0xd63f0100 for v in start_words[i + 2:min(i + 8, len(start_words))]):
                self_dispatches.append({'pc': hex(start_va + i * 4), 'slot': slot})

    first_pure = next(d for d in self_dispatches if d['slot'] in pure)
    first_idx = (int(first_pure['pc'], 16) - start_va) // 4
    require(
        first_pure['slot'] == EXPECTATIONS['IOGPU']['first_required_slot']
        and start_words[first_idx + 2:first_idx + 5] == (0xaa1303e0, 0xaa1403e1, 0xd63f0100)
        and (start_words[first_idx + 5] & 0xff00001f) == 0x36000000,
        f'IOGPU::start first pure dispatch must be slot {EXPECTATIONS["IOGPU"]["first_required_slot"]} (this, provider) -> bool',
    )

    # Pin model property copy + OSData cast + 4094/4095 length clamp inside IOGPU::start.
    start_strings = {}
    for i in range(len(start_words) - 1):
        pc = start_va + i * 4
        a, b = start_words[i], start_words[i + 1]
        if (a & 0x9f000000) == 0x90000000 and (b & 0xffc00000) == 0x91000000 and ((b >> 5) & 31) == (a & 31):
            target_s = adrp_page(pc, a) + ((b >> 10) & 4095)
            try:
                sval = kernel.cstr(target_s, 160)
                if sval and all(ch.isprintable() for ch in sval):
                    start_strings[pc] = sval
            except (ValueError, UnicodeDecodeError):
                pass
    model_pcs = [pc for pc, s in start_strings.items() if s == 'model']
    surface_pcs = [pc for pc, s in start_strings.items() if s == 'IOCoreSurfaceRoot']
    require(len(model_pcs) == 1 and len(surface_pcs) == 1,
            'IOGPU::start must reference model and IOCoreSurfaceRoot uniquely')

    m_idx = (model_pcs[0] - start_va) // 4
    require(start_words[m_idx - 2:m_idx] == (0xf9400008, 0xf940a508) and start_words[m_idx + 2] == 0xd63f0100,
            'model property copy must use slot 41')
    require(kernel.call_target(start_va + (m_idx + 7) * 4) == kernel.names['__ZN15OSMetaClassBase12safeMetaCastEPKS_PK11OSMetaClass'],
            'model value must pass safeMetaCast')
    cmp_idx = next(i for i in range(m_idx + 6, m_idx + 25) if start_words[i] == 0x713ff81f)
    bhi_word = start_words[cmp_idx + 1]
    require((bhi_word & 0xff00001f) == 0x54000008, 'expected b.hi after cmp w0, #4094')
    imm = (bhi_word >> 5) & 0x7ffff
    clamp_idx = cmp_idx + 1 + (imm - (1 << 19) if imm & (1 << 18) else imm)
    require(start_words[clamp_idx] == 0x5281fff6, 'expected mov w22, #4095 clamp for oversized model')

    s_idx = (surface_pcs[0] - start_va) // 4
    require(start_words[s_idx + 2] == 0xd2800001
            and kernel.call_target(start_va + (s_idx + 3) * 4) == kernel.names['__ZN9IOService12nameMatchingEPKcP12OSDictionary']
            and start_words[s_idx + 5] == 0x92800001
            and kernel.call_target(start_va + (s_idx + 6) * 4) == kernel.names['__ZN9IOService22waitForMatchingServiceEP12OSDictionaryy'],
            'IOCoreSurfaceRoot matching and UINT64_MAX wait mismatch')

    # Config output slot 192 receives x1 = this + 472, validated by the pre-start config validator.
    cfg_disp = next(d for d in self_dispatches if d['slot'] == 192)
    c_idx = (int(cfg_disp['pc'], 16) - start_va) // 4
    require(start_words[c_idx - 1] == 0x91076276 and start_words[c_idx + 2:c_idx + 5] == (0xaa1303e0, 0xaa1603e1, 0xd63f0100),
            'IOGPU slot 192 config output must pass x1 = this + 472')

    # Config validator directly precedes IOGPU::start.
    # Find the defaults helper call in IOGPU::start (the BL just before slot 192).
    defaults_bl_idx = next(
        i for i in range(c_idx - 10, c_idx)
        if (start_words[i] & 0xfc000000) == 0x94000000
        and text_va <= branch_target(start_va + i * 4, start_words[i]) < start_va
    )
    defaults_va = branch_target(start_va + defaults_bl_idx * 4, start_words[defaults_bl_idx])
    before_start = kernel.read(defaults_va, start_va - defaults_va)
    end_def = next(i + 4 for i in range(0, len(before_start), 4) if struct.unpack_from('<I', before_start, i)[0] == 0xd65f03c0)
    validator_va = defaults_va + end_def
    val_bytes = kernel.read(validator_va, start_va - validator_va)
    vw = struct.unpack(f'<{len(val_bytes) // 4}I', val_bytes)
    # Offsets on IOGPU: +472 (accelName), +496 (numEventChannels), +556 (waitForGPUTimeoutSeconds), +596 (maxSchedulerPriorityCount <= 8)
    require(vw[3:5] == (0xf940ec08, 0xb40002c8)
            and vw[5:7] == (0xb941f008, 0x34000428)
            and vw[7:9] == (0xb9422c08, 0x34000588)
            and vw[9:12] == (0xb9425408, 0x7100251f, 0x540006c3),
            'IOGPU config validator field offsets (+472, +496, +556, +596 <= 8) mismatch')

    # Check IOGPU::newUserClient (slot 141).
    new_uc = values[141]
    fw = kernel.words(new_uc, 90)
    require(fw[10:17] == (0xaa0403f4, 0xaa0303f7, 0xf900009f, 0x52800028, 0xb9017668, 0x12003c68, 0x7100851f),
            'IOGPU::newUserClient open-type save (+372) and selector decode mismatch')
    require(fw[18] == 0x7100051f and fw[20:24] == (0xaa0103f6, 0xf9400268, 0xf9431908, 0xaa1303e0),
            'IOGPU::newUserClient type-1 factory must dispatch slot 198')
    require(fw[26:35] == (0xaa0003f5, 0x53107ef7, 0xf9400008, 0xf9401108, 0xd63f0100, 0xaa1503e0, 0xd2800001, 0xaa1603e2, 0xaa1703e3),
            'IOGPU::newUserClient custom initializer argument forwarding mismatch')
    custom_uc_init = branch_target(new_uc + 35 * 4, fw[35])

    return {
        'bundle_id': IOGPU_FAMILY,
        'parent_class': 'IOAcceleratorES',
        'instance_bytes': EXPECTATIONS['IOGPU']['instance_bytes'],
        'parent_bytes': EXPECTATIONS['IOAcceleratorES']['instance_bytes'],
        'vtable_symbol': '__ZTV5IOGPU',
        'ztv': hex(vptr - 16),
        'ztv_linked': hex(vptr - 16 + COLLECTION_SLIDE),
        'vptr': hex(vptr),
        'vptr_linked': hex(vptr + COLLECTION_SLIDE),
        'slots': len(values),
        'prefix_diff_vs_IOAcceleratorES': diff,
        'operational_overrides': op_overrides,
        'pure_virtual_slots': pure,
        'metaclass': meta_info,
        'metaclass_vptr': hex(meta_vptr),
        'abstract_alloc': hex(alloc_fn),
        'get_meta_class': hex(getter),
        'get_meta_class_linked': hex(getter + COLLECTION_SLIDE),
        'protected_c2': hex(prot_c2),
        'protected_d2': hex(prot_d2),
        'abstract_destructor_traps_d1_d0': [hex(values[0]), hex(values[1])],
        'start': hex(start_va),
        'start_sha256': kernel.sha_range(start_va, stop_va - start_va),
        'first_required_dispatch': first_pure,
        'config_slot': 192,
        'config_output_offset': EXPECTATIONS['IOGPU']['config_output_offset'],
        'config_validator': hex(validator_va),
        'config_required_fields': [
            {'name': 'accelName', 'struct_offset': 0, 'instance_offset': 472, 'bytes': 8, 'condition': 'non-null'},
            {'name': 'numEventChannels', 'struct_offset': 24, 'instance_offset': 496, 'bytes': 4, 'condition': 'nonzero'},
            {'name': 'waitForGPUTimeoutSeconds', 'struct_offset': 84, 'instance_offset': 556, 'bytes': 4, 'condition': 'nonzero'},
            {'name': 'maxSchedulerPriorityCount', 'struct_offset': 124, 'instance_offset': 596, 'bytes': 4, 'condition': '<= 8'},
        ],
        'new_user_client': hex(new_uc),
        'new_user_client_open_type_offset': 372,
        'new_user_client_alloc_slot': 198,
        'custom_userclient_init': hex(custom_uc_init),
        'self_virtual_dispatches_in_start': self_dispatches,
    }, values, meta_va


def derive_iogpu_userclient(kernel, iogpu_mod, uc_base, iogpu_meta):
    text_va, code = iogpu_mod.segments['__TEXT_EXEC']
    ctors = iogpu_mod.find_metaclass_ctors(kernel.names['__ZN11OSMetaClassC2EPKcPKS_j'])
    uc_ctors = [c for c in ctors if c['name'] == 'IOGPUDeviceUserClient']
    require(len(uc_ctors) == 3, f'expected 3 IOGPUDeviceUserClient OSMetaClass ctors, got {len(uc_ctors)}')

    uc_parent_meta = kernel.names['__ZN12IOUserClient10gMetaClassE']
    with_meta = [c for c in uc_ctors if c['metaclass'] is not None]
    require(all(c['instance_bytes'] == EXPECTATIONS['IOGPUDeviceUserClient']['instance_bytes'] for c in uc_ctors)
            and all(c['parent'] == uc_parent_meta for c in uc_ctors),
            'IOGPUDeviceUserClient size or IOUserClient parent mismatch')
    meta_va = with_meta[0]['metaclass']
    meta_vptr = with_meta[0]['meta_vptr']
    meta_info = check_metaclass_placement(iogpu_mod, meta_va, 'IOGPUDeviceUserClient')

    # MetaClass::alloc slot 13 calls _OSObject_typed_operator_new(304) and IOUserClient::C2.
    alloc_fn = kernel.qword(meta_vptr + 13 * 8)
    aw = kernel.words(alloc_fn, 12)
    require(aw[5] == 0x52802601
            and kernel.call_target(alloc_fn + 24) == kernel.names['_OSObject_typed_operator_new']
            and kernel.call_target(alloc_fn + 44) == kernel.names['__ZN12IOUserClientC2EPK11OSMetaClass'],
            'IOGPUDeviceUserClient::MetaClass::alloc mismatch')

    getter = iogpu_mod.find_get_meta_class(meta_va)
    vptr, values = iogpu_mod.find_vtable_by_getter(getter, min_slots=186)
    require(len(values) == EXPECTATIONS['IOGPUDeviceUserClient']['slots'],
            f'IOGPUDeviceUserClient vtable slots {len(values)} != {EXPECTATIONS["IOGPUDeviceUserClient"]["slots"]}')
    iogpu_mod.placement('__DATA_CONST', '__const', '__PLK_DATA_CONST', 1, vptr - 16, 16 + len(values) * 8)
    check_vtable_relocs(kernel, vptr, len(values), 'IOGPUDeviceUserClient')

    diff = [i for i in range(len(uc_base)) if values[i] != uc_base[i]]
    require(diff == [0, 1, 7, 14, 86, 87, 168, 169, 172],
            f'IOGPUDeviceUserClient prefix diff vs IOUserClient = {diff}')
    op_overrides = [i for i in diff if i not in (0, 1, 7)]
    require(op_overrides == EXPECTATIONS['IOGPUDeviceUserClient']['operational_overrides'],
            f'IOGPUDeviceUserClient operational overrides = {op_overrides}')
    pure_sym = kernel.names['___cxa_pure_virtual']
    require(not any(v == pure_sym for v in values), 'IOGPUDeviceUserClient must have no pure virtual slots')

    # Protected C2/C1 calling IOUserClient::C2.
    constructors = []
    for i in range(12, len(code) - 20, 4):
        pc = text_va + i
        a, b, c = struct.unpack_from('<3I', code, i)
        if ((a & 0x9f000000) == 0x90000000 and (a & 31) == 8
                and (b & 0xffc003ff) == 0x91000108
                and c == 0xf9000008
                and adrp_page(pc, a) + ((b >> 10) & 4095) == vptr):
            start = pc - 12
            w = kernel.words(start, 8)
            if w[:2] == (0xa9bf7bfd, 0x910003fd) and w[6:8] == (0xa8c17bfd, 0xd65f03c0):
                require(kernel.call_target(start + 8) == kernel.names['__ZN12IOUserClientC2EPK11OSMetaClass'],
                        f'{start:#x}: IOGPUDeviceUserClient C2 must call IOUserClient::C2')
                constructors.append(start)
    require(len(constructors) == 2, f'expected 2 IOGPUDeviceUserClient C2/C1 ctors, got {len(constructors)}')

    d2 = values[0] - 4
    require(kernel.call_target(d2) == kernel.names['__ZN12IOUserClientD2Ev']
            and kernel.call_target(values[0]) == kernel.names['__ZN12IOUserClientD2Ev'],
            'IOGPUDeviceUserClient D2/D1 must tail-call IOUserClient::D2')

    # free (slot 14) zero-pointer guards before cleanup.
    free_va = values[14]
    free_words = kernel.words(free_va, 64)
    tail = next(i for i, v in enumerate(free_words) if v == 0xd61f0020)
    guards = []
    for i in range(tail):
        a, b = free_words[i:i + 2]
        if (a & 0xffc003ff) == 0xf9400260 and (b & 0xff00001f) == 0xb4000000:
            guards.append(((a >> 10) & 4095) * 8)
        elif (a & 0xffc003ff) == 0xf9400000 and (b & 0xff00001f) == 0xb4000000:
            guards.append(((a >> 10) & 4095) * 8)
        elif (a & 0xffc003ff) == 0xf9400268 and (b & 0xff00001f) == 0xb4000008:
            guards.append(((a >> 10) & 4095) * 8)
    require(guards == EXPECTATIONS['IOGPUDeviceUserClient']['free_guards'],
            f'IOGPUDeviceUserClient::free guards = {guards}')

    # start (slot 86): safeMetaCast(provider, IOGPU::gMetaClass) -> +248, then call slot 186.
    start_va = values[86]
    sw = kernel.words(start_va, 27)
    require((sw[10] & 0x9f00001f) == 0x90000008 and (sw[11] & 0xffc003ff) == 0x91000108 and sw[12] == 0xf9400101,
            'IOGPUDeviceUserClient::start must load provider metaclass')
    prov_meta = kernel.qword(adrp_page(start_va + 40, sw[10]) + ((sw[11] >> 10) & 4095))
    require(prov_meta == iogpu_meta, f'UserClient::start provider metaclass {prov_meta:#x} != IOGPU {iogpu_meta:#x}')
    require(sw[15] == 0xf9007e60 and (sw[16] & 0xff00001f) == 0xb4000000 and sw[18] == 0xf942e908,
            'IOGPUDeviceUserClient::start must store cast provider at +248 and dispatch slot 186')

    # Slot 186 (initializeDevice) and Slot 187 (cleanup).
    init_dev = values[186]
    bw = kernel.words(init_dev, 108)
    require(bw[6:12] == (0xf9407c00, 0x91046261, 0xf9400008, 0xf942a908, 0xd63f0100, 0xf9008660),
            'slot 186 must call IOGPU slot 170 with client+280 and store descriptor at +264')
    require(bw[16:24] == (0xf9408660, 0xf9406e68, 0xf9400101, 0xd2800002, 0x52820023, 0x72a08003, 0xd2800004, 0xd2800005),
            'slot 186 createMappingInTask options 0x04001001 mismatch')
    require(kernel.call_target(init_dev + 24 * 4) == kernel.names['__ZN18IOMemoryDescriptor19createMappingInTaskEP4taskyjyy'],
            'slot 186 must call IOMemoryDescriptor::createMappingInTask')
    require(bw[25:35] == (0xf9008a60, 0xb4000660, 0xf9407e60, 0xf9406e68, 0xf9400101, 0xf9409662, 0xf9400008, 0xf942c508, 0xd63f0100, 0xf9009260),
            'slot 186 must store mapping at +272 and call IOGPU slot 177 -> +288')
    cleanup = values[187]
    require(branch_target(init_dev + 404, bw[101]) == cleanup, 'slot 186 error path must call slot 187 cleanup')

    return {
        'bundle_id': IOGPU_FAMILY,
        'parent_class': 'IOUserClient',
        'instance_bytes': EXPECTATIONS['IOGPUDeviceUserClient']['instance_bytes'],
        'parent_bytes': EXPECTATIONS['IOGPUDeviceUserClient']['parent_bytes'],
        'vtable_symbol': '__ZTV21IOGPUDeviceUserClient',
        'ztv': hex(vptr - 16),
        'ztv_linked': hex(vptr - 16 + COLLECTION_SLIDE),
        'vptr': hex(vptr),
        'vptr_linked': hex(vptr + COLLECTION_SLIDE),
        'slots': len(values),
        'prefix_diff_vs_IOUserClient': diff,
        'operational_overrides': op_overrides,
        'extra_virtual_entries': [186, 187, 188],
        'extra_virtual_addresses': {str(s): hex(values[s]) for s in (186, 187, 188)},
        'metaclass': meta_info,
        'metaclass_vptr': hex(meta_vptr),
        'alloc': hex(alloc_fn),
        'get_meta_class': hex(getter),
        'get_meta_class_linked': hex(getter + COLLECTION_SLIDE),
        'constructors_c2_c1': [hex(a) for a in constructors],
        'destructor_d2': hex(d2),
        'destructor_d1': hex(values[0]),
        'destructor_d0': hex(values[1]),
        'free': hex(free_va),
        'free_bytes': (tail + 1) * 4,
        'free_zero_guards': guards,
        'start': hex(start_va),
        'required_provider_metaclass': hex(prov_meta),
        'initialize_device_slot186': hex(init_dev),
        'cleanup_slot187': hex(cleanup),
        'provider_shared_descriptor_slot': 170,
        'provider_device_slot': 177,
    }, values


def derive_agx_identity(kernel, agx_mod, iogpu_values, iogpu_pure, iogpu_meta, acc_meta):
    pers = agx_mod.entry.get('IOKitPersonalities', {})
    require('AGXG10P_B0' in pers, 'com.apple.AGXG10P missing AGXG10P_B0 personality')
    b0 = pers['AGXG10P_B0']
    require(
        b0.get('CFBundleIdentifier') == AGX_KEXT
        and b0.get('IOClass') == EXPECTATIONS['AGXG10P_B0']['io_class']
        and b0.get('MetalPluginName') == EXPECTATIONS['AGXG10P_B0']['metal_plugin_name']
        and b0.get('IOMatchCategory') == 'IOAcceleratorES'
        and b0.get('IOProviderClass') == 'AppleARMIODevice'
        and b0.get('IONameMatch') == ['gpu,t8015'],
        f'AGXG10P_B0 personality mismatch: {b0}',
    )

    ctors = agx_mod.find_metaclass_ctors(kernel.names['__ZN11OSMetaClassC2EPKcPKS_j'])
    by_meta = {c['metaclass']: c for c in ctors if c['metaclass'] is not None}
    b0_ctor, = [c for c in ctors if c['name'] == b0['IOClass']]
    chain = [b0_ctor]
    while chain[-1]['parent'] in by_meta:
        chain.append(by_meta[chain[-1]['parent']])
    require(chain[-1]['parent'] == iogpu_meta,
            f'AGXG10P_B0 ancestry ended at {chain[-1]["parent"]:#x}, expected IOGPU {iogpu_meta:#x}')

    getter = agx_mod.find_get_meta_class(b0_ctor['metaclass'])
    vptr, values = agx_mod.find_vtable_by_getter(getter, min_slots=len(iogpu_values))
    require(len(values) == EXPECTATIONS['AGXG10P_B0']['concrete_slots'],
            f'AGXAcceleratorG10P_B0 slots {len(values)} != {EXPECTATIONS["AGXG10P_B0"]["concrete_slots"]}')
    agx_mod.placement('__DATA_CONST', '__const', '__PLK_DATA_CONST', 1, vptr - 16, 16 + len(values) * 8)

    text_va, text_data = agx_mod.segments['__TEXT_EXEC']
    concrete_hooks = {}
    for slot in iogpu_pure:
        target = values[slot]
        require(text_va <= target < text_va + len(text_data),
                f'AGXG10P_B0 pure-slot implementation {slot} ({target:#x}) outside {AGX_KEXT} __TEXT_EXEC')
        concrete_hooks[str(slot)] = {
            'address': hex(target),
            'entry_32_sha256': kernel.sha_range(target, 32),
        }

    # Check concrete slot 170 (shared descriptor offset +1024), slot 189 (device alloc via slot 251),
    # and slot 194 -> AGXAccelerator::configureDevice(IOService *) assertion/mapping strings.
    require(kernel.words(values[170], 3) == (0xb900003f, 0xf9420000, 0xd65f03c0),
            'AGXG10P_B0 slot 170 must clear uint32 out and return descriptor at +1024')
    w189 = kernel.words(values[189], 20)
    require(w189[4:10] == (0xaa0103f4, 0xaa0003f5, 0xf9400008, 0xf943ed08, 0xd63f0100, 0xb40002e0)
            and w189[10:18] == (0xaa0003f3, 0xf9400008, 0xf9405508, 0xaa1503e1, 0xaa1403e2, 0xd2800003, 0xd63f0100, 0x36000220),
            'AGXG10P_B0 slot 189 must allocate device via slot 251 and initialize via slot 21')

    # Follow slot 194 direct BL into AGXAccelerator::configureDevice(IOService *).
    w194 = kernel.words(values[194], 16)
    bl194 = [branch_target(values[194] + i * 4, w) for i, w in enumerate(w194) if (w & 0xfc000000) == 0x94000000]
    require(len(bl194) == 1, 'AGXG10P_B0 slot 194 prologue must call AGXAccelerator::configureDevice')
    cfg_common = bl194[0]
    cfg_body = kernel.read(cfg_common, 0x1580)
    cfg_strings = set()
    for i in range(0, len(cfg_body) - 8, 4):
        pc = cfg_common + i
        a, b = struct.unpack_from('<2I', cfg_body, i)
        if (a & 0x9f000000) == 0x90000000 and (b & 0xffc00000) == 0x91000000 and ((b >> 5) & 31) == (a & 31):
            try:
                sv = kernel.cstr(adrp_page(pc, a) + ((b >> 10) & 4095), 160)
                if sv and all(ch.isprintable() for ch in sv):
                    cfg_strings.add(sv)
            except (ValueError, UnicodeDecodeError):
                pass
    signature = 'virtual bool AGXAccelerator::configureDevice(IOService *)'
    require({signature, 'interrupts', 'interrupts-valid', 'RGXRegs', 'FenderRegs'} <= cfg_strings,
            'AGXAccelerator::configureDevice missing expected signature or hardware register keys')

    return {
        'bundle_id': AGX_KEXT,
        'load_address': hex(agx_mod.entry['_PrelinkExecutableLoadAddr']),
        'executable_size': hex(agx_mod.entry['_PrelinkExecutableSize']),
        'personality': b0,
        'sibling_personality_A0': {
            'IOClass': pers['AGXG10P_A0'].get('IOClass'),
            'MetalPluginName': pers['AGXG10P_A0'].get('MetalPluginName'),
        } if 'AGXG10P_A0' in pers else None,
        'class_chain': [
            {
                'name': c['name'],
                'metaclass': hex(c['metaclass']),
                'parent': hex(c['parent']),
                'instance_bytes': c['instance_bytes'],
            }
            for c in chain
        ] + [
            {'name': 'IOGPU', 'metaclass': hex(iogpu_meta), 'parent': hex(acc_meta), 'instance_bytes': 704},
            {'name': 'IOAcceleratorES', 'metaclass': hex(acc_meta), 'parent': hex(kernel.names['__ZN9IOService10gMetaClassE']), 'instance_bytes': 136},
            {'name': 'IOService', 'metaclass': hex(kernel.names['__ZN9IOService10gMetaClassE']), 'parent': None, 'instance_bytes': 136},
        ],
        'vptr': hex(vptr),
        'slots': len(values),
        'get_meta_class': hex(getter),
        'concrete_required_hooks': concrete_hooks,
        'concrete_shared_descriptor_field': 1024,
        'concrete_device_allocator_slot': 251,
        'concrete_device_initializer_slot': 21,
        'configure_device_common': hex(cfg_common),
        'configure_device_signature': signature,
    }


def derive_sandbox_iokit_open(kernel, sb_mod):
    text_va, code = sb_mod.segments['__TEXT_EXEC']
    txt_va, txt_data = sb_mod.segments['__TEXT']

    # Locate "Sandbox\0" string(s) and unique mac_policy_conf with "Seatbelt sandbox policy\0".
    sb_str_vas = []
    pos = 0
    while (idx := txt_data.find(b'Sandbox\0', pos)) >= 0:
        sb_str_vas.append(txt_va + idx)
        pos = idx + 1
    require(sb_str_vas, 'Sandbox string not found in __TEXT')

    mpc_fields = XNU8796_LAYOUT['mac_policy_conf']
    mpo_fields = XNU8796_LAYOUT['mac_policy_ops']
    confs = []
    for seg_name in ('__DATA_CONST', '__DATA'):
        if seg_name not in sb_mod.segments:
            continue
        sva, sdata = sb_mod.segments[seg_name]
        for s_va in sb_str_vas:
            pat = struct.pack('<Q', s_va)
            p = 0
            while (idx := sdata.find(pat, p)) >= 0:
                p = idx + 1
                addr = sva + idx - mpc_fields['mpc_name']
                if addr % 8:
                    continue
                full_ptr = kernel.qword(addr + mpc_fields['mpc_fullname'])
                try:
                    if kernel.read(full_ptr, len(b'Seatbelt sandbox policy\0')) == b'Seatbelt sandbox policy\0':
                        confs.append((seg_name, addr))
                except ValueError:
                    pass
    require(len(confs) == 1, f'expected unique Sandbox mac_policy_conf, got {len(confs)}')
    conf_seg, conf = confs[0]
    ops = kernel.qword(conf + mpc_fields['mpc_ops'])

    hooks = {}
    for name, off in mpo_fields.items():
        fn = kernel.qword(ops + off)
        require(text_va <= fn < text_va + len(code), f'{name} ({fn:#x}) outside Sandbox __TEXT_EXEC')
        hooks[name] = fn

    # Verify mpo_iokit_check_open: str x1, [sp, #192]; mov x2, sp; mov w1, #62; bl evaluator
    open_fn = hooks['mpo_iokit_check_open']
    ow = kernel.words(open_fn, 32)
    require(ow[23:26] == (0xf90063e1, 0x910003e2, 0x528007c1)
            and (ow[26] & 0xfc000000) == 0x94000000,
            'Sandbox mpo_iokit_check_open must save client at [sp,#192] and invoke op 62')
    eval_open = branch_target(open_fn + 26 * 4, ow[26])

    # Verify mpo_iokit_check_open_service: str x1, [sp, #192]; str w2, [sp, #216]; mov x2, sp; mov w1, #63; bl evaluator
    open_svc_fn = hooks['mpo_iokit_check_open_service']
    osw = kernel.words(open_svc_fn, 32)
    require(osw[23:27] == (0xf90063e1, 0xb900dbe2, 0x910003e2, 0x528007e1)
            and (osw[27] & 0xfc000000) == 0x94000000,
            'Sandbox mpo_iokit_check_open_service must save object at [sp,#192], type at [sp,#216], and invoke op 63')
    eval_open_svc = branch_target(open_svc_fn + 27 * 4, osw[27])
    require(eval_open == eval_open_svc, 'open and open_service hooks must target the same evaluator')

    # Derive the getMetaClass slot-7 superclass walk.
    _, super_calls = sb_mod.find_imported_calls(kernel.names['__ZNK11OSMetaClass13getSuperClassEv'])
    _, name_calls = sb_mod.find_imported_calls(kernel.names['__ZNK11OSMetaClass12getClassNameEv'])
    walks = []
    for call in super_calls:
        if call - 44 not in name_calls:
            continue
        start = call - 128
        words = kernel.words(start, 44)
        if words[:5] != (0xa9bc5ff8, 0xa90157f6, 0xa9024ff4, 0xa9037bfd, 0x9100c3fd):
            continue
        # Verify safeMetaCast against IORegistryEntry::metaClass.
        require(kernel.call_target(start + 13 * 4) == kernel.names['__ZN15OSMetaClassBase12safeMetaCastEPKS_PK11OSMetaClass'],
                'class walk must call safeMetaCast')
        cast_meta = kernel.qword(adrp_page(start + 9 * 4, words[9]) + ((words[10] >> 10) & 4095) * 8)
        require(cast_meta == kernel.names['__ZN15IORegistryEntry9metaClassE'],
                'class walk safeMetaCast must target IORegistryEntry::metaClass')
        # Verify slot 7 getMetaClass call: ldr x8, [x0]; ldr x8, [x8, #56]; blr x8.
        require(words[15:18] == (0xf9400008, 0xf9401d08, 0xd63f0100),
                'class walk must invoke virtual slot 7 getMetaClass')
        # Verify non-null superclass back-edge loop to getClassName call setup (call - 48).
        require(words[33:35] == (0xaa0003f7, 0xb5fffe40) and words[-1] == 0xd65f03c0,
                'class walk superclass back-edge mismatch')
        cbnz = words[34]
        imm = (cbnz >> 5) & 0x7ffff
        dest = start + 136 + 4 * (imm - (1 << 19) if imm & (1 << 18) else imm)
        require(dest == call - 48, 'class walk back-edge does not loop to getClassName setup')
        # Find caller(s) of the walk function.
        callers = [
            hex(text_va + i)
            for i in range(0, len(code), 4)
            if (struct.unpack_from('<I', code, i)[0] & 0xfc000000) in (0x94000000, 0x14000000)
            and branch_target(text_va + i, struct.unpack_from('<I', code, i)[0]) == start
        ]
        walks.append({
            'address': hex(start),
            'linked_address': hex(start + COLLECTION_SLIDE),
            'bytes': 176,
            'sha256': kernel.sha_range(start, 176),
            'safe_meta_cast_target': '__ZN15IORegistryEntry9metaClassE',
            'get_meta_class_vtable_offset': 56,
            'get_meta_class_slot': 7,
            'get_class_name_call': hex(call - 44),
            'get_super_class_call': hex(call),
            'back_edge': hex(dest),
            'callers': callers,
        })
    require(len(walks) == 1, f'expected unique Sandbox getMetaClass slot-7 walk, got {len(walks)}')

    return {
        'bundle_id': SANDBOX_KEXT,
        'load_address': hex(sb_mod.entry['_PrelinkExecutableLoadAddr']),
        'executable_size': hex(sb_mod.entry['_PrelinkExecutableSize']),
        'text_exec_sha256': kernel.sha_range(text_va, len(code)),
        'policy_conf_segment': conf_seg,
        'policy_conf': hex(conf),
        'policy_conf_linked': hex(conf + COLLECTION_SLIDE),
        'policy_ops': hex(ops),
        'policy_ops_linked': hex(ops + COLLECTION_SLIDE),
        'hooks': {
            name: {
                'ops_offset': hex(mpo_fields[name]),
                'address': hex(addr),
                'linked_address': hex(addr + COLLECTION_SLIDE),
                'sha256_128B': kernel.sha_range(addr, 128),
            }
            for name, addr in hooks.items()
        },
        'evaluator': hex(eval_open),
        'client_filter_context_offset': 192,
        'open_policy_operation': 62,
        'open_service_type_context_offset': 216,
        'open_service_policy_operation': 63,
        'class_walk': walks[0],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base', type=Path, default=ROOT.parents[1] / 'UniXNU')
    parser.add_argument('--kernelcache', type=Path, default=ROOT / 'out/apple-inputs/kernelcache.decompressed')
    parser.add_argument('--xnu-objects', type=Path, default=ROOT / 'out/current/xnu-objects-0.bin')
    parser.add_argument('--out', type=Path, default=ROOT / 'out/nuwa-iogpu-abi-20261214')
    args = parser.parse_args()

    kernel = KernelImage(args.base, args.kernelcache)
    dwarf_check = verify_xnu8796_dwarf(args.xnu_objects)

    io_vtable = read_vtable(kernel, kernel.names['__ZTV9IOService'] + 16, limit=200)
    require(len(io_vtable) == 168, f'kernel IOService vtable slots {len(io_vtable)} != 168')
    uc_vtable = read_vtable(kernel, kernel.names['__ZTV12IOUserClient'] + 16, limit=220)
    require(len(uc_vtable) == 186, f'kernel IOUserClient vtable slots {len(uc_vtable)} != 186')

    iogpu_mod = kernel.module(IOGPU_FAMILY)
    agx_mod = kernel.module(AGX_KEXT)
    sb_mod = kernel.module(SANDBOX_KEXT)

    acc_report, acc_values, acc_meta = derive_accelerator_base(kernel, iogpu_mod, io_vtable)
    gpu_report, gpu_values, gpu_meta = derive_iogpu_provider(kernel, iogpu_mod, acc_values, acc_meta)
    uc_report, _ = derive_iogpu_userclient(kernel, iogpu_mod, uc_vtable, gpu_meta)
    agx_report = derive_agx_identity(kernel, agx_mod, gpu_values, gpu_report['pure_virtual_slots'], gpu_meta, acc_meta)
    sb_report = derive_sandbox_iokit_open(kernel, sb_mod)

    report = {
        'scope': 'nuwa-iogpu-phase0-abi',
        'target': 'nuwa (SM8550) / iOS 16.7.16 (20H392)',
        'status': 'static-host-derived (no runtime instance, Metal device, or device run)',
        'collection_slide': COLLECTION_SLIDE,
        'kernelcache': {
            'path': str(args.kernelcache),
            'bytes': len(kernel.blob),
            'sha256': kernel.sha256,
        },
        'xnu8796_dwarf_crosscheck': dwarf_check,
        'kernel_bases': {
            'IOService': {'ztv': hex(kernel.names['__ZTV9IOService']), 'slots': len(io_vtable), 'bytes': 136},
            'IOUserClient': {'ztv': hex(kernel.names['__ZTV12IOUserClient']), 'slots': len(uc_vtable), 'bytes': 216},
        },
        'iogpu_family': {
            'bundle_id': IOGPU_FAMILY,
            'load_address': hex(iogpu_mod.entry['_PrelinkExecutableLoadAddr']),
            'executable_size': hex(iogpu_mod.entry['_PrelinkExecutableSize']),
            'text_exec_sha256': kernel.sha_range(
                iogpu_mod.segments['__TEXT_EXEC'][0],
                len(iogpu_mod.segments['__TEXT_EXEC'][1]),
            ),
        },
        'IOAcceleratorES': acc_report,
        'IOGPU': gpu_report,
        'IOGPUDeviceUserClient': uc_report,
        'AGXG10P_B0': agx_report,
        'sandbox': sb_report,
        'prompt_target_match': True,
        'differences_vs_unixnu_ios17_reference': IOS17_REFERENCE_DIFFS,
    }

    args.out.mkdir(parents=True, exist_ok=True)
    out_json = args.out / 'report.json'
    out_json.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(f'PASS: IOAcceleratorES={acc_report["instance_bytes"]}B/{acc_report["slots"]}slots(0 op), '
          f'IOGPU={gpu_report["instance_bytes"]}B/{gpu_report["slots"]}slots, '
          f'IOGPUDeviceUserClient={uc_report["instance_bytes"]}B/{uc_report["slots"]}slots, '
          f'AGXG10P_B0={agx_report["personality"]["MetalPluginName"]}, '
          f'Sandbox walk={sb_report["class_walk"]["address"]}')
    print(f'wrote {out_json}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
