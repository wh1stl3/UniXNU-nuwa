#!/usr/bin/env python3
"""Static GPU Phase 0 (userspace) audit for nuwa iOS 16.7.16 (20H392).

Read-only offline inspection of the 20H392 dyld shared cache (+ .symbols),
the 20H392 OS DMG (via apfs-fuse or an existing mounted/extracted root),
and the decompressed 20H392 donor kernelcache. Never modifies target inputs
and never executes GPU shaders or device operations.
"""
import argparse
import base64
from collections import Counter
import concurrent.futures
import contextlib
import hashlib
import json
import mmap
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET


DEFAULT_APFS_FUSE = Path(
    '/home/wh1stl3/apfs-work/apfs-fuse-66b86bd525e8cb90f9012543be89b1f092b75cf3/build/apfs-fuse'
)
METAL_PROTOCOLS = [
    'MTLDevice', 'MTLCommandQueue', 'MTLCommandBuffer', 'MTLCommandEncoder',
    'MTLRenderCommandEncoder', 'MTLBlitCommandEncoder', 'MTLComputeCommandEncoder',
    'MTLParallelRenderCommandEncoder', 'MTLResource', 'MTLTexture', 'MTLBuffer',
    'MTLLibrary', 'MTLFunction', 'MTLRenderPipelineState', 'MTLComputePipelineState',
    'MTLSamplerState', 'MTLDepthStencilState', 'MTLEvent', 'MTLSharedEvent',
    'MTLFence', 'MTLHeap', 'MTLDrawable', 'MTLCaptureScope', 'MTLArgumentEncoder',
    'MTLIndirectCommandBuffer', 'MTLCounterSampleBuffer', 'MTLBinaryArchive',
]
SURFACE_IMAGES = [
    '/System/Library/Frameworks/QuartzCore.framework/QuartzCore',
    '/System/Library/Frameworks/Metal.framework/Metal',
    '/System/Library/Frameworks/MetalKit.framework/MetalKit',
    '/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore',
    '/System/Library/Frameworks/CoreImage.framework/CoreImage',
    '/System/Library/PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer',
    '/System/Library/PrivateFrameworks/RenderBox.framework/RenderBox',
]
MTL_LIKE_RE = re.compile(
    r'^(new(Render|Compute|Texture|Buffer|Library|Sampler|Depth|Fence|Event|Shared|Heap)'
    r'|setFragment|setVertex|setRenderPipeline|drawPrimitives|drawIndexedPrimitives'
    r'|setViewport|setScissor|replaceRegion|getBytes|presentDrawable|commit|waitUntil'
    r'|addCompletedHandler|addScheduledHandler|renderCommandEncoder|blitCommandEncoder'
    r'|computeCommandEncoder|commandBuffer|endEncoding|copyFrom|generateMipmaps'
    r'|setLabel|iosurface|registryID|supports)'
)
AIR_STAGES = ('vertex', 'fragment', 'kernel', 'visible', 'intersection', 'mesh', 'object', 'ci')
STAGE_TYPE_NAMES = {0: 'vertex', 1: 'fragment', 2: 'kernel', 3: 'library', 4: 'visible', 5: 'ci', 6: 'intersection'}


def require(condition, message):
    """Fail fast with a clear diagnostic when an audited invariant breaks."""
    if not condition:
        raise SystemExit(message)


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def macho(data, at=0):
    """Parse a little-endian 64-bit ARM64 Mach-O header, segments, and load commands."""
    require(0 <= at and at + 32 <= len(data), 'Mach-O header outside buffer')
    magic, cpu, sub, kind, count, size = struct.unpack_from('<6I', data, at)
    require(magic == 0xfeedfacf and cpu == 0x0100000c and sub == 0,
            f'Expected little-endian arm64 Mach-O, got {magic:#x} {cpu:#x} {sub:#x}')
    end = at + 32 + size
    require(end <= len(data), 'Load commands outside buffer')
    offset = at + 32
    commands, segments = [], []
    for _ in range(count):
        cmd, length = struct.unpack_from('<II', data, offset)
        require(length >= 8 and length % 8 == 0 and offset + length <= end, 'Invalid load command')
        commands.append((cmd, offset, length))
        if cmd == 0x19:
            name, va, sz, fileoff, filesize, maxp, initp, nsects, _ = struct.unpack_from(
                '<16s4Q4I', data, offset + 8
            )
            require(length == 72 + 80 * nsects, 'Invalid LC_SEGMENT_64 length')
            sections = []
            for idx in range(nsects):
                sa = offset + 72 + idx * 80
                sname, segname, sva, ssz, soff = struct.unpack_from('<16s16sQQI', data, sa)
                sections.append({
                    'name': sname.rstrip(b'\0').decode('ascii', 'replace'),
                    'seg': segname.rstrip(b'\0').decode('ascii', 'replace'),
                    'va': sva, 'size': ssz, 'fileoff': soff, 'command_offset': sa,
                })
            segments.append({
                'name': name.rstrip(b'\0').decode('ascii', 'replace'),
                'va': va, 'size': sz, 'fileoff': fileoff, 'filesize': filesize,
                'maxprot': maxp, 'initprot': initp, 'sections': sections,
            })
        offset += length
    require(offset == end, 'Load command size mismatch')
    return {'kind': kind, 'commands': commands, 'segments': segments}


def uleb(data, at):
    value = shift = 0
    while at < len(data) and shift < 64:
        byte = data[at]
        at += 1
        value |= (byte & 127) << shift
        if byte < 128:
            return value, at
        shift += 7
    raise SystemExit('Invalid ULEB128 in export trie')


def unserialize_xml(blob):
    """Parse Apple's XML plist dialect (including ID/IDREF tags in __PRELINK_INFO)."""
    refs = {}

    def read_elem(element):
        if 'IDREF' in element.attrib:
            return refs[element.attrib['IDREF']]
        tag = element.tag
        if tag == 'dict':
            children = list(element)
            require(len(children) % 2 == 0, 'Odd XML dictionary')
            value = {read_elem(children[i]): read_elem(children[i + 1]) for i in range(0, len(children), 2)}
        elif tag == 'array':
            value = [read_elem(c) for c in element]
        elif tag in ('key', 'string'):
            value = element.text or ''
        elif tag == 'integer':
            value = int(element.text or '0', 0)
        elif tag == 'data':
            value = base64.b64decode(''.join((element.text or '').split()), validate=True)
        elif tag in ('true', 'false'):
            value = tag == 'true'
        else:
            raise SystemExit(f'Unsupported prelink XML tag {tag}')
        if 'ID' in element.attrib:
            refs[element.attrib['ID']] = value
        return value

    return read_elem(ET.fromstring(blob.split(b'\0', 1)[0]))


class DyldCache:
    """Read-only accessor for split ARM64 dyld_shared_cache + .symbols."""

    def __init__(self, cache_dir: Path):
        self.cache_dir = cache_dir
        self._handles = []
        self.mappings = []
        self.slides = []
        self.file_names = []
        paths = sorted(p for p in cache_dir.glob('dyld_shared_cache_arm64*') if p.suffix != '.symbols')
        require(paths, f'No dyld_shared_cache_arm64* files in {cache_dir}')
        for path in paths:
            stream = path.open('rb')
            data = mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ)
            self._handles.append((stream, data))
            self.file_names.append(path.name)
            require(data[:16].rstrip(b'\0') == b'dyld_v1   arm64', f'{path.name}: expected arm64 dyld cache')
            at, count = struct.unpack_from('<2I', data, 16)
            for i in range(count):
                va, size, off, _, _ = struct.unpack_from('<3Q2I', data, at + 32 * i)
                self.mappings.append((va, va + size, off, data))
            at, count = struct.unpack_from('<2I', data, 312)
            for i in range(count):
                va, size, _, off, length, _, _, _ = struct.unpack_from('<6Q2I', data, at + 56 * i)
                if length:
                    ver = struct.unpack_from('<I', data, off)[0]
                    require(ver == 2, f'{path.name}: expected v2 slide info, got {ver}')
                    mask, base = struct.unpack_from('<2Q', data, off + 24)
                    self.slides.append((va, va + size, mask, base))
        self.main = self._handles[0][1]
        self.uuid = self.main[88:104].hex()
        self.symbol_file_uuid = self.main[400:416].hex()
        self.region, self.region_size, self.max_slide = struct.unpack_from('<3Q', self.main, 224)
        self.objc_opts_offset, self.objc_opts_size = struct.unpack_from('<2Q', self.main, 464)
        opt = self.region + self.objc_opts_offset
        require(struct.unpack('<I', self.read(opt, 4))[0] == 1, 'Expected ObjC optimization header v1')
        self.selector_base = self.region + struct.unpack('<Q', self.read(opt + 48, 8))[0]

        at, count = struct.unpack_from('<2Q', self.main, 136)
        self.images_by_name = {}
        self.images_by_offset = {}
        for i in range(count):
            uuid, va, _, name_off = struct.unpack_from('<16sQ2I', self.main, at + 32 * i)
            title = self.main[name_off:self.main.find(b'\0', name_off)].decode()
            rec = {'name': title, 'va': va, 'uuid': uuid.hex(), 'offset': va - self.region}
            self.images_by_name[title] = rec
            self.images_by_offset[va - self.region] = rec

        self.symbols = {}
        self.sym_by_image = {}
        self.addr_to_syms = {}

    def close(self):
        for stream, data in self._handles:
            data.close()
            stream.close()

    def read(self, va, size):
        for start, end, off, data in self.mappings:
            if start <= va and va + size <= end:
                return data[off + va - start:off + va - start + size]
        raise SystemExit(f'Unbacked cache extent {va:#x}+{size:#x}')

    def try_read(self, va, size):
        for start, end, off, data in self.mappings:
            if start <= va and va + size <= end:
                return data[off + va - start:off + va - start + size]
        return None

    def pointer(self, va):
        raw, = struct.unpack('<Q', self.read(va, 8))
        for start, end, mask, base in self.slides:
            if start <= va < end:
                payload = raw & (~mask & ((1 << 64) - 1))
                return payload + base if payload else 0
        return raw

    def cstring(self, va, limit=4096):
        out = bytearray()
        for i in range(limit):
            b = self.read(va + i, 1)[0]
            if b == 0:
                return out.decode('utf-8', 'replace')
            out.append(b)
        raise SystemExit(f'Unterminated string at {va:#x}')

    def cfstring(self, va):
        flags, = struct.unpack('<Q', self.read(va + 8, 8))
        length, = struct.unpack('<Q', self.read(va + 24, 8))
        require(flags in (1992, 0x7c8, 0x7d0) and 0 <= length <= 512,
                f'Unexpected CFString at {va:#x} flags={flags:#x} len={length}')
        return self.read(self.pointer(va + 16), length).decode('ascii')

    def image_macho(self, title):
        rec = self.images_by_name[title]
        if 'macho' not in rec:
            va = rec['va']
            size, = struct.unpack('<I', self.read(va + 20, 4))
            blob = self.read(va, 32 + size)
            img = macho(blob)
            actual_uuid = next(blob[p + 8:p + 24] for cmd, p, _ in img['commands'] if cmd == 0x1b)
            require(actual_uuid.hex() == rec['uuid'], f'{title}: Mach-O UUID mismatch')
            rec['macho'] = img
            rec['header_blob'] = blob
        return rec['macho']

    def load_symbols(self, image_names):
        wanted_offs = {}
        for title in image_names:
            require(title in self.images_by_name, f'Missing expected cache image: {title}')
            wanted_offs[self.images_by_name[title]['offset']] = title
            self.sym_by_image.setdefault(title, {})
        sym_path = self.cache_dir / 'dyld_shared_cache_arm64.symbols'
        with sym_path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as sdata:
            require(sdata[88:104].hex() == self.symbol_file_uuid, 'Local symbols UUID mismatch')
            local, _ = struct.unpack_from('<2Q', sdata, 72)
            no, _, so, _, eo, ec = struct.unpack_from('<6I', sdata, local)
            for i in range(ec):
                img_off, start, n = struct.unpack_from('<Q2I', sdata, local + eo + 16 * i)
                if img_off not in wanted_offs:
                    continue
                iname = wanted_offs[img_off]
                for j in range(start, start + n):
                    name_off, kind, section, _, value = struct.unpack_from('<IBBHQ', sdata, local + no + 16 * j)
                    if not (kind & 0xe0) and (kind & 0x0e) == 0x0e and section:
                        text = sdata[local + so + name_off:sdata.find(b'\0', local + so + name_off)].decode()
                        self._record_sym(iname, text, value)
        for title in image_names:
            self._load_exports(title)

    def _record_sym(self, iname, text, value):
        vals = self.symbols.setdefault(text, [])
        if value not in vals:
            vals.append(value)
        ivals = self.sym_by_image.setdefault(iname, {}).setdefault(text, [])
        if value not in ivals:
            ivals.append(value)
        snames = self.addr_to_syms.setdefault(value, [])
        if text not in snames:
            snames.append(text)

    def _load_exports(self, title):
        va = self.images_by_name[title]['va']
        img = self.image_macho(title)
        blob = self.images_by_name[title]['header_blob']
        link = next(s for s in img['segments'] if s['name'] == '__LINKEDIT')
        export = None
        for cmd, pos, _ in img['commands']:
            if cmd == 0x80000033:
                export = struct.unpack_from('<2I', blob, pos + 8)
            elif cmd == 0x80000022:
                cand = struct.unpack_from('<2I', blob, pos + 40)
                if cand[1]:
                    export = cand
        if not export or not export[1]:
            return
        require(link['fileoff'] <= export[0] and export[0] + export[1] <= link['fileoff'] + link['filesize'],
                f'{title}: export trie outside __LINKEDIT')
        tree = self.read(link['va'] + export[0] - link['fileoff'], export[1])
        pending, visited = [(0, '')], set()
        while pending:
            at, prefix = pending.pop()
            if at in visited:
                continue
            require(len(visited) < 200000, f'{title}: export trie too large')
            visited.add(at)
            terminal, start = uleb(tree, at)
            if terminal:
                flags, cursor = uleb(tree, start)
                if not (flags & 8):
                    value, _ = uleb(tree, cursor)
                    addr = value if (flags & 3) == 2 else va + value
                    self._record_sym(title, prefix, addr)
            at = start + terminal
            children = tree[at]
            at += 1
            for _ in range(children):
                end = tree.index(0, at)
                label = tree[at:end].decode('ascii', 'replace')
                child, at = uleb(tree, end + 1)
                pending.append((child, prefix + label))

    def symbol(self, name):
        vals = self.symbols.get(name, [])
        require(len(vals) == 1, f'Require unique symbol {name}, got {len(vals)}')
        return vals[0]

    def adrp_add(self, pc, reg):
        first, second = struct.unpack('<2I', self.read(pc, 8))
        require((first & 0x9f00001f) == (0x90000000 | reg) and
                (second & 0xffc003ff) == (0x91000000 | (reg << 5) | reg),
                f'Expected ADRP/ADD x{reg} at {pc:#x}')
        imm = (((first >> 5) & 0x7ffff) << 2) | ((first >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        return (pc & ~4095) + (imm << 12) + ((second >> 10) & 4095)

    def adrp_ldr64(self, pc, adrp_reg, ldr_reg):
        first, second = struct.unpack('<2I', self.read(pc, 8))
        require((first & 0x9f00001f) == (0x90000000 | adrp_reg) and
                (second & 0xffc003ff) == (0xf9400000 | (adrp_reg << 5) | ldr_reg),
                f'Expected ADRP/LDR x{ldr_reg}, [x{adrp_reg}, ...] at {pc:#x}')
        imm = (((first >> 5) & 0x7ffff) << 2) | ((first >> 29) & 3)
        if imm & (1 << 20):
            imm -= 1 << 21
        return (pc & ~4095) + (imm << 12) + ((second >> 10) & 4095) * 8

    def branch(self, pc, linked=True):
        word, = struct.unpack('<I', self.read(pc, 4))
        require((word & 0xfc000000) == (0x94000000 if linked else 0x14000000),
                f'Expected direct {"BL" if linked else "B"} at {pc:#x}')
        imm = word & 0x3ffffff
        if imm & (1 << 25):
            imm -= 1 << 26
        return pc + (imm << 2)

    def resolved_call(self, pc):
        target = self.branch(pc, linked=True)
        stub = self.try_read(target, 12)
        if stub:
            w0, w1, w2 = struct.unpack('<3I', stub)
            if w2 == 0xd61f0200 and (w0 & 0x9f00001f) == 0x90000010:
                if (w1 & 0xffc003ff) == 0x91000210:
                    return self.adrp_add(target, 16)
                if (w1 & 0xffc003ff) == 0xf9400210:
                    return self.adrp_ldr64(target, 16, 16)
        return target

    def methods(self, address):
        if not address:
            return []
        if address & 1:
            header = address & ~1
            stride, count = struct.unpack('<II', self.read(header, 8))
            require(stride == 8 and 0 < count <= 4096, f'Unexpected category list-of-lists at {header:#x}')
            entry = header + count * 8
            offset = struct.unpack('<q', self.read(entry, 8))[0] >> 16
            address = entry + offset
        flags, count = struct.unpack('<II', self.read(address, 8))
        size = flags & 0xfffc
        require(count <= 4096 and size == (12 if flags & 0x80000000 else 24),
                f'Unexpected method list at {address:#x} flags={flags:#x} count={count}')
        result = []
        for i in range(count):
            entry = address + 8 + i * size
            if flags & 0x80000000:
                nameoff, typeoff, impoff = struct.unpack('<Iii', self.read(entry, 12))
                name = (self.selector_base + nameoff) if (flags & 0x40000000) else self.pointer(
                    entry + struct.unpack('<i', self.read(entry, 4))[0]
                )
                types, imp = entry + 4 + typeoff, entry + 8 + impoff
            else:
                name, types, imp = (self.pointer(entry + j) for j in (0, 8, 16))
            selector = self.cstring(name)
            encoding = self.cstring(types)
            require(selector and encoding and imp % 4 == 0, f'Malformed method at {entry:#x}')
            result.append({'selector': selector, 'encoding': encoding, 'implementation': imp})
        require(len({m['selector'] for m in result}) == len(result), f'Duplicate selectors at {address:#x}')
        return sorted(result, key=lambda x: x['selector'])

    def objc_class(self, address):
        ro = self.pointer(address + 32) & 0x00007ffffffffff8
        _, start, size = struct.unpack('<III', self.read(ro, 12))
        name = self.cstring(self.pointer(ro + 24))
        require(size >= start and size <= 1024 * 1024 and name, f'Malformed ObjC class at {address:#x}')
        return {
            'address': address,
            'name': name,
            'superclass': self.pointer(address + 8),
            'instance_start': start,
            'instance_size': size,
            'methods': self.methods(self.pointer(ro + 32)),
        }


def audit_metal_discovery(cache: DyldCache, kernel_path: Path, agx_plist_bytes: bytes):
    """Verify 20H392 Metal discovery, IOGPU open contract, kernel personality, and AGXMetalA11 Info.plist."""
    reg = cache.symbol('_MTLRegisterDevices')
    plug = cache.symbol('_getMetalPluginClassForService')
    require(cache.read(cache.adrp_add(reg + 0x4c, 0), 16) == b'IOAcceleratorES\0', 'Expected IOAcceleratorES match')
    require(cache.resolved_call(reg + 0x54) == cache.symbol('_IOServiceMatching'), 'Expected _IOServiceMatching')
    require(cache.resolved_call(reg + 0x64) == cache.symbol('_IOServiceGetMatchingServices'), 'Expected _IOServiceGetMatchingServices')
    require(cache.branch(reg + 0xa8) == plug, 'Expected _getMetalPluginClassForService call')
    require(cache.branch(reg + 0xb8) in cache.symbols['_objc_msgSend$initWithAcceleratorPort:'],
            'Expected initWithAcceleratorPort: call')
    require(cache.read(reg + 0xbc, 4) == bytes.fromhex('800000b4'), 'Expected cbz x0 guard after initWithAcceleratorPort:')
    require(cache.branch(reg + 0xc4) == cache.symbol('_MTLAddDevice'), 'Expected _MTLAddDevice call')

    props = {
        hex(off): cache.cfstring(cache.adrp_add(plug + off, r))
        for off, r in ((0x14, 1), (0x4c, 0), (0x5c, 2), (0x7c, 1))
    }
    require(list(props.values()) == ['MetalPluginName', '/System/Library/Extensions', '.bundle', 'MetalPluginClassName'],
            f'Unexpected plugin discovery properties: {props}')
    require(cache.resolved_call(plug + 0x24) == cache.resolved_call(plug + 0x90) == cache.symbol('_IORegistryEntryCreateCFProperty'),
            'Expected _IORegistryEntryCreateCFProperty')
    require(cache.branch(plug + 0xb8) in cache.symbols['_objc_msgSend$classNamed:'], 'Expected classNamed:')
    require(cache.branch(plug + 0xec) in cache.symbols['_objc_msgSend$principalClass'], 'Expected principalClass')
    require(cache.branch(plug + 0x108) in cache.symbols['_objc_msgSend$isSubclassOfClass:'], 'Expected isSubclassOfClass:')
    require(cache.read(plug + 0x110, 4) == bytes.fromhex('94129f9a'), 'Expected csel x20, x20, xzr, ne')
    class_ref = cache.adrp_ldr64(plug + 0xf4, 8, 0)
    require(cache.pointer(class_ref) == cache.symbol('_OBJC_CLASS_$__MTLDevice'), 'Required base class is _MTLDevice')

    iogpu_open = cache.symbol('_IOGPUDeviceCreateWithAPIProperty')
    require(cache.resolved_call(iogpu_open + 0x4c) == cache.symbol('_IOServiceOpen'), 'Expected _IOServiceOpen')
    require(cache.read(iogpu_open + 0x30, 8) == bytes.fromhex('28008052483c1033'),
            'Expected IOGPU open type=1 | (api << 16)')
    wrapper = cache.symbol('_IOGPUDeviceCreate')
    require(cache.read(wrapper, 8) == bytes.fromhex('010080d2020080d2') and cache.branch(wrapper + 8, False) == iogpu_open,
            'Expected _IOGPUDeviceCreate zero-arg tail call')

    kernel = kernel_path.read_bytes()
    km = macho(kernel)
    info_seg = next(s for s in km['segments'] if s['name'] == '__PRELINK_INFO')
    entries = {
        e['CFBundleIdentifier']: e
        for e in unserialize_xml(kernel[info_seg['fileoff']:info_seg['fileoff'] + info_seg['filesize']])['_PrelinkInfoDictionary']
        if 'CFBundleIdentifier' in e
    }
    agx_kext = entries['com.apple.AGXG10P']
    personalities = agx_kext['IOKitPersonalities']
    require(personalities['AGXG10P_B0']['MetalPluginName'] == 'AGXMetalA11' and
            personalities['AGXG10P_B0']['IONameMatch'] == ['gpu,t8015'],
            'Expected AGXG10P_B0 personality for gpu,t8015 -> AGXMetalA11')

    bundle = plistlib.loads(agx_plist_bytes)
    require(bundle['CFBundleIdentifier'] == 'com.apple.AGXMetalA11' and
            bundle['CFBundleExecutable'] == 'AGXMetalA11' and
            bundle['NSPrincipalClass'] == 'AGXPrincipalDevice',
            'Unexpected AGXMetalA11 Info.plist identity')

    return {
        'service_match': 'IOAcceleratorES',
        'plugin_properties': props,
        'required_base_class': '_MTLDevice',
        'iogpu_base_open_type': 1,
        'iogpu_api_shift': 16,
        'functions': {
            name: {'va': hex(va), 'inspected_bytes': n, 'sha256': sha256_bytes(cache.read(va, n))}
            for name, va, n in [
                ('MTLRegisterDevices', reg, 0xf0),
                ('getMetalPluginClassForService', plug, 0x130),
                ('MTLAddDevice', cache.symbol('_MTLAddDevice'), 0x80),
                ('MTLCreateSystemDefaultDevice', cache.symbol('_MTLCreateSystemDefaultDevice'), 0x60),
                ('IOGPUDeviceCreateWithAPIProperty', iogpu_open, 0x78),
                ('IOGPUDeviceCreate', wrapper, 0x10),
            ]
        },
        'kernelcache_sha256': sha256_bytes(kernel),
        'kernel_agx_personalities': personalities,
        'agx_bundle_info_plist': bundle,
        'agx_bundle_info_sha256': sha256_bytes(agx_plist_bytes),
    }


def audit_metal_device_abi(cache: DyldCache):
    """Derive _MTLDevice instance layout, complete selector table, and AGXMetalA11 ancestry."""
    base = cache.objc_class(cache.symbol('_OBJC_CLASS_$__MTLDevice'))
    meta = cache.objc_class(cache.pointer(base['address']))
    require(base['name'] == '_MTLDevice' and base['instance_size'] == 528,
            f'Expected _MTLDevice instance_size == 528, got {base["instance_size"]}')

    ancestry = []
    addr = cache.symbol('_OBJC_CLASS_$_AGXA11Device')
    while addr:
        require(len(ancestry) < 16 and addr not in {x['address'] for x in ancestry}, 'Cyclic class ancestry')
        item = cache.objc_class(addr)
        ancestry.append({k: v for k, v in item.items() if k != 'methods'})
        addr = item['superclass']
    require(any(x['name'] == '_MTLDevice' for x in ancestry), 'AGXA11Device ancestry must reach _MTLDevice')

    principal = cache.objc_class(cache.symbol('_OBJC_CLASS_$_AGXPrincipalDevice'))
    require(cache.objc_class(principal['superclass'])['name'] == 'NSObject', 'AGXPrincipalDevice superclass')

    queue_cls = cache.objc_class(cache.symbol('_OBJC_CLASS_$_MTLIOAccelCommandQueue'))
    iogpu_queue_cls = cache.objc_class(cache.symbol('_OBJC_CLASS_$_IOGPUMetalCommandQueue'))
    cmd_cls = cache.objc_class(cache.symbol('_OBJC_CLASS_$__MTLCommandBuffer'))
    const_cls = cache.objc_class(cache.symbol('_OBJC_CLASS_$_MTLFunctionConstantValuesInternal'))
    se_cls = cache.objc_class(cache.symbol('_OBJC_CLASS_$_MTLSharedEventHandle'))

    return {
        'selector_base': hex(cache.selector_base),
        'device': {
            'address': hex(base['address']),
            'name': base['name'],
            'superclass': cache.objc_class(base['superclass'])['name'],
            'instance_start': base['instance_start'],
            'instance_size': base['instance_size'],
            'own_method_count': len(base['methods']),
            'own_methods': [
                {'selector': m['selector'], 'encoding': m['encoding'], 'implementation': hex(m['implementation'])}
                for m in base['methods']
            ],
        },
        'metaclass': {
            'address': hex(meta['address']),
            'name': meta['name'],
            'instance_size': meta['instance_size'],
            'method_count': len(meta['methods']),
            'methods': [
                {'selector': m['selector'], 'encoding': m['encoding'], 'implementation': hex(m['implementation'])}
                for m in meta['methods']
            ],
        },
        'principal_class': {
            'address': hex(principal['address']),
            'name': principal['name'],
            'instance_size': principal['instance_size'],
        },
        'apple_device_ancestry': [
            {**x, 'address': hex(x['address']), 'superclass': hex(x['superclass'])} for x in ancestry
        ],
        'companion_classes': {
            'MTLIOAccelCommandQueue': {
                'instance_size': queue_cls['instance_size'],
                'priority_methods': [
                    {'selector': m['selector'], 'encoding': m['encoding']}
                    for m in queue_cls['methods'] if 'Priority' in m['selector']
                ],
            },
            'IOGPUMetalCommandQueue': {
                'instance_size': iogpu_queue_cls['instance_size'],
                'priority_methods': [
                    {'selector': m['selector'], 'encoding': m['encoding']}
                    for m in iogpu_queue_cls['methods'] if 'Priority' in m['selector']
                ],
            },
            '_MTLCommandBuffer': {
                'instance_size': cmd_cls['instance_size'],
                'method_count': len(cmd_cls['methods']),
                'key_methods': [
                    {'selector': m['selector'], 'encoding': m['encoding']}
                    for m in cmd_cls['methods']
                    if m['selector'] in ('enqueue', 'commitAndWaitUntilSubmitted', 'addCompletedHandler:', 'addScheduledHandler:')
                ],
            },
            'MTLFunctionConstantValuesInternal': {
                'instance_size': const_cls['instance_size'],
                'methods': [{'selector': m['selector'], 'encoding': m['encoding']} for m in const_cls['methods']],
            },
            'MTLSharedEventHandle': {
                'instance_size': se_cls['instance_size'],
                'methods': [{'selector': m['selector'], 'encoding': m['encoding']} for m in se_cls['methods']],
            },
        },
    }


def audit_renderbox(cache: DyldCache, base_device_methods):
    """Pin RBDevice ABI and RenderBox MTLGPUFamily supportsFamily: queries."""
    rb_name = '/System/Library/PrivateFrameworks/RenderBox.framework/RenderBox'
    rb = cache.objc_class(cache.symbol('_OBJC_CLASS_$_RBDevice'))
    rb_meta = cache.objc_class(cache.pointer(rb['address']))
    methods = {m['selector']: m for m in rb['methods']}
    for sel, enc in {
        'initWithDevice:': '@24@0:8@16',
        'device': '@16@0:8',
        'queue': '@16@0:8',
        'renderImageInRect:options:renderer:': '^{CGImage=}64@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16@48@?56',
    }.items():
        require(methods[sel]['encoding'] == enc, f'RBDevice {sel} encoding mismatch: {methods[sel]["encoding"]}')

    base_map = {m['selector']: m for m in base_device_methods}
    require(base_map['supportsFamily:']['encoding'] == 'B24@0:8q16', '_MTLDevice supportsFamily: encoding')

    # Inspect RenderBox __text calls to _objc_msgSend$supportsFamily: and trace immediate mov w2, #imm / loop bounds.
    rb_img = cache.image_macho(rb_name)
    rb_text = next(sec for s in rb_img['segments'] for sec in s['sections'] if sec['name'] == '__text')
    stub_va = cache.sym_by_image[rb_name]['_objc_msgSend$supportsFamily:'][0]
    tbytes = cache.read(rb_text['va'], rb_text['size'])
    callsites = []
    for off in range(0, len(tbytes), 4):
        w, = struct.unpack_from('<I', tbytes, off)
        if (w & 0xfc000000) == 0x94000000:
            pc = rb_text['va'] + off
            imm = w & 0x3ffffff
            if imm & (1 << 25):
                imm -= 1 << 26
            if pc + (imm << 2) == stub_va:
                prev_w, = struct.unpack_from('<I', tbytes, off - 4)
                arg_note = 'loop/register'
                if (prev_w & 0xffe0001f) == 0x52800002:  # movz w2, #imm16
                    arg_note = f'MTLGPUFamily({(prev_w >> 5) & 0xffff})'
                elif prev_w == 0xaa1403e2:  # mov x2, x20 (loop over 1001..1007)
                    w_start, = struct.unpack_from('<I', tbytes, off - 12)
                    w_cmp, = struct.unpack_from('<I', tbytes, off + 20)
                    start_val = (w_start >> 5) & 0xffff if (w_start & 0xffe0001f) == 0x52800014 else None
                    end_val = (w_cmp >> 10) & 0xfff if (w_cmp & 0xffc003ff) == 0xf100029f else None
                    if start_val and end_val:
                        arg_note = f'loop MTLGPUFamily({start_val}..{end_val - 1})'
                callsites.append({'pc': hex(pc), 'family_arg': arg_note})

    # Also read RB_* getenv overrides referenced in RenderBox __TEXT,__cstring
    rb_env_vars = []
    for s in rb_img['segments']:
        for sec in s['sections']:
            if sec['name'] == '__cstring':
                buf = cache.read(sec['va'], sec['size'])
                for m in re.finditer(rb'RB_[A-Z0-9_]+\x00', buf):
                    rb_env_vars.append(m.group(0)[:-1].decode('ascii'))

    return {
        'image_uuid': cache.images_by_name[rb_name]['uuid'],
        'RBDevice': {
            'address': hex(rb['address']),
            'instance_size': rb['instance_size'],
            'superclass': cache.objc_class(rb['superclass'])['name'],
            'instance_methods': [{'selector': m['selector'], 'encoding': m['encoding']} for m in rb['methods']],
            'class_methods': [{'selector': m['selector'], 'encoding': m['encoding']} for m in rb_meta['methods']],
        },
        'supportsFamily_encoding': base_map['supportsFamily:']['encoding'],
        'supportsFamily_callsites': callsites,
        'rb_env_overrides': sorted(set(rb_env_vars)),
        'device_library_methods': [
            {'selector': s, 'encoding': base_map[s]['encoding']}
            for s in ('newPipelineLibraryWithFilePath:error:', 'newLibraryWithFile:error:', 'newLibraryWithURL:error:')
        ],
    }


def _collect_protocol_selectors(cache: DyldCache, proto_va, seen=None):
    if seen is None:
        seen = set()
    if not proto_va or proto_va in seen:
        return set()
    seen.add(proto_va)
    sels = set()
    for off in (24, 32, 40, 48):
        ml = cache.pointer(proto_va + off)
        if not ml:
            continue
        flags, cnt = struct.unpack('<II', cache.read(ml, 8))
        sz = flags & 0xfffc
        for i in range(cnt):
            sels.add(cache.cstring(cache.pointer(ml + 8 + i * sz)))
    plist_va = cache.pointer(proto_va + 16)
    if plist_va:
        pcnt, = struct.unpack('<Q', cache.read(plist_va, 8))
        for i in range(pcnt):
            sels |= _collect_protocol_selectors(cache, cache.pointer(plist_va + 8 + i * 8), seen)
    return sels


def audit_metal_api_surface(cache: DyldCache):
    """Extract all 27 Metal protocol selector sets from 20H392 dyld cache and match __objc_selrefs."""
    wanted = set(METAL_PROTOCOLS)
    protocols = {}
    proto_sources = {}
    for title in sorted(cache.images_by_name):
        if not any(t in title for t in ('Metal', 'QuartzCore', 'RenderBox', 'CoreImage', 'UIKitCore', 'AGX', 'IOGPU', 'MPS')):
            continue
        img = cache.image_macho(title)
        for s in img['segments']:
            for sec in s['sections']:
                if sec['name'] != '__objc_protolist':
                    continue
                for at in range(sec['va'], sec['va'] + sec['size'], 8):
                    p = cache.pointer(at)
                    if not p:
                        continue
                    pname = cache.cstring(cache.pointer(p + 8))
                    if pname in wanted and pname not in protocols:
                        protocols[pname] = sorted(_collect_protocol_selectors(cache, p))
                        proto_sources[pname] = title
    require(len(protocols) == len(METAL_PROTOCOLS),
            f'Missing Metal protocols: {sorted(wanted - set(protocols))}')
    declared = {s for sels in protocols.values() for s in sels}

    image_usage = {}
    selref_sets = {}
    for title in SURFACE_IMAGES:
        img = cache.image_macho(title)
        selrefs = set()
        for s in img['segments']:
            for sec in s['sections']:
                if sec['name'] == '__objc_selrefs':
                    for at in range(sec['va'], sec['va'] + sec['size'], 8):
                        target = cache.pointer(at)
                        if target:
                            selrefs.add(cache.cstring(target))
        selref_sets[title] = selrefs
        used = {name: sorted(set(protocols[name]) & selrefs) for name in METAL_PROTOCOLS}
        distinct = sorted({s for v in used.values() for s in v})
        image_usage[title] = {
            'selector_references': len(selrefs),
            'distinct_protocol_selectors_referenced': len(distinct),
            'by_protocol': {k: v for k, v in used.items() if v},
        }

    return {
        'protocol_source_images': proto_sources,
        'protocol_selector_counts': {k: len(protocols[k]) for k in METAL_PROTOCOLS},
        'images': image_usage,
        'quartzcore_metal_like_unmatched': sorted(
            s for s in selref_sets[SURFACE_IMAGES[0]] if MTL_LIKE_RE.match(s) and s not in declared
        ),
        'renderbox_metal_like_unmatched': sorted(
            s for s in selref_sets[SURFACE_IMAGES[-1]] if MTL_LIKE_RE.match(s) and s not in declared
        ),
    }


def _launchd_guard_got(launchd_bytes: bytes):
    """Locate ___stack_chk_guard chained fixup bind address in sbin/launchd."""
    lm = macho(launchd_bytes)
    fixup_cmd = next((c for c in lm['commands'] if c[0] == 0x80000034), None)
    require(fixup_cmd is not None, 'Expected LC_DYLD_CHAINED_FIXUPS in sbin/launchd')
    off, sz = struct.unpack_from('<2I', launchd_bytes, fixup_cmd[1] + 8)
    fh = launchd_bytes[off:off + sz]
    _, starts_off, imports_off, syms_off, imports_cnt, _, _ = struct.unpack_from('<7I', fh, 0)
    imports = []
    for i in range(imports_cnt):
        val, = struct.unpack_from('<I', fh, imports_off + 4 * i)
        end = fh.index(b'\0', syms_off + (val >> 9))
        imports.append(fh[syms_off + (val >> 9):end].decode('ascii', 'replace'))
    seg_cnt, = struct.unpack_from('<I', fh, starts_off)
    seg_offs = struct.unpack_from(f'<{seg_cnt}I', fh, starts_off + 4)
    hits = []
    for so in seg_offs:
        if so == 0:
            continue
        _, page_sz, ptr_fmt, seg_off, _, page_cnt = struct.unpack_from('<IHHQIH', fh, starts_off + so)
        starts = struct.unpack_from(f'<{page_cnt}H', fh, starts_off + so + 22)
        for pi, pstart in enumerate(starts):
            if pstart == 0xffff:
                continue
            cursor = seg_off + pi * page_sz + pstart
            while True:
                raw, = struct.unpack_from('<Q', launchd_bytes, cursor)
                if ptr_fmt in (2, 6) and ((raw >> 63) & 1):
                    if imports[raw & 0xffffff] == '___stack_chk_guard':
                        seg = next(s for s in lm['segments'] if s['fileoff'] <= cursor < s['fileoff'] + s['filesize'])
                        hits.append(hex(seg['va'] + cursor - seg['fileoff']))
                nxt = (raw >> 51) & 0xfff
                if nxt == 0:
                    break
                cursor += nxt * 4
    require(len(hits) == 1, f'Expected single ___stack_chk_guard bind in launchd, got {hits}')
    return hits[0]


def audit_quartzcore_and_display(cache: DyldCache, launchd_bytes: bytes, backboard_plist_bytes: bytes):
    """Pin 20H392 display query contract and QuartzCore deep-framebuffer/RGhA/compression branches."""
    qc = '/System/Library/Frameworks/QuartzCore.framework/QuartzCore'
    iomfb = '/System/Library/PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer'
    query = cache.symbol('__ZL14query_displaysv')
    car_port = cache.symbol('_CARenderServerGetServerPort')
    cas_get = cache.symbol('__CASGetDisplays')
    require(cache.branch(query + 0x38) == car_port, 'query_displays must call CARenderServerGetServerPort at +0x38')
    require(cache.branch(query + 0x54) == cas_get, 'query_displays must call __CASGetDisplays at +0x54')
    require(cache.read(query + 0x5c4, 4) == bytes.fromhex('c0035fd6'), 'query_displays RET checkpoint at +0x5c4')

    # Verify CASGetDisplays Mach message ID (40231) and reply ID (40331)
    cas_req = struct.unpack('<2I', cache.read(0x18855d6b8, 8))[1]
    require(cas_req == 40231, f'Expected CASGetDisplays request ID 40231, got {cas_req}')
    require(cache.read(cas_get + 0xf0, 4) == bytes.fromhex('69b19352'), 'Expected mov w9, #40331 in __CASGetDisplays')

    guard = cache.symbol('___stack_chk_guard')
    qc_guard_slot = cache.adrp_ldr64(query + 0x24, 8, 8)
    require(cache.pointer(qc_guard_slot) == guard, 'QuartzCore stack guard pointer must equal libc ___stack_chk_guard')
    launchd_guard_slot = _launchd_guard_got(launchd_bytes)

    backboard = plistlib.loads(backboard_plist_bytes)
    require(backboard['ProgramArguments'] == ['/usr/libexec/backboardd'] and
            backboard['MachServices']['com.apple.CARenderServer'] == {'ResetAtClose': True},
            'Unexpected backboardd MachServices declaration')

    # QuartzCore debug options & values + deep-framebuffer / RGhA / compression branches
    opts_ptr = cache.symbol('__ZL21debug_option_env_vars')
    vals_ptr = cache.symbol('__ZL20debug_value_env_vars')
    debug_options = {i: cache.cstring(cache.pointer(opts_ptr + i * 8)) for i in range(153)}
    debug_values = {i: cache.cstring(cache.pointer(vals_ptr + i * 8)) for i in range(54)}
    opt_index = {v: k for k, v in debug_options.items()}
    val_index = {v: k for k, v in debug_values.items()}

    # Locate _ca_debug_options array from __ZL10init_debugPv (+0x68/+0x6c)
    init_debug = cache.symbol('__ZL10init_debugPv')
    ca_debug_options_va = cache.adrp_add(init_debug + 0x70, 20)
    ca_debug_values_va = cache.adrp_add(init_debug + 0xe4, 23)
    require(debug_options[121] == 'CA_FORCE_FP16_FRAMEBUFFER', 'Expected debug_option[121] = CA_FORCE_FP16_FRAMEBUFFER')
    require(debug_options[61] == 'CA_DISABLE_FRAMEBUFFER_COMPRESSION', 'Expected debug_option[61] = CA_DISABLE_FRAMEBUFFER_COMPRESSION')
    require(debug_options[144] == 'CA_ALLOW_EDR_MIRRORING', 'Expected debug_option[144] = CA_ALLOW_EDR_MIRRORING')
    require(debug_values[17] == 'CA_DISPLAY_EDR_HEADROOM', 'Expected debug_value[17] = CA_DISPLAY_EDR_HEADROOM')

    # Confirm CA_FP16_MIN_HEADROOM is absent in 20H392 QuartzCore __TEXT,__cstring
    qc_img = cache.image_macho(qc)
    qc_cstrings = b''.join(
        cache.read(sec['va'], sec['size'])
        for s in qc_img['segments'] for sec in s['sections'] if sec['name'] == '__cstring'
    )
    has_fp16_min_headroom = b'CA_FP16_MIN_HEADROOM\0' in qc_cstrings
    require(not has_fp16_min_headroom, '20H392 QuartzCore surprisingly contains CA_FP16_MIN_HEADROOM')

    fb_fmt = cache.symbol('__ZN2CA12WindowServer12IOMFBDisplay24framebuffer_pixel_formatEv')
    # Verify key checks inside framebuffer_pixel_format:
    # +0x10/+0x14: mov w20, 'RGhA' (0x52476841); +0x18: ldrb w8, [CA_FORCE_FP16_FRAMEBUFFER]
    require(cache.read(fb_fmt + 0x10, 8) == bytes.fromhex('34088d52f448aa72'), 'Expected RGhA immediate in framebuffer_pixel_format')
    # +0x34: fmov s1, #1.0; +0x50: fmov s1, #8.0
    require(cache.read(fb_fmt + 0x34, 4) == bytes.fromhex('01102e1e') and
            cache.read(fb_fmt + 0x50, 4) == bytes.fromhex('0110241e'), 'Expected hardcoded 1.0 and 8.0 EDR thresholds')
    # +0xa4/+0xb4: CADeviceIsVirtualized check; +0x110: mov w1, 'BGRA'
    virt_flag = cache.symbol('__ZZ21CADeviceIsVirtualizedE14is_virtualized')
    virt_block = cache.symbol('___CADeviceIsVirtualized_block_invoke')
    cif10_flag = cache.symbol('__ZZ16CADeviceUseCIF10E12enable_cif10')
    cif10_block = cache.symbol('___CADeviceUseCIF10_block_invoke')
    fb_comp_flag = cache.symbol('__ZZ33CADeviceUseFramebufferCompressionE18enable_compression')
    fb_comp_block = cache.symbol('___CADeviceUseFramebufferCompression_block_invoke')
    univ_comp_flag = cache.symbol('__ZZ36CADeviceSupportsUniversalCompressionE9universal')
    univ_comp_block = cache.symbol('___CADeviceSupportsUniversalCompression_block_invoke')
    lossy_comp_flag = cache.symbol('__ZZ41CADeviceSupportsLossyUniversalCompressionE5lossy')
    lossy_comp_block = cache.symbol('___CADeviceSupportsLossyUniversalCompression_block_invoke')

    require(cache.cfstring(cache.adrp_add(virt_block + 0x8, 0)) == 'ChipID', 'CADeviceIsVirtualized must query ChipID')
    require(cache.read(virt_block + 0x18, 4) == bytes.fromhex('08c09f52'), 'CADeviceIsVirtualized compares ChipID == 0xfe00')
    require(cache.cfstring(cache.adrp_add(cif10_block + 0x20, 0)) == 'Aixt/MEN2O2B7f+8m4TxUA' and
            cache.cfstring(cache.adrp_add(cif10_block + 0x48, 0)) == 'CAEnableDeepFramebuffer',
            'CADeviceUseCIF10 must read MG Aixt/MEN2O2B7f+8m4TxUA and CAEnableDeepFramebuffer')
    require(cache.cfstring(cache.adrp_add(fb_comp_block + 0x6c, 0)) == 'CAEnableFramebufferCompression',
            'CADeviceUseFramebufferCompression must read CAEnableFramebufferCompression')
    require(cache.cfstring(cache.adrp_add(univ_comp_block + 0xc, 0)) == 'AoKnINTLPoKML3ctoP0AZg' and
            cache.cfstring(cache.adrp_add(univ_comp_block + 0x24, 1)) == 'universal-buffer-compression',
            'CADeviceSupportsUniversalCompression must check AoKnINTLPoKML3ctoP0AZg / universal-buffer-compression')
    require(cache.cfstring(cache.adrp_add(lossy_comp_block + 0xc, 0)) == 'AoKnINTLPoKML3ctoP0AZg' and
            cache.cfstring(cache.adrp_add(lossy_comp_block + 0x24, 1)) == 'universal-lossy-buffer-compression',
            'CADeviceSupportsLossyUniversalCompression must check universal-lossy-buffer-compression')

    # Verify IOMFBDisplay::compressed_pixel_format is identity pass-through (mov x0, x1; ret)
    iomfb_comp_fmt = cache.symbol('__ZNK2CA12WindowServer12IOMFBDisplay23compressed_pixel_formatEjm')
    require(cache.read(iomfb_comp_fmt, 8) == bytes.fromhex('e00301aac0035fd6'),
            'Expected IOMFBDisplay::compressed_pixel_format to return format unchanged')

    return {
        'display_query': {
            'query_displays_va': hex(query),
            'query_displays_ret_offset': '0x5c4',
            'CARenderServerGetServerPort_va': hex(car_port),
            'CASGetDisplays_va': hex(cas_get),
            'CASGetDisplays_request_id': cas_req,
            'CASGetDisplays_reply_id': 40331,
            'iomfb_populate_display_infos_va': hex(cache.symbol('_iomfb_populate_display_infos')),
            'iomfb_globals': {
                name: hex(cache.symbol(name))
                for name in ('_s_number_display_pipes', '_s_number_display_instances', '_s_display_infos_len')
            },
            'libsystem_c_stack_chk_guard': hex(guard),
            'quartzcore_stack_chk_guard_slot': hex(qc_guard_slot),
            'launchd_stack_chk_guard_got_va': launchd_guard_slot,
            'launchd_sha256': sha256_bytes(launchd_bytes),
            'backboardd_plist_sha256': sha256_bytes(backboard_plist_bytes),
            'backboardd_program_arguments': backboard['ProgramArguments'],
        },
        'quartzcore_framebuffer_branches': {
            'IOMFBDisplay_framebuffer_pixel_format_va': hex(fb_fmt),
            'IOMFBDisplay_compressed_pixel_format_va': hex(iomfb_comp_fmt),
            'IOMFBDisplay_compressed_pixel_format_is_passthrough': True,
            'AppleDisplay_compressed_pixel_format_va': hex(cache.symbol('__ZNK2CA12WindowServer12AppleDisplay23compressed_pixel_formatEjm')),
            'has_CA_FP16_MIN_HEADROOM': has_fp16_min_headroom,
            'edr_headroom_thresholds_hardcoded': {'min_edr_headroom': 1.0, 'min_potential_headroom': 8.0},
            'debug_options_base': hex(ca_debug_options_va),
            'debug_values_base': hex(ca_debug_values_va),
            'tracked_debug_indices': {
                'CA_COLOR_FORMATS': {'kind': 'bool_option', 'index': opt_index['CA_COLOR_FORMATS'], 'va': hex(ca_debug_options_va + opt_index['CA_COLOR_FORMATS'])},
                'CA_DISABLE_FRAMEBUFFER_COMPRESSION': {'kind': 'bool_option', 'index': opt_index['CA_DISABLE_FRAMEBUFFER_COMPRESSION'], 'va': hex(ca_debug_options_va + opt_index['CA_DISABLE_FRAMEBUFFER_COMPRESSION'])},
                'CA_FORCE_FP16_FRAMEBUFFER': {'kind': 'bool_option', 'index': opt_index['CA_FORCE_FP16_FRAMEBUFFER'], 'va': hex(ca_debug_options_va + opt_index['CA_FORCE_FP16_FRAMEBUFFER'])},
                'CA_ALLOW_EDR_MIRRORING': {'kind': 'bool_option', 'index': opt_index['CA_ALLOW_EDR_MIRRORING'], 'va': hex(ca_debug_options_va + opt_index['CA_ALLOW_EDR_MIRRORING'])},
                'CA_DISPLAY_EDR_HEADROOM': {'kind': 'float_value', 'index': val_index['CA_DISPLAY_EDR_HEADROOM'], 'va': hex(ca_debug_values_va + 4 * val_index['CA_DISPLAY_EDR_HEADROOM'])},
            },
            'capability_flags': {
                'CADeviceIsVirtualized': {'va': hex(virt_flag), 'invoke': hex(virt_block), 'rule': 'MGGetSInt64Answer("ChipID", 0) == 0xfe00'},
                'CADeviceUseCIF10': {'va': hex(cif10_flag), 'invoke': hex(cif10_block), 'mg_key': 'Aixt/MEN2O2B7f+8m4TxUA', 'pref_override': 'CAEnableDeepFramebuffer'},
                'CADeviceUseFramebufferCompression': {'va': hex(fb_comp_flag), 'invoke': hex(fb_comp_block), 'pref_override': 'CAEnableFramebufferCompression'},
                'CADeviceUseCompression': {'va': hex(cache.symbol('__ZZ22CADeviceUseCompressionE18enable_compression')), 'invoke': hex(cache.symbol('___CADeviceUseCompression_block_invoke')), 'pref_override': 'CAEnableIOSurfaceCompression'},
                'CADeviceSupportsUniversalCompression': {'va': hex(univ_comp_flag), 'invoke': hex(univ_comp_block), 'mg_key': 'AoKnINTLPoKML3ctoP0AZg', 'dict_key': 'universal-buffer-compression'},
                'CADeviceSupportsLossyUniversalCompression': {'va': hex(lossy_comp_flag), 'invoke': hex(lossy_comp_block), 'mg_key': 'AoKnINTLPoKML3ctoP0AZg', 'dict_key': 'universal-lossy-buffer-compression'},
            },
        },
    }


def _parse_mtlb(rel, data):
    """Parse an MTLB file and extract all module bitcode blobs."""
    if data[:4] == b'\xca\xfe\xba\xbe':
        n, = struct.unpack_from('>I', data, 4)
        _, _, off, sz, _ = struct.unpack_from('>5I', data, 8)
        mtlb = data[off:off + sz]
        container = f'universal:{n}'
    else:
        mtlb = data
        container = 'thin'
    if mtlb[:4] != b'MTLB':
        kind = 'macho_applegpu' if mtlb[:4] == b'\xcf\xfa\xed\xfe' else 'agx_runtime_blob'
        return {'file': rel, 'bytes': len(data), 'sha256': sha256_bytes(data), 'kind': kind,
                'header_hex': mtlb[:16].hex(), 'modules': []}

    total_sz, = struct.unpack_from('<Q', mtlb, 16)
    require(total_sz == len(mtlb), f'{rel}: MTLB declared size {total_sz} != {len(mtlb)}')
    sections = list(struct.iter_unpack('<2Q', mtlb[24:88]))
    at, length = sections[0]
    count = struct.unpack_from('<I', mtlb, at)[0] if length >= 4 else 0
    if count == 0:
        return {'file': rel, 'bytes': len(data), 'sha256': sha256_bytes(data), 'kind': 'empty_mtlb',
                'container': container, 'header_hex': mtlb[:16].hex(), 'modules': []}

    cursor = at + 4
    modules = []
    for index in range(count):
        rec_size, = struct.unpack_from('<I', mtlb, cursor)
        end, tag_at = cursor + rec_size, cursor + 4
        tags = {}
        while tag_at < end:
            tag = mtlb[tag_at:tag_at + 4]
            tag_at += 4
            if tag == b'ENDT':
                break
            n, = struct.unpack_from('<H', mtlb, tag_at)
            tag_at += 2
            tags[tag] = mtlb[tag_at:tag_at + n]
            tag_at += n
        require(b'NAME' in tags and b'TYPE' in tags and b'OFFT' in tags and b'MDSZ' in tags,
                f'{rel}[{index}]: missing required MTLB tags')
        name = tags[b'NAME'][:-1].decode('ascii', 'replace')
        ftype = tags[b'TYPE'][0]
        _, _, bc_off = struct.unpack('<3Q', tags[b'OFFT'])
        md_sz, = struct.unpack('<Q', tags[b'MDSZ'])
        wrapper = mtlb[sections[3][0] + bc_off:sections[3][0] + bc_off + md_sz]
        if b'HASH' in tags:
            require(hashlib.sha256(wrapper).digest() == tags[b'HASH'], f'{rel}[{index}] {name}: HASH mismatch')
        magic, ver, off, bc_sz, cpu = struct.unpack_from('<5I', wrapper)
        require(magic == 0x0b17c0de and ver == 0 and off >= 20 and bc_sz > 4 and cpu == 0xffffffff,
                f'{rel}[{index}] {name}: invalid LLVM bitcode wrapper')
        bc = wrapper[off:off + bc_sz]
        require(bc[:4] == b'BC\xc0\xde', f'{rel}[{index}] {name}: missing BC magic')
        modules.append({
            'file': rel, 'index': index, 'name': name, 'type': ftype,
            'module_bytes': md_sz, 'wrapper_sha256': sha256_bytes(wrapper),
            'bitcode_sha256': sha256_bytes(bc), 'bitcode': bc,
        })
        cursor = end
    return {'file': rel, 'bytes': len(data), 'sha256': sha256_bytes(data), 'kind': 'mtlb',
            'container': container, 'header_hex': mtlb[:16].hex(), 'modules': modules}


def _disassemble_module(item, llvm_dis):
    bc = item.pop('bitcode')
    proc = subprocess.run([str(llvm_dis), '-', '-o', '-'], input=bc, capture_output=True, timeout=15)
    require(proc.returncode == 0,
            f'llvm-dis failed on {item["file"]}[{item["index"]}] {item["name"]}: {proc.stderr.decode("utf-8", "replace")[:200]}')
    text = proc.stdout.decode('utf-8', 'replace')
    triple_m = re.search(r'^target triple = "([^"]+)"$', text, re.M)
    require(triple_m is not None, f'Missing target triple in {item["file"]}[{item["index"]}]')
    stages = [s for s in AIR_STAGES if re.search(r'^!air\.' + s + r' = ', text, re.M)]
    intrinsics = sorted({a or b for a, b in re.findall(r'@(?:"(air\.[^"]+)"|(air\.[^\s(]+))\(', text)})
    item.update({
        'triple': triple_m[1],
        'stages': stages,
        'stage_name': stages[0] if len(stages) == 1 else STAGE_TYPE_NAMES.get(item['type'], 'other'),
        'air_intrinsics': intrinsics,
    })
    return item


@contextlib.contextmanager
def open_dmg_root(dmg_path: Path, root_override: Path | None, apfs_fuse: Path):
    """Yield an OS root directory from either --root or a temporary read-only apfs-fuse mount."""
    if root_override is not None:
        yield root_override / 'root' if (root_override / 'root').is_dir() else root_override
        return
    require(dmg_path.is_file(), f'OS DMG not found: {dmg_path}')
    require(apfs_fuse.is_file(), f'apfs-fuse not found: {apfs_fuse}')
    mnt = Path(tempfile.mkdtemp(prefix='nuwa-metal-dmg-'))
    mounted = False
    try:
        subprocess.run([str(apfs_fuse), '-o', 'ro', str(dmg_path), str(mnt)], check=True, timeout=60)
        mounted = True
        yield mnt / 'root' if (mnt / 'root').is_dir() else mnt
    finally:
        if mounted:
            subprocess.run(['fusermount', '-u', str(mnt)], check=False, timeout=30)
        with contextlib.suppress(OSError):
            mnt.rmdir()


def extract_and_audit_dmg(dmg_path: Path, root_override: Path | None, apfs_fuse: Path,
                          llvm_dis: Path, out_dir: Path, reuse_extracted: bool):
    """Extract Info.plist, launchd, backboardd plist, and every .metallib; decode all AIR bitcode."""
    extracted_dir = out_dir / 'metallibs'
    os_files_dir = out_dir / 'os-files'
    if reuse_extracted and extracted_dir.is_dir() and (os_files_dir / 'AGXMetalA11.Info.plist').is_file():
        agx_plist = (os_files_dir / 'AGXMetalA11.Info.plist').read_bytes()
        launchd_bytes = (os_files_dir / 'launchd').read_bytes()
        backboard_bytes = (os_files_dir / 'com.apple.backboardd.plist').read_bytes()
        metallib_paths = sorted(p for p in extracted_dir.rglob('*.metallib') if p.is_file())
        parsed_libs = [_parse_mtlb(p.relative_to(extracted_dir).as_posix(), p.read_bytes()) for p in metallib_paths]
    else:
        with open_dmg_root(dmg_path, root_override, apfs_fuse) as root:
            os_files_dir.mkdir(parents=True, exist_ok=True)
            agx_plist = (root / 'System/Library/Extensions/AGXMetalA11.bundle/Info.plist').read_bytes()
            launchd_bytes = (root / 'sbin/launchd').read_bytes()
            backboard_bytes = (root / 'System/Library/LaunchDaemons/com.apple.backboardd.plist').read_bytes()
            (os_files_dir / 'AGXMetalA11.Info.plist').write_bytes(agx_plist)
            (os_files_dir / 'launchd').write_bytes(launchd_bytes)
            (os_files_dir / 'com.apple.backboardd.plist').write_bytes(backboard_bytes)

            parsed_libs = []
            for src in sorted(root.rglob('*.metallib')):
                if not src.is_file():
                    continue
                rel = src.relative_to(root).as_posix()
                data = src.read_bytes()
                dst = extracted_dir / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(data)
                parsed_libs.append(_parse_mtlb(rel, data))

    jobs = [mod for lib in parsed_libs for mod in lib['modules']]
    workers = min(16, max(4, os.cpu_count() or 4))
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        decoded_modules = list(pool.map(lambda m: _disassemble_module(m, llvm_dis), jobs))

    by_file = {}
    for mod in decoded_modules:
        by_file.setdefault(mod['file'], []).append(mod)

    libraries_summary = []
    for lib in parsed_libs:
        mods = by_file.get(lib['file'], [])
        libraries_summary.append({
            'file': lib['file'],
            'bytes': lib['bytes'],
            'sha256': lib['sha256'],
            'kind': lib['kind'],
            'container': lib.get('container'),
            'header_hex': lib['header_hex'],
            'module_count': len(mods),
            'triples': dict(Counter(m['triple'] for m in mods)),
            'stages': dict(Counter(m['stage_name'] for m in mods)),
            'air_intrinsics': sorted({i for m in mods for i in m['air_intrinsics']}),
        })

    llvm_ver = subprocess.check_output([str(llvm_dis), '--version'], text=True).strip()
    all_intrinsics = sorted({i for m in decoded_modules for i in m['air_intrinsics']})
    air_summary = {
        'llvm_dis_path': str(llvm_dis),
        'llvm_dis_version': llvm_ver,
        'metallib_files_total': len(libraries_summary),
        'by_kind': dict(Counter(x['kind'] for x in libraries_summary)),
        'modules_decoded_total': len(decoded_modules),
        'triples': dict(Counter(m['triple'] for m in decoded_modules)),
        'stages': dict(Counter(m['stage_name'] for m in decoded_modules)),
        'distinct_air_intrinsics_count': len(all_intrinsics),
        'distinct_air_intrinsics': all_intrinsics,
        'libraries': libraries_summary,
    }
    return agx_plist, launchd_bytes, backboard_bytes, air_summary, decoded_modules


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache-dir', type=Path, default=root / 'out/dyld-cache-20261124')
    parser.add_argument('--dmg', type=Path, default=root.parent / 'out/bins-20h392/087-86698-044.dmg')
    parser.add_argument('--root', type=Path, default=None, help='Already mounted/extracted OS root (skips apfs-fuse)')
    parser.add_argument('--kernel', type=Path, default=root / 'out/apple-inputs/kernelcache.decompressed')
    parser.add_argument('--apfs-fuse', type=Path, default=Path(shutil.which('apfs-fuse') or DEFAULT_APFS_FUSE))
    parser.add_argument('--llvm-dis', type=Path, default=Path(shutil.which('llvm-dis') or '/usr/bin/llvm-dis'))
    parser.add_argument('--out', type=Path, default=root / 'out/nuwa-metal-20h392-20261214')
    parser.add_argument('--reuse-extracted', action='store_true',
                        help='Reuse already extracted metallibs/os-files in --out if present')
    args = parser.parse_args()

    require(args.llvm_dis.is_file(), f'llvm-dis not found: {args.llvm_dis}')
    out_dir = args.out
    out_dir.mkdir(parents=True, exist_ok=True)

    agx_plist, launchd_bytes, backboard_bytes, air_summary, decoded_modules = extract_and_audit_dmg(
        args.dmg, args.root, args.apfs_fuse, args.llvm_dis, out_dir, args.reuse_extracted
    )

    cache = DyldCache(args.cache_dir)
    try:
        all_images = sorted({
            '/System/Library/Frameworks/Metal.framework/Metal',
            '/System/Library/PrivateFrameworks/IOGPU.framework/IOGPU',
            '/System/Library/Frameworks/IOKit.framework/Versions/A/IOKit',
            '/System/Library/Extensions/AGXMetalA11.bundle/AGXMetalA11',
            '/usr/lib/system/libsystem_c.dylib',
            '/usr/lib/system/libsystem_kernel.dylib',
            *SURFACE_IMAGES,
        })
        cache.load_symbols(all_images)

        discovery = audit_metal_discovery(cache, args.kernel, agx_plist)
        device_abi = audit_metal_device_abi(cache)
        renderbox = audit_renderbox(cache, device_abi['device']['own_methods'])
        api_surface = audit_metal_api_surface(cache)
        qc_display = audit_quartzcore_and_display(cache, launchd_bytes, backboard_bytes)

        report = {
            'target': {'product': 'iPhone10,3', 'os': 'iOS 16.7.16', 'build': '20H392', 'soc': 't8015', 'gpu': 'AGXMetalA11'},
            'dyld_cache': {
                'dir': str(args.cache_dir),
                'files': cache.file_names,
                'uuid': cache.uuid,
                'symbol_file_uuid': cache.symbol_file_uuid,
                'shared_region_start': hex(cache.region),
                'shared_region_size': hex(cache.region_size),
                'max_slide': hex(cache.max_slide),
                'objc_opts_offset': hex(cache.objc_opts_offset),
                'image_count': len(cache.images_by_name),
            },
            'discovery_contract': discovery,
            'metal_device_abi': device_abi,
            'renderbox': renderbox,
            'metal_api_surface': api_surface,
            'display_query': qc_display['display_query'],
            'quartzcore_framebuffer_branches': qc_display['quartzcore_framebuffer_branches'],
            'air_metallibs': air_summary,
            'limitations': [
                'Static offline inspection only; no runtime Metal device creation or shader compilation/execution occurred.',
                'Protocol selector sets were extracted directly from 20H392 dyld cache __objc_protolist metadata.',
            ],
        }
    finally:
        cache.close()

    report_path = out_dir / 'nuwa-metal-20h392-report.json'
    modules_path = out_dir / 'air-modules.json'
    report_path.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    modules_path.write_text(json.dumps(decoded_modules, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({
        'report': str(report_path),
        'modules_report': str(modules_path),
        'cache_uuid': report['dyld_cache']['uuid'],
        'mtl_device_size': device_abi['device']['instance_size'],
        'mtl_device_own_methods': device_abi['device']['own_method_count'],
        'agx_principal_class': discovery['agx_bundle_info_plist']['NSPrincipalClass'],
        'metallib_files': air_summary['metallib_files_total'],
        'air_modules': air_summary['modules_decoded_total'],
        'air_triples': air_summary['triples'],
        'distinct_air_intrinsics': air_summary['distinct_air_intrinsics_count'],
    }, indent=2))


if __name__ == '__main__':
    main()
