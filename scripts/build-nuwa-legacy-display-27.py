#!/usr/bin/env python3
"""Build the nuwa display and peripheral archive for iOS 18.6.2 (22G100 / D64AP)."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tomllib
from kernel_target import ARCH, IOS_VERSION, TRIPLE

BUILD = os.environ.get('UNIXNU_IPSW_BUILD') or '22G100'
_SUPPORTED_TARGETS = {
    ('18', '22G100'): ('d64ap', 'ios-18.6.2-22G100'),
}
_TARGET_KEY = (IOS_VERSION.split('.')[0], BUILD)
if ARCH != 'arm64e' or _TARGET_KEY not in _SUPPORTED_TARGETS:
    raise SystemExit(f'build-nuwa-legacy-display-27.py supports arm64e iOS 18 (22G100), got {ARCH} {IOS_VERSION} {BUILD}.')
_DEVICE_CLASS, _DEFAULT_PROFILE = _SUPPORTED_TARGETS[_TARGET_KEY]

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/native-legacy-display'
OUT.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(ROOT / 'kits/XnuPrelink'))
sys.path.insert(0, str(ROOT / 'scripts'))
_spec = importlib.util.spec_from_file_location('prepare_storage_headers', ROOT / 'scripts/prepare-storage-headers.py')
prepare_storage_headers = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(prepare_storage_headers)


def abi_fixture(stem):
    cls = Path(__file__).resolve().with_name(f'{stem}-{BUILD}-{_DEVICE_CLASS}.json')
    return cls if cls.is_file() else Path(__file__).resolve().with_name(f'{stem}-{BUILD}.json')


ABI_PATH = abi_fixture('legacy-display')
abi = json.loads(ABI_PATH.read_text())
BASE = abi.get('base_slots', 168)
slide = int(abi['collection_slide'], 16)
slots = [(int(t, 16), int(d, 16)) for t, d in abi['slots']]
D, R = abi['display'], abi['request']


def run(cmd, **kw):
    kw.setdefault('timeout', 300)
    return subprocess.check_output([str(x) for x in cmd], **kw)


def require(v, why):
    if not v:
        raise SystemExit(why)


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def discriminator(name):
    """clang ptrauth_string_discriminator: SipHash-2-4 with the fixed key, modulo 0xffff, plus one."""
    mask = (1 << 64) - 1
    rotl = lambda x, b: ((x << b) | (x >> (64 - b))) & mask  # noqa: E731
    key = bytes([0xb5, 0xd4, 0xc9, 0xeb, 0x79, 0x10, 0x4a, 0x79, 0x6f, 0xec, 0x8b, 0x1b, 0x42, 0x87, 0x81, 0xd4])
    k0, k1 = struct.unpack('<2Q', key)
    v = [0x736f6d6570736575 ^ k0, 0x646f72616e646f6d ^ k1, 0x6c7967656e657261 ^ k0, 0x7465646279746573 ^ k1]

    def rounds(n):
        for _ in range(n):
            v[0] = (v[0] + v[1]) & mask; v[1] = rotl(v[1], 13) ^ v[0]; v[0] = rotl(v[0], 32)
            v[2] = (v[2] + v[3]) & mask; v[3] = rotl(v[3], 16) ^ v[2]
            v[0] = (v[0] + v[3]) & mask; v[3] = rotl(v[3], 21) ^ v[0]
            v[2] = (v[2] + v[1]) & mask; v[1] = rotl(v[1], 17) ^ v[2]; v[2] = rotl(v[2], 32)

    data = name.encode()
    full = len(data) & ~7
    for i in range(0, full, 8):
        m = struct.unpack_from('<Q', data, i)[0]
        v[3] ^= m; rounds(2); v[0] ^= m
    b = len(data) << 56 & mask
    for i, c in enumerate(data[full:]):
        b |= c << (8 * i)
    v[3] ^= b; rounds(2); v[0] ^= b; v[2] ^= 0xff; rounds(4)
    return (v[0] ^ v[1] ^ v[2] ^ v[3]) % 0xffff + 1

PROTOTYPES = {
    'isMainDisplay': 'bool isMainDisplay()', 'getDotPitch': 'IOReturn getDotPitch(uint32_t *)',
    'supportedFrameInfo': 'IOReturn supportedFrameInfo(uint32_t,uint32_t *,char *,uint32_t *)=0',
    'getDisplayDimensions': 'void getDisplayDimensions(uint32_t *,uint32_t *)', 'startHardware': 'bool startHardware()',
    'kickSwapQueue': 'void kickSwapQueue()', 'completeCurrentSwap': 'void completeCurrentSwap()',
    'validateSwap': 'bool validateSwap(const OriginalLegacySwapRequest *)',
    'getRefreshAttributes': 'bool getRefreshAttributes(uint64_t *,bool)',
    'collectCompletionReports': 'IOReturn collectCompletionReports(uint32_t,void *,uint32_t *,uint32_t)=0',
    'applyStateRequest': 'int applyStateRequest(OriginalLegacyStateRequest *,bool)',
    'cancelSwapsAfterTimeout': 'bool cancelSwapsAfterTimeout()',
    'create_default_fb_surface': 'void create_default_fb_surface()',
}
PROTOTYPES = abi.get('prototypes', PROTOTYPES)
by_slot = {slot: name for name, slot in abi['methods'].items()}
PURE_TARGET = int(abi['pure_target'], 16) if 'pure_target' in abi else slots[214][0]
pure = {i for i, (t, _) in enumerate(slots) if t == PURE_TARGET}
renames = []
for base, (name, suffix) in abi['names'].items():
    mangled = f'_ZN25IOMobileFramebufferLegacy{len(name)}{name}{suffix}'
    slot = abi['methods'].get(base) or int(base[len('opaque'):])
    require(discriminator(mangled) == slots[slot][1], f'Reviewed name {name} has the diversity of slot {slot}')
    renames.append(f'#define {base} {name}\n')
leaves = ' '.join(f'LEAF({i})' for i in abi['leaves'])
HAS_DEFAULT_SURFACE = 'default_surface' in D and 'surface_root' in D
HAS_ALLOCATION_BINDING = '_native_legacy_surface_allocation' in abi['bindings']
default_surface_decl = ('extern "C" OSObject *native_legacy_default_surface_create(OSObject *,uint32_t,uint32_t);\n'
                        if HAS_DEFAULT_SURFACE else '')
default_surface_consts = (
    '#define NATIVE_LEGACY_DEFAULT_SURFACE 1\n'
    f"static constexpr unsigned kLegacyDefaultSurface={D['default_surface']};\n"
    if HAS_DEFAULT_SURFACE else '#define NATIVE_LEGACY_DEFAULT_SURFACE 0\n'
)
install_default_surface_method = (
    f''' bool installDefaultSurface(uint32_t width,uint32_t height) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  OSObject *root=nullptr,*surface=nullptr;
  memcpy(&surface,self+kLegacyDefaultSurface,sizeof(surface));
  IOLog("NativeLegacyDisplay: installDefaultSurface surface=%p %ux%u\\n",(void *)surface,width,height);
  if(surface)return true;
  memcpy(&root,self+{D['surface_root']},sizeof(root));
  IOLog("NativeLegacyDisplay: installDefaultSurface root=%p\\n",(void *)root);
  if(!root)return false;
  surface=native_legacy_default_surface_create(root,width,height);
  IOLog("NativeLegacyDisplay: installDefaultSurface created=%p\\n",(void *)surface);
  if(!surface)return false;
  memcpy(self+kLegacyDefaultSurface,&surface,sizeof(surface));
  return true;
 }}
''' if HAS_DEFAULT_SURFACE else ''
)

header = f'''// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include <libkern/libkern.h>
{default_surface_decl}struct OriginalLegacySwapRequest;
struct OriginalLegacyStateRequest {{uint32_t skipRequested,requested,skipPowered,powered;uint8_t changed;uint8_t pad[11];}};
static constexpr unsigned kLegacyVsyncClients={D['vsync_clients']};
static constexpr unsigned kRequestRect0={R['rect0']},kRequestRect1={R['rect1']},kRequestMasks={R['masks']},kRequestOptions={R['options']},kRequestDims={R['dims']},kRequestSurfaces={R['surfaces']},kRequestNext={R['next']};
#define NATIVE_LEGACY_LEAVES(LEAF) {leaves}
{default_surface_consts}#define NATIVE_LEGACY_CANCEL_SWAPS 1
{''.join(renames)}class IOMobileFramebufferLegacy : public IOService {{
 OSDeclareAbstractStructors(IOMobileFramebufferLegacy)
 unsigned char originalPrivate[{abi['instance_size']}-sizeof(IOService)];
public:
{install_default_surface_method} void installBootDimensions(uint32_t width,uint32_t height) {{
  memcpy(reinterpret_cast<unsigned char *>(this)+{D['width']},&width,4);memcpy(reinterpret_cast<unsigned char *>(this)+{D['height']},&height,4);
 }}
 const OriginalLegacySwapRequest *pendingSwapRequest() const {{
  const OriginalLegacySwapRequest *request=nullptr;
  memcpy(&request,reinterpret_cast<const unsigned char *>(this)+{D['head']},sizeof(request));return request;
 }}
 const OriginalLegacySwapRequest *queuedAfter(const OriginalLegacySwapRequest *request) const {{
  if(!request)return nullptr;
  const OriginalLegacySwapRequest *next=nullptr;
  memcpy(&next,reinterpret_cast<const unsigned char *>(request)+kRequestNext,sizeof(next));return next;
 }}
 bool activateOnlyPendingSwap(const OriginalLegacySwapRequest *request) {{
  auto self=reinterpret_cast<unsigned char *>(this);
  auto bytes=reinterpret_cast<const unsigned char *>(request);
  const void *current=nullptr,*head=nullptr,*tail=nullptr,*next=nullptr,*previous=nullptr;
  memcpy(&current,self+{D['current']},8);memcpy(&head,self+{D['head']},8);memcpy(&tail,self+{D['tail']},8);
  if(!request || current || head!=request)return false;
  memcpy(&next,bytes+{R['next']},8);memcpy(&previous,bytes+{R['prev']},8);
  if(previous!=self+{D['head']})return false;
  if(next) {{
   const void *link=self+{D['head']};
   memcpy(const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(next))+{R['prev']},&link,8);
  }} else if(tail!=bytes+{R['next']})return false;
  memcpy(self+{D['current']},&request,8);
  if(next) {{memcpy(self+{D['head']},&next,8);}}
  else {{const void *empty=nullptr,*emptyTail=self+{D['head']};memcpy(self+{D['head']},&empty,8);memcpy(self+{D['tail']},&emptyTail,8);}}
  return true;
 }}
 void free() override;
 bool init(OSDictionary *properties=nullptr) override;
 IOReturn setProperties(OSObject *) override;
 void systemWillShutdown(IOOptionBits) override;
 IOService *probe(IOService *,SInt32 *) override;
 bool start(IOService *) override;
 void stop(IOService *) override;
 IOWorkLoop *getWorkLoop() const override;
 IOReturn newUserClient(task_t,void *,UInt32,IOUserClient **) override;
 IOReturn setPowerState(unsigned long,IOService *) override;
'''
for i in range(BASE, len(slots)):
    if i in by_slot:
        header += f' virtual {PROTOTYPES[by_slot[i]]};\n'
    elif i in pure:
        header += f' virtual __attribute__((noreturn)) void opaque{i}()=0;\n'
    else:
        header += f' virtual __attribute__((deprecated("Unclassified ABI: never call from source"))) void opaque{i}();\n'
header += f'}};\nstatic_assert(sizeof(IOMobileFramebufferLegacy)=={abi["instance_size"]},"Actual original instance extent");\n'
(OUT / 'OriginalLegacyFramebufferABI.h').write_text(header)
print(run(['python3', ROOT / 'scripts/apply_nuwa_dpu_fp16.py', ROOT / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp'], text=True), end='')
print(run(['python3', ROOT / 'scripts/build-arm-driver.py', 'NativeLegacyDisplay'], text=True), end='')


def macho(data):
    magic, cpu, _, _, count = struct.unpack_from('<5I', data)
    require(magic == 0xfeedfacf and cpu == 0x100000c, 'arm64 Mach-O object')
    commands, segments, offset = [], [], 32
    for _ in range(count):
        command, size = struct.unpack_from('<2I', data, offset)
        commands.append((command, offset, size))
        if command == 0x19:
            nsects = struct.unpack_from('<I', data, offset + 64)[0]
            sections = []
            for i in range(nsects):
                at = offset + 72 + 80 * i
                va, length, fileoff = struct.unpack_from('<QQI', data, at + 32)
                sections.append({'name': data[at:at + 16].rstrip(b'\0').decode(), 'va': va, 'size': length,
                                 'fileoff': fileoff, 'command_offset': at})
            segments.append({'sections': sections})
        offset += size
    return {'commands': commands, 'segments': segments}


def object_symbols(data):
    commands = macho(data)['commands']
    st = next(p for c, p, _ in commands if c == 2)
    sy, count, strings, _ = struct.unpack_from('<4I', data, st + 8)
    found = []
    for i in range(count):
        ix, kind, _, _, va = struct.unpack_from('<IBBHQ', data, sy + i * 16)
        found.append((data[strings + ix:data.index(b'\0', strings + ix)].decode(), va, kind))
    return found


def object_vtable(data, found, name, count):
    va = next(v for n, v, _ in found if n == name)
    entries = {}
    for segment in macho(data)['segments']:
        for sec in segment['sections']:
            if sec['va'] <= va < sec['va'] + sec['size']:
                ro, rc = struct.unpack_from('<2I', raw if False else data, sec['command_offset'] + 56)
                for i in range(rc):
                    offset, bits = struct.unpack_from('<2I', data, ro + i * 8)
                    if bits >> 27 & 1 and bits >> 25 & 3 == 3 and bits >> 28 == 11:
                        entries[sec['va'] + offset] = (found[bits & 0xffffff][0],
                                                       struct.unpack_from('<Q', data, sec['fileoff'] + offset)[0])
    return [entries.get(va + 16 + i * 8) for i in range(count)]


obj = OUT / 'NativeLegacyDisplay.o'
raw = obj.read_bytes()
symbols = object_symbols(raw)
compiled = object_vtable(raw, symbols, '__ZTV19NativeLegacyDisplay', len(slots))
require(all(compiled), f'Exact owned {len(slots)}-entry vtable')
for i, (name, word) in enumerate(compiled):
    require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == slots[i][1],
            f'Slot {i} ({name}) signed with IA, address diversity and original diversity {slots[i][1]:#x}')
family = range(*(int(x, 16) for x in abi['family_text'])) if 'family_text' in abi else range(0xfffffe000a27c000, 0xfffffe000a29a000)
bindings = {name: int(va, 16) + slide for name, va in abi['bindings'].items()}
owned, native = [], []
for i, (name, _) in enumerate(compiled):
    if name.startswith(('__ZN19NativeLegacyDisplay', '__ZNK19NativeLegacyDisplay')):
        owned.append(i)
    elif '25IOMobileFramebufferLegacy' in name:
        require(i not in pure, f'No unresolved original abstract target at slot {i}')
        bindings[name] = slots[i][0] + slide
    else:
        require(i < BASE and slots[i][0] not in family, f'Slot {i} ({name}) inherited from kernel')
        native.append(i)
require(pure <= set(owned), 'Every original abstract slot is implemented')
undefined = {n for n, _, k in symbols if k == 1 and 'IOMobileFramebufferLegacy' in n}
require(undefined <= set(bindings), 'Every original-class import is bound: ' + ', '.join(sorted(undefined - set(bindings))))

DATA = {'__ZN25IOMobileFramebufferLegacy10gMetaClassE', '__ZTV25IOMobileFramebufferLegacy'}
text, addresses = '.text\n.p2align 2\n', ''
for name, va in sorted(bindings.items()):
    if name in DATA:
        addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
    else:
        addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
        text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
(OUT / 'original-bindings.S').write_text(text)
(OUT / 'original-addresses.S').write_text(addresses)
sdk = run(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
for stem in ('original-bindings', 'original-addresses'):
    run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', OUT / f'{stem}.S', '-o', OUT / f'{stem}.o'])
def _late_transform_macho(src_obj: Path, dst_obj: Path, sym: str) -> None:
    if shutil.which('brew'):
        llvm = Path(run(['brew', '--prefix', 'llvm'], text=True).strip()) / 'bin'
        run([llvm / 'llvm-objcopy', '--remove-section=__DATA,__mod_init_func', f'--globalize-symbol={sym}', src_obj, dst_obj])
        return
    buf = bytearray(src_obj.read_bytes())
    magic, _, _, _, ncmds, _, _ = struct.unpack_from('<7I', buf, 0)
    assert magic == 0xfeedfacf, f'bad Mach-O magic {magic:#x}'
    off = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from('<II', buf, off)
        if cmd == 0x19:  # LC_SEGMENT_64
            nsects = struct.unpack_from('<I', buf, off + 64)[0]
            soff = off + 72
            for _ in range(nsects):
                sect = buf[soff:soff+16].split(b'\x00', 1)[0]
                seg = buf[soff+16:soff+32].split(b'\x00', 1)[0]
                if seg in (b'__DATA', b'__DATA_CONST') and sect == b'__mod_init_func':
                    buf[soff:soff+16] = b'__mod_init_off\x00\x00'
                    sec_flags = struct.unpack_from('<I', buf, soff + 64)[0]
                    struct.pack_into('<I', buf, soff + 64, sec_flags & ~0xff)
                soff += 80
        elif cmd == 0x02:  # LC_SYMTAB
            symoff, nsyms, stroff, strsize = struct.unpack_from('<4I', buf, off + 8)
            for idx in range(nsyms):
                eoff = symoff + idx * 16
                n_strx, n_type = struct.unpack_from('<IB', buf, eoff)
                end = buf.find(b'\x00', stroff + n_strx, stroff + strsize)
                name = buf[stroff + n_strx:end].decode('utf-8', 'replace')
                if name in (sym, '_' + sym):
                    buf[eoff + 4] = n_type | 0x01  # N_EXT
        off += cmdsize
    dst_obj.write_bytes(buf)


late = OUT / 'NativeLegacyDisplay.late.o'
_late_transform_macho(obj, late, '__GLOBAL__sub_I_NativeLegacyDisplay.cpp')

r = json.loads((ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json').read_text().strip().rstrip(','))
KITS = ROOT / 'kits/sheng'


def _with_ccache(cmd):
    ccache = os.environ.get('BK_OBJECT_CACHE_WRAPPER', '').strip()
    cdir = os.environ.get('CCACHE_DIR', '').strip()
    if ccache and cdir and Path(ccache).is_file() and cmd and str(cmd[0]) != ccache:
        return [ccache, *cmd]
    return cmd


def compile_cpp(src, dst, extra=(), includes=()):
    cmd, args, i = [args0 for args0 in ([r['arguments'][0]] + list(includes))], r['arguments'], 1
    while i < len(args):
        value = args[i]
        if value == r['file']:
            cmd.append(str(src))
        elif value == '-o':
            cmd += ['-o', str(dst)]
            i += 1
        elif value in ('-MF', '-MT', '-MJ'):
            i += 1
        elif value == '-Xclang' and args[i + 1].startswith('-W'):
            i += 1
        elif value == '-D' and i + 1 < len(args) and args[i + 1].startswith('XNU_BOOT_PROGRESS='):
            i += 1
        elif not value.startswith(('-W', '-DXNU_BOOT_PROGRESS=')):
            cmd.append(value)
        i += 1
    _hot = {'NuwaVblank.cpp', 'NuwaFtm5Touch.cpp', 'NuwaCamSensorProbe.cpp'}
    _opt = ['-Oz'] if Path(src).name not in _hot else []
    cmd += ['-Wall', '-Wextra', '-Werror', '-Wno-unknown-warning-option', '-Wno-unused-parameter', '-Wno-unnecessary-virtual-specifier', '-Wno-c99-designator',
            '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion', '-mgeneral-regs-only',
            *_opt,
            '-I', str(ROOT / '.cache/xnu-work/osfmk'),
            '-I', str(ROOT / 'kits/Sm8550Platform/bus'),
            '-I', str(ROOT / 'kits/Sm8550Platform/ipc'),
            '-I', str(ROOT / 'kits/Sm8550Platform/trustzone'),
            *extra]
    run(_with_ccache(cmd), cwd=r['directory'])


legacy_display_extra = ()
if (ROOT / 'build/qcom-usb-debug/libQcomXnuUsbDebug.a').is_file() and (ROOT / 'refer/QcomXnuUsbDebug/include/QcomUsbScreenshot.h').is_file():
    legacy_display_extra = ('-I', str(ROOT / 'refer/QcomXnuUsbDebug/include'), '-DXNU_QCOM_USB_DEBUG=1')
if BUILD == '22G100':
    legacy_display_extra = ('-DNUWA_IOS18_STAGE1=1', *legacy_display_extra)
compile_cpp(KITS / 'LegacyDisplayProbe.cpp', OUT / 'LegacyDisplayProbe.o', legacy_display_extra)
support = OUT / 'LegacyDisplaySupport27.cpp'
support_parts = ['// SPDX-License-Identifier: BSD-2-Clause-Patent\n#include <stdint.h>\n']
if HAS_DEFAULT_SURFACE or not HAS_ALLOCATION_BINDING:
    support_parts.append(
        '#include <IOKit/IOMemoryDescriptor.h>\n'
        'extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);\n'
    )
if HAS_DEFAULT_SURFACE:
    support_parts.append(f'''#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
extern "C" OSObject *native_legacy_surface_create(OSObject *,void *,OSDictionary *);
extern "C" IOReturn native_legacy_surface_allocate(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *),native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *),native_legacy_surface_planes(OSObject *);
extern "C" OSObject *native_legacy_default_surface_create(OSObject *root,uint32_t width,uint32_t height) {{
    if(!root || !width || !height || width>16384 || height>16384)return nullptr;
    const uint64_t stride=(uint64_t(width)*4+127)&~uint64_t(127);
    const uint64_t bytes=(stride*height+4095)&~uint64_t(4095);
    OSDictionary *properties=OSDictionary::withCapacity(6);
    if(!properties)return nullptr;
    const char *keys[]={{"IOSurfaceWidth","IOSurfaceHeight","IOSurfaceBytesPerRow",
                        "IOSurfaceBytesPerElement","IOSurfacePixelFormat","IOSurfaceAllocSize"}};
    const uint64_t values[]={{width,height,stride,4,0x42475241,bytes}};
    bool valid=true;
    for(unsigned i=0;i<6 && valid;++i) {{
        OSNumber *number=OSNumber::withNumber(values[i],64);
        valid=number && properties->setObject(keys[i],number);
        if(number)number->release();
    }}
    OSObject *surface=valid?native_legacy_surface_create(root,nullptr,properties):nullptr;
    properties->release();
    if(!surface)return nullptr;
    IOReturn status=native_legacy_surface_allocate(surface);
    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);
    valid=status==kIOReturnSuccess && memory && memory->getLength()>=bytes &&
          native_legacy_surface_width(surface)==width && native_legacy_surface_height(surface)==height &&
          native_legacy_surface_stride(surface)==stride && native_legacy_surface_format(surface)==0x42475241 &&
          native_legacy_surface_planes(surface)==0;
    if(!valid){{surface->release();return nullptr;}}
    return surface;
}}
''')
if not HAS_ALLOCATION_BINDING:
    support_parts.append('''extern "C" uint64_t native_legacy_surface_allocation(OSObject *surface) {
    IOMemoryDescriptor *memory=native_legacy_surface_descriptor(surface);return memory?memory->getLength():0;
}
''')
support_parts.append(
    f"extern \"C\" const unsigned native_legacy_request_layout[6]={{{R['rect0']},{R['rect1']},{R['masks']},{R['options']},{R['dims']},{R['surfaces']}}};\n")
if os.environ.get('XNU_BOOT_PROGRESS') != '1':
    support_parts.append('''extern "C" {char boot_progress_ext[8][48];}
extern "C" int boot_progress_prepare_scanout(void) {return 1;}
extern "C" void boot_progress_cancel_scanout(void) {}
extern "C" void boot_progress_stage(const char *) {}
extern "C" int boot_progress_pulse_anchor(uintptr_t,uint64_t,unsigned,unsigned,unsigned) {return 0;}
''')
support.write_text(''.join(support_parts))
compile_cpp(support, OUT / 'LegacyDisplaySupport27.o')

compile_cpp(KITS / 'KeyStoreProbe.cpp', OUT / 'KeyStoreProbe.o',
            ('-I', str(ROOT / 'drivers/AppleKeyStoreState')))
compile_cpp(KITS / 'passcode/NuwaAcmProbe.cpp', OUT / 'NuwaAcmProbe.o')
print(run(['python3', ROOT / 'scripts/build-arm-driver.py', 'NativeKeyStoreEvents'], text=True), end='')
keyevents_late = ROOT / 'build/apple-key-store-state/NativeKeyStoreEvents.late.o'
_late_transform_macho(ROOT / 'build/apple-key-store-state/NativeKeyStoreEvents.o', keyevents_late, '__GLOBAL__sub_I_NativeKeyStoreEvents.cpp')
print(run(['python3', ROOT / 'scripts/build-arm-driver.py', 'NativeGOPPresenter'], text=True), end='')
gop_late = ROOT / 'build/native-gop-presenter/NativeGOPPresenter.late.o'
_late_transform_macho(ROOT / 'build/native-gop-presenter/NativeGOPPresenter.o', gop_late, '__GLOBAL__sub_I_NativeGOPPresenter.cpp')

# Compile NativeHidInput against pinned IOHIDFamily headers without triggering ShengNovatekTouch.
DEVICE = Path(os.environ.get('UNIXNU_DEVICE') or KITS.resolve().parents[1])
profile_path = Path(os.environ['UNIXNU_OS_PROFILE']) if os.environ.get('UNIXNU_OS_PROFILE') else ROOT / f'profiles/os/{_DEFAULT_PROFILE}/profile.toml'
profile = tomllib.loads(profile_path.read_text())
pins = {e['name']: e for e in profile.get('source', [])}
hid_src = (ROOT / 'refer/IOHIDFamily').resolve()
storage_src = (ROOT / 'refer/IOStorageFamily').resolve()
prepare_storage_headers.pinned_source(hid_src, pins['IOHIDFamily']['commit'])
HID_HDR_OUT = OUT / 'hid-headers'
hdr_report = prepare_storage_headers.prepare(storage_src, pins['IOStorageFamily']['commit'], HID_HDR_OUT)
hid_inc = HID_HDR_OUT / 'include'
for sdir, rel in ((hid_src / 'IOHIDFamily', 'IOKit/hid'), (hid_src / 'IOHIDSystem/IOKit/hidsystem', 'IOKit/hidsystem')):
    dst = hid_inc / rel
    dst.mkdir(parents=True, exist_ok=True)
    for p in sorted(sdir.glob('*.h')):
        shutil.copyfile(p, dst / p.name)
mac_kernel_hdrs = Path(hdr_report['sdk']) / 'System/Library/Frameworks/Kernel.framework/Versions/A/Headers'
if not (mac_kernel_hdrs / 'IOKit/graphics/IOGraphicsTypes.h').exists():
    gfx_hdr = hid_inc / 'IOKit/graphics/IOGraphicsTypes.h'
    gfx_hdr.parent.mkdir(parents=True, exist_ok=True)
    gfx_hdr.write_text(
        '#ifndef _IOKIT_IOGRAPHICSTYPES_H\n'
        '#define _IOKIT_IOGRAPHICSTYPES_H\n'
        '#include <IOKit/IOTypes.h>\n'
        'typedef struct IOGPoint { SInt16 x; SInt16 y; } IOGPoint;\n'
        'typedef struct IOGSize { SInt16 width; SInt16 height; } IOGSize;\n'
        'typedef struct IOGBounds { SInt16 minx; SInt16 maxx; SInt16 miny; SInt16 maxy; } IOGBounds;\n'
        '#endif\n'
    )
if not (mac_kernel_hdrs / 'HIDDriverKit/IOHIDDevice.h').exists():
    dk_hdr = hid_inc / 'HIDDriverKit/IOHIDDevice.h'
    dk_hdr.parent.mkdir(parents=True, exist_ok=True)
    dk_hdr.write_text(
        '#ifndef _HIDDRIVERKIT_IOHIDDEVICE_H\n'
        '#define _HIDDRIVERKIT_IOHIDDEVICE_H\n'
        '#define IOHIDDevice_Methods\n'
        '#define IOHIDDevice_KernelMethods\n'
        '#endif\n'
    )

hid_src = ROOT / 'drivers/ShengHidInput/NativeHidInput.cpp'
if not hid_src.is_file():
    hid_src = DEVICE / 'drivers/ShengHidInput/NativeHidInput.cpp'
# Stage minimal nuwa fixes (allow Home bit 0 + re-detect driver after submitReport error) without dirtying submodule.
hid_staged_dir = OUT / 'hid-staged'
hid_staged_dir.mkdir(parents=True, exist_ok=True)
hid_staged = hid_staged_dir / 'NativeHidInput.cpp'
hid_text = hid_src.read_text()
_hid_repls = [
    ('self->buttons=static_cast<uint8_t>(uintptr_t(mask)&0xe);',
     'self->buttons=static_cast<uint8_t>(uintptr_t(mask)&0xf);'),
    ('IOReturn result=buffer?self->submitReport(buffer):kIOReturnNoMemory;\n        OSSafeReleaseNULL(buffer);\n        native_hid_input_observed(6,result);',
     'IOReturn result=buffer?self->submitReport(buffer):kIOReturnNoMemory;\n        if(result!=kIOReturnSuccess)self->eventDriverFound=false;\n        OSSafeReleaseNULL(buffer);\n        native_hid_input_observed(6,result);'),
    ('IOReturn result=buffer?self->submitReport(buffer):kIOReturnNoMemory;\n        OSSafeReleaseNULL(buffer);\n        native_hid_input_observed(4,result);',
     'IOReturn result=buffer?self->submitReport(buffer):kIOReturnNoMemory;\n        if(result!=kIOReturnSuccess)self->eventDriverFound=false;\n        OSSafeReleaseNULL(buffer);\n        native_hid_input_observed(4,result);'),
]
for _old, _new in _hid_repls:
    if _old not in hid_text:
        raise SystemExit(f'NativeHidInput staging anchor missing: {_old[:60]!r}')
    hid_text = hid_text.replace(_old, _new, 1)
hid_staged.write_text(hid_text)
compile_cpp(hid_staged, OUT / 'NativeHidInput.o',
            extra=('-DNATIVE_HID_SOURCE_API=1',),
            includes=('-I', str(hid_inc), '-idirafter', str(mac_kernel_hdrs)))
dpu9_sources = []
ENABLE_NUWA_DPU9 = (KITS / 'NuwaDpu9Backend.cpp').is_file() and (ROOT / 'kits/Sm8550Platform/dpu/Sm8550Dpu9Catalog.h').is_file()
dpu9_objects = []
_batch_jobs = [
    (KITS / 'HidInputProbe.cpp', OUT / 'HidInputProbe.o', ()),
    (KITS / 'ButtonProbe.cpp', OUT / 'ButtonProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaFtm5Touch.cpp', OUT / 'NuwaFtm5Touch.o', ('-I', str(KITS), '-I', str(ROOT / 'drivers/QcomGeniSpi'))),
    (KITS / 'CpuFreqProbe.cpp', OUT / 'CpuFreqProbe.o', ('-I', str(KITS))),
    (KITS / 'ThermalProbe.cpp', OUT / 'ThermalProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaPanelProbe.cpp', OUT / 'NuwaPanelProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaHapticsProbe.cpp', OUT / 'NuwaHapticsProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaFlashProbe.cpp', OUT / 'NuwaFlashProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaCamSensorProbe.cpp', OUT / 'NuwaCamSensorProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaCameraProbe.cpp', OUT / 'NuwaCameraProbe.o', ('-I', str(KITS))),
    (KITS / 'NuwaCameraService.cpp', OUT / 'NuwaCameraService.o', ('-I', str(KITS))),
    (KITS / 'NuwaVblank.cpp', OUT / 'NuwaVblank.o', ('-I', str(KITS))),
]
if ENABLE_NUWA_DPU9:
    dpu9_extra = ('-I', str(ROOT / 'drivers/GopFramebuffer'), '-I', str(ROOT / 'kits/Sm8550Platform'))
    _batch_jobs.append((KITS / 'NuwaDpu9Backend.cpp', OUT / 'NuwaDpu9Backend.o', dpu9_extra))
    dpu9_objects = [OUT / 'NuwaDpu9Backend.o']
    dpu9_sources = [
        KITS / 'NuwaDpu9Backend.cpp',
        ROOT / 'drivers/GopFramebuffer/NativeDpuBackend.h',
        *sorted((ROOT / 'kits/Sm8550Platform/dpu').glob('*.h')),
    ]
vblank_sources = [KITS / 'NuwaVblank.cpp']
gpu_includes = tuple(
    x for d in (
        'kits/sheng',
        'drivers/Adreno740',
        'kits/ArmSmmu4K',
        'kits/AdrenoFirmware',
        'kits/AdrenoPM4',
        'kits/Sm8550Platform',
    ) for x in ('-I', str(ROOT / d))
)
_batch_jobs.append((KITS / 'GpuPowerProbe.cpp', OUT / 'GpuPowerProbe.o', gpu_includes))
import concurrent.futures as _cf
_max_workers = max(1, min(len(_batch_jobs), int(os.environ.get('JOBS', str(os.cpu_count() or 8)))))
with _cf.ThreadPoolExecutor(max_workers=_max_workers) as _pool:
    _futs = [_pool.submit(compile_cpp, s, d, e) for s, d, e in _batch_jobs]
    for _f in _futs:
        _f.result()
camera_late = OUT / 'NuwaCameraService.late.o'
_late_transform_macho(OUT / 'NuwaCameraService.o', camera_late, '__GLOBAL__sub_I_NuwaCameraService.cpp')


def compile_c(src, dst, recipe='osfmk/DEVELOPMENT/startup.o.json', extra=()):
    """A C board core with the flags of one kernel C file (osfmk for the cores, bsd for the VFS readers)."""
    rc = json.loads((ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837' / recipe).read_text().strip().rstrip(','))
    cmd, args, i = [], rc['arguments'], 0
    while i < len(args):
        value = args[i]
        if value == rc['file']:
            cmd.append(str(src))
        elif value in ('-o', '-MF', '-MT', '-MJ'):
            if value == '-o':
                cmd += ['-o', str(dst)]
            i += 1
        elif value == '-Xclang' and args[i + 1].startswith('-W'):
            i += 1
        elif value == '-D' and i + 1 < len(args) and args[i + 1].startswith('XNU_BOOT_PROGRESS='):
            i += 1
        elif not value.startswith(('-W', '-DXNU_BOOT_PROGRESS=')):
            cmd.append(value)
        i += 1
    cmd += ['-Wall', '-Wextra', '-Werror', '-Wno-unknown-warning-option', '-mgeneral-regs-only',
            '-I', str(ROOT / '.cache/xnu-work/osfmk'), '-I', str(KITS),
            '-I', str(ROOT / 'kits/Sm8550Platform/bus'),
            '-I', str(ROOT / 'kits/Sm8550Platform/ipc'),
            '-I', str(ROOT / 'kits/Sm8550Platform/trustzone'),
            *extra]
    run(_with_ccache(cmd), cwd=rc['directory'])


# The audio DSP and the battery manager on it: the sources the sheng port runs. AdspProbe boots the DSP
# (PAS authentication, QMP load_state, RPMh rails) and serves GLINK; ShengBattery publishes the
# IOPMPowerSource from the battery manager's properties; ShengBattmgr codes the messages and
# ShengChargeAuth the charger handshake. BatteryProbe starts the battery when the DSP runs (adsp=2).
PLAT_BUS = ROOT / 'kits/Sm8550Platform/bus'
PLAT_IPC = ROOT / 'kits/Sm8550Platform/ipc'
PLAT_TZ = ROOT / 'kits/Sm8550Platform/trustzone'
adsp_cpp = ('AdspProbe', 'BatteryProbe', 'ShengBattery')
adsp_c_local = ('AdspFirmware', 'FatVolume', 'ShengQrtr', 'ShengBattmgr', 'ShengChargeAuth', 'NuwaUcsi')
adsp_c_ipc = ('QcomMdt', 'QcomQrtr', 'QcomSmem', 'QcomSmp2p', 'QcomGlink', 'QcomQmp', 'QcomRpmh')
adsp_c = adsp_c_local + adsp_c_ipc
for stem in adsp_cpp:
    compile_cpp(KITS / (stem + '.cpp'), OUT / (stem + '.o'))
for stem in adsp_c_local:
    compile_c(KITS / (stem + '.c'), OUT / (stem + '.o'),
              'bsd/DEVELOPMENT/kern_exec.o.json' if stem == 'AdspFirmware' else 'osfmk/DEVELOPMENT/startup.o.json')
for stem in adsp_c_ipc:
    compile_c(PLAT_IPC / (stem + '.c'), OUT / (stem + '.o'), 'osfmk/DEVELOPMENT/startup.o.json')
adsp_objects = [OUT / (stem + '.o') for stem in adsp_cpp + adsp_c]
SENS = KITS / 'sensors'
sens_c = ('NuwaExt4Ro', 'NuwaPersistOverlay', 'SensorsPb', 'SensorsSsc', 'SensorsFixed', 'SensorsOrient')
for stem in sens_c:
    compile_c(SENS / (stem + '.c'), OUT / (stem + '.o'), 'osfmk/DEVELOPMENT/startup.o.json', ('-I', str(SENS)))
    adsp_objects.append(OUT / (stem + '.o'))
compile_cpp(SENS / 'NuwaSensorProbe.cpp', OUT / 'NuwaSensorProbe.o', ('-I', str(KITS), '-I', str(SENS)))
adsp_objects.append(OUT / 'NuwaSensorProbe.o')
BB = KITS / 'baseband'
bb_c = ('NuwaBasebandGate', 'NuwaModemQrtr', 'NuwaModemRmtfs', 'NuwaModemTftp')
for stem in bb_c:
    compile_c(BB / (stem + '.c'), OUT / (stem + '.o'), 'osfmk/DEVELOPMENT/startup.o.json',
              ('-I', str(KITS), '-I', str(BB)))
    adsp_objects.append(OUT / (stem + '.o'))
compile_cpp(BB / 'NuwaBasebandProbe.cpp', OUT / 'NuwaBasebandProbe.o',
            ('-I', str(KITS), '-I', str(BB), '-I', str(PLAT_IPC), '-I', str(PLAT_TZ)))
adsp_objects.append(OUT / 'NuwaBasebandProbe.o')
# ShengBattery's class is registered by BatteryProbe once the classes this file defines can be loaded:
# the initializer leaves __mod_init_func and is called by name (as the sheng build does).
battery_late = OUT / 'ShengBattery.late.o'
_late_transform_macho(OUT / 'ShengBattery.o', battery_late, '__GLOBAL__sub_I_ShengBattery.cpp')
adsp_objects[adsp_cpp.index('ShengBattery')] = battery_late

WIFI = Path(os.environ.get('ATH12K_WIFI_DIR') or DEVICE / 'drivers/Ath12kWifi')
require((WIFI / 'include/nw_abi.h').exists(), 'Ath12kWifi module directory')
hw_objects = []
def compile_cpp_asm(src, dst, extra=()):
    """Compile a kernel C++ source to assembly (-S) for post-processing."""
    cmd, args, i = [], r['arguments'], 0
    while i < len(args):
        value = args[i]
        if value == r['file']:
            cmd.append(str(src))
        elif value == '-c':
            cmd.append('-S')
        elif value == '-o':
            cmd += ['-o', str(dst)]
            i += 1
        elif value in ('-MF', '-MT', '-MJ'):
            i += 1
        elif value == '-Xclang' and args[i + 1].startswith('-W'):
            i += 1
        elif not value.startswith('-W'):
            cmd.append(value)
        i += 1
    cmd += ['-Os', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-unnecessary-virtual-specifier', '-Wno-c99-designator',
            '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion', '-I', str(ROOT / '.cache/xnu-work/osfmk'), *extra]
    run(_with_ccache(cmd), cwd=r['directory'])


IOA2 = ROOT / 'drivers/NativeIOA2Audio'
USE_NATIVE_IOA2_AUDIO = (BUILD == '22G100') and (IOA2 / 'include/NativeIOA2Audio.h').is_file()
audio_extra = ('-I', str(KITS), '-DNUWA_AUDIO_CS35L41=1') + (('-DSHENG_NATIVE_IOA2_AUDIO=1', '-I', str(IOA2 / 'include')) if USE_NATIVE_IOA2_AUDIO else ())
for stem, extra in (
    ('BacklightProbe', ('-I', str(KITS))),
    ('ShengSleep', ('-I', str(KITS))),
    ('power/NuwaRtcPersist', ('-I', str(KITS), '-I', str(KITS / 'power'))),
    ('WifiProbe', ('-I', str(KITS), '-I', str(WIFI / 'include'))),
    ('AudioProbe', audio_extra),
):
    obj = OUT / (Path(stem).name + '.o')
    compile_cpp(KITS / (stem + '.cpp'), obj, extra)
    hw_objects.append(obj)
for stem, extra in (
    ('AppleARMBacklight', ('-I', str(KITS))),
    ('ThermalLevel', ('-I', str(KITS))),
    ('WifiNet', ('-I', str(KITS), '-I', str(WIFI / 'include'))),
    ('ShengAudioService', ('-I', str(KITS))),
):
    compile_cpp(KITS / (stem + '.cpp'), OUT / (stem + '.o'), extra)
    late_obj = OUT / (stem + '.late.o')
    _late_transform_macho(OUT / (stem + '.o'), late_obj, f'__GLOBAL__sub_I_{stem}.cpp')
    hw_objects.append(late_obj)
for stem in ('GeniI2c', 'ShengGpr', 'ShengAudioReach', 'NuwaCs35l41', 'NuwaCs35Halo'):
    compile_c(KITS / (stem + '.c'), OUT / (stem + '.o'))
    hw_objects.append(OUT / (stem + '.o'))
HALO_OUT = OUT / 'nuwa-stock-audio'
halo_fw_dir = Path(os.environ.get('NUWA_STOCK_AUDIO_DIR') or (ROOT / '.cache/nuwa-stock-audio'))
halo_info = run(['python3', ROOT / 'scripts/prepare-nuwa-stock-audio.py',
                 '--fw-dir', halo_fw_dir, '--out', HALO_OUT], text=True)
print('Halo DSP:', halo_info.strip())
halo_meta = json.loads(halo_info)
if os.environ.get('NUWA_STOCK_AUDIO_DIR') and not halo_meta.get('available'):
    raise SystemExit(f'Halo DSP firmware requested via NUWA_STOCK_AUDIO_DIR={halo_fw_dir} but not available!')
compile_c(HALO_OUT / 'NuwaStockAudioData.c', HALO_OUT / 'NuwaStockAudioData.o', extra=('-I', str(KITS)))
hw_objects.append(HALO_OUT / 'NuwaStockAudioData.o')
SNS_OUT = OUT / 'nuwa-stock-sensors'
sns_cfg_dir = Path(os.environ.get('NUWA_STOCK_SENSORS_DIR') or (ROOT / '.cache/nuwa-stock-sensors/odm_extracted/config'))
sns_info = run(['python3', ROOT / 'scripts/prepare-nuwa-stock-sensors.py',
                '--cfg-dir', sns_cfg_dir, '--out', SNS_OUT / 'NuwaStockSensorsData.c'], text=True)
print('ODM sensors:', sns_info.strip())
compile_c(SNS_OUT / 'NuwaStockSensorsData.c', SNS_OUT / 'NuwaStockSensorsData.o', extra=('-I', str(KITS / 'sensors')))
hw_objects.append(SNS_OUT / 'NuwaStockSensorsData.o')
compile_c(KITS / 'sensors/SensorsPack.c', OUT / 'SensorsPack.o', extra=('-I', str(KITS / 'sensors')))
compile_c(KITS / 'sensors/SensorsRpc.c', OUT / 'SensorsRpc.o', extra=('-I', str(KITS / 'sensors')))
hw_objects.append(OUT / 'SensorsPack.o')
hw_objects.append(OUT / 'SensorsRpc.o')
compile_c(PLAT_BUS / 'MhiBoot.c', OUT / 'MhiBoot.o')
hw_objects.append(OUT / 'MhiBoot.o')
ioa2_sources = []
if USE_NATIVE_IOA2_AUDIO:
    IOA2_OUT = OUT / 'native-ioa2-audio'
    IOA2_OUT.mkdir(parents=True, exist_ok=True)
    compile_c(IOA2 / 'src/NativeIOA2Core.c', IOA2_OUT / 'NativeIOA2Core.o', extra=('-Oz', '-I', str(IOA2 / 'include')))
    compile_cpp_asm(IOA2 / 'src/NativeIOA2Audio.cpp', IOA2_OUT / 'NativeIOA2Audio.raw.s', ('-Oz', '-I', str(IOA2 / 'include')))
    patch_cmd = ['python3', IOA2 / 'scripts/patch_ioa2_asm.py',
                 '--in', IOA2_OUT / 'NativeIOA2Audio.raw.s', '--out', IOA2_OUT / 'NativeIOA2Audio.s']
    if BUILD == '22G100':
        patch_cmd += ['--vtable-va', '0xfffffff007d76890']
    kc_env = os.environ.get('UNIXNU_KERNELCACHE_DECOMPRESSED')
    if kc_env and Path(kc_env).is_file():
        patch_cmd += ['--kernelcache', Path(kc_env)]
    run(patch_cmd)
    run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', IOA2_OUT / 'NativeIOA2Audio.s', '-o', IOA2_OUT / 'NativeIOA2Audio.late.o'])
    ioa2_bindings = KITS / 'abi/ios18-22G100/IOAudio2Bindings.S'
    run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', ioa2_bindings, '-o', IOA2_OUT / 'IOAudio2Bindings.o'])
    hw_objects += [IOA2_OUT / 'NativeIOA2Core.o', IOA2_OUT / 'NativeIOA2Audio.late.o', IOA2_OUT / 'IOAudio2Bindings.o']
    ioa2_sources = [IOA2 / 'include/NativeIOA2Audio.h', IOA2 / 'src/NativeIOA2Core.c',
                    IOA2 / 'src/NativeIOA2Audio.cpp', IOA2 / 'scripts/patch_ioa2_asm.py',
                    ioa2_bindings]
    print(f'Audio: pure-kernel NativeIOA2Audio bound for {BUILD}')
wifi_objects = [
    Path(line.split(' ', 1)[1])
    for line in run(['python3', ROOT / 'scripts/build-ath12k-wifi.py', WIFI, OUT / 'ath12k-wifi'], text=True).splitlines()
    if line.startswith('OBJ ')
]
hw_objects += wifi_objects

# QcaBluetooth is an embedded component in the assembled 22G100 tree.
# USB builds the shared clock/lock provider, storage builds BluetoothFirmware.c.
bt_sources = []
video_objects = []
video_sources = []
stub_flags = ('-DXNU_BOOT_PROGRESS=1',) if os.environ.get('XNU_BOOT_PROGRESS') == '1' else ()
if BUILD == '22G100':
    stub_flags = ('-DNUWA_IOS18_STAGE1=1', *stub_flags)
ENABLE_QCA_BT = (BUILD == '22G100') and (ROOT / 'drivers/QcaBluetooth/include/qbt.h').is_file()
if ENABLE_QCA_BT:
    qca = ROOT / 'drivers/QcaBluetooth'
    soc = ROOT / 'kits/Sm8550Platform'
    bt_out = OUT / 'qca-bluetooth'
    builder = ROOT / 'scripts/build-qca-bluetooth.py'
    require((qca / 'include/qbt.h').is_file(), 'missing resolved QcaBluetooth component')
    # Linux sources may need fetching on the first build. Preserve diagnostics in the archive log.
    subprocess.run([sys.executable, builder, qca, bt_out, '--tree', ROOT, '--external-gcc'],
                   check=True, timeout=600)
    report = json.loads((bt_out / 'report.json').read_text())
    required = {'qbt_core.o', 'qbt_linux.o', 'qbt_geni.o', 'qbt_transport.o', 'btqca.o',
                'Sm8550GeniUart.o', 'Sm8550QupDma.o'}
    require(report['built'] and set(report['objects']) == required, 'incomplete Bluetooth controller object set')
    for name, digest in report['objects'].items():
        require(sha(bt_out / name) == digest, f'Bluetooth object mismatch: {name}')
        hw_objects.append(bt_out / name)
    compile_cpp(KITS / 'BluetoothProbe.cpp', OUT / 'BluetoothProbe.o',
                ('-I', str(KITS), '-I', str(qca / 'include'), '-I', str(soc)))
    hw_objects.append(OUT / 'BluetoothProbe.o')
    stub_flags = ('-DNUWA_QCA_BLUETOOTH=1', *stub_flags)
    bt_sources = [builder, qca / 'tools/source-lock.json', qca / 'tools/prepare-linux.py',
                  KITS / 'BluetoothProbe.cpp', KITS / 'NuwaBtLifecyclePolicy.h', KITS / 'BluetoothFirmware.h', KITS / 'BluetoothHciTrace.h',
                  KITS / 'SmmuBypass.h',
                  soc / 'Sm8550GeniUart.h', soc / 'Sm8550QupDma.h']
    bt_sources += [Path(path) for path in report['source']]
    for directory in ('include', 'src', 'shim', 'out/linux'):
        bt_sources += sorted((qca / directory).rglob('*.h'))

hw_objects.append(OUT / 'NuwaVblank.o')
stub_flags = ('-DNUWA_VBLANK=1', '-DNUWA_BASEBAND=1', *stub_flags)
if BUILD == '22G100' and (ROOT / 'scripts/build-qcom-iris.py').is_file():
    stub_flags = ('-DNUWA_VIDEO=1', '-DNUWA_CAMERA=1', *stub_flags)
    # Video: SM8550 iris VPU (QcomIris), its clock/SMMU helpers, and VideoToolbox paravirtualized codecs.
    # Firmware vpu30_4v.mbn comes from the Data addon (firmware_tools = scripts/stage-video-firmware.py).
    iris = DEVICE / 'drivers/QcomIris'
    iris_out = OUT / 'qcom-iris'
    video_objects = [Path(line.split(' ', 1)[1]) for line in run([sys.executable, ROOT / 'scripts/build-qcom-iris.py',
        iris, iris_out, '--tree', ROOT], text=True, timeout=3600).splitlines() if line.startswith('OBJ ')]
    plat = ROOT / 'kits/Sm8550Platform'
    for stem in ('Sm8550VideoCc', 'Sm8550AppsSmmu'):
        compile_c(plat / (stem + '.c'), OUT / (stem + '.o'), extra=('-I', str(plat), '-I', str(ROOT / 'kits/ArmSmmu4K'), '-Os'))
        video_objects.append(OUT / (stem + '.o'))
    iris_flags = ('-Os', '-I', str(KITS), '-I', str(iris / 'include'), '-I', str(iris / 'kernel'),
                  '-I', str(iris / 'shim'), '-I', str(iris / 'deps/linux/drivers/media/platform/qcom/iris'),
                  '-I', str(plat), '-I', str(ROOT / 'kits/ArmSmmu4K'))
    for src in (KITS / 'VideoProbe.cpp', KITS / 'VideoToolboxProbe.cpp', iris / 'kernel/IrisMedia.cpp',
                iris / 'kernel/VtHost.cpp', iris / 'kernel/VtParavirt.cpp'):
        compile_cpp(src, OUT / (src.stem + '.o'), iris_flags)
    vp_late = OUT / 'VtParavirt.late.o'
    _late_transform_macho(OUT / 'VtParavirt.o', vp_late, '__GLOBAL__sub_I_VtParavirt.cpp')
    video_objects += [OUT / 'VideoProbe.o', OUT / 'VideoToolboxProbe.o', OUT / 'IrisMedia.o', OUT / 'VtHost.o', vp_late]
    video_sources = [ROOT / 'scripts/build-qcom-iris.py', iris / 'tools/source-lock.json',
                     KITS / 'VideoProbe.cpp', KITS / 'VideoToolboxProbe.cpp',
                     iris / 'kernel/IrisMedia.cpp', iris / 'kernel/VtHost.cpp', iris / 'kernel/VtParavirt.cpp',
                     plat / 'Sm8550VideoCc.c', plat / 'Sm8550AppsSmmu.c']
    for directory in ('include', 'kernel', 'shim', 'src'):
        video_sources += sorted((iris / directory).glob('*.h'))

    # Camera Phase 1 (iOS 18.6.2 22G100 / D64AP): AppleH13CamIn IOKit service already compiled & late-transformed above.
    video_sources += [KITS / 'NuwaCameraProbe.cpp', KITS / 'NuwaCameraService.cpp',
                      ROOT / 'scripts/build-camera-hal.py', ROOT / 'scripts/sanitize-camera-d64.py',
                      DEVICE / 'camera/NuwaIspCapture.m', DEVICE / 'camera/NuwaCameraFill.h',
                      DEVICE / 'camera/vcp_hevc.cfg']
elif BUILD == '22G100':
    stub_flags = ('-DNUWA_VIDEO=1', *stub_flags)
    # Video: SM8550 iris VPU30 (QcomIris), clock/SMMU helpers, and VideoToolbox paravirtualized codecs.
    # Note: QcomMdt.c and QcomRpmh.c are already compiled in adsp_objects.
    iris = KITS / 'video/QcomIris'
    iris_dep = iris / 'deps/linux/drivers/media/platform/qcom/iris'
    iris_out = OUT / 'qcom-iris'
    iris_out.mkdir(parents=True, exist_ok=True)
    plat = ROOT / 'kits/Sm8550Platform'
    iris_c_sources = sorted((iris / 'src').glob('*.c')) + [iris_dep / 'iris_vpu_buffer.c']
    iris_c_extra = ('-Os', '-I', str(iris / 'include'), '-I', str(iris / 'src'), '-I', str(iris / 'shim'),
                    '-I', str(iris_dep), '-I', str(ROOT / 'kits/ArmSmmu4K'))
    for src in iris_c_sources:
        obj = iris_out / (src.stem + '.o')
        compile_c(src, obj, extra=iris_c_extra)
        video_objects.append(obj)
    for stem in ('Sm8550VideoCc', 'Sm8550AppsSmmu'):
        compile_c(plat / (stem + '.c'), OUT / (stem + '.o'),
                  extra=('-I', str(plat), '-I', str(ROOT / 'kits/ArmSmmu4K'), '-Os'))
        video_objects.append(OUT / (stem + '.o'))
    iris_cpp_flags = ('-Os', '-I', str(KITS), '-I', str(KITS / 'video'), '-I', str(iris / 'include'),
                      '-I', str(iris / 'kernel'), '-I', str(iris / 'shim'), '-I', str(iris_dep),
                      '-I', str(plat), '-I', str(ROOT / 'kits/ArmSmmu4K'))
    for src in (KITS / 'video/NuwaVideoProbe.cpp', KITS / 'video/NuwaVideoToolboxProbe.cpp',
                iris / 'kernel/IrisMedia.cpp', iris / 'kernel/VtHost.cpp', iris / 'kernel/VtParavirt.cpp'):
        compile_cpp(src, OUT / (src.stem + '.o'), iris_cpp_flags)
    vp_late = OUT / 'VtParavirt.late.o'
    _late_transform_macho(OUT / 'VtParavirt.o', vp_late, '__GLOBAL__sub_I_VtParavirt.cpp')
    video_objects += [OUT / 'NuwaVideoProbe.o', OUT / 'NuwaVideoToolboxProbe.o',
                      OUT / 'IrisMedia.o', OUT / 'VtHost.o', vp_late]
    video_sources = [
        KITS / 'video/NuwaVideoProbe.cpp',
        KITS / 'video/NuwaVideoToolboxProbe.cpp',
        PLAT_BUS / 'AppsSmmuLock.h',
        PLAT_IPC / 'QcomMdt.h',
        PLAT_IPC / 'QcomRpmh.h',
        PLAT_TZ / 'QcomScm.h',
        KITS / 'adsp/NuwaModemFat.h',
        iris / 'tools/source-lock.json',
        iris / 'kernel/IrisMedia.cpp',
        iris / 'kernel/VtHost.cpp',
        iris / 'kernel/VtParavirt.cpp',
        plat / 'Sm8550VideoCc.c',
        plat / 'Sm8550AppsSmmu.c',
        *iris_c_sources,
        *sorted(iris_dep.glob('*.h')),
    ]
    for directory in ('include', 'kernel', 'shim', 'src'):
        video_sources += sorted((iris / directory).glob('*.h'))

aes_objects = []
aes_sources = []
if BUILD == '22G100':
    stub_flags = ('-DNUWA_SOFTWARE_AES=1', *stub_flags)
    aes_abi_path = ROOT / f'scripts/software-aes-{BUILD}.json'
    aes_abi = json.loads(aes_abi_path.read_text())
    aes_slide = int(aes_abi.get('collection_slide', '0'), 16)
    aes_slots = [(int(t, 16), int(d, 16)) for t, d in aes_abi['slots']]
    aes_src_dir = ROOT / 'drivers/SoftwareAES'
    if not (aes_src_dir / 'NativeAES.cpp').is_file():
        aes_src_dir = DEVICE / 'drivers/SoftwareAES'
    aes_out = OUT / 'software-aes'
    aes_out.mkdir(parents=True, exist_ok=True)
    aes_flags = ('-DNATIVE_AES_DARWIN26=1', '-mgeneral-regs-only', '-I', str(aes_src_dir),
                 '-I', str(ROOT / '.cache/xnu-work/osfmk'))
    compile_cpp(aes_src_dir / 'NativeAES.cpp', aes_out / 'NativeAES.o', aes_flags)
    aes_raw = (aes_out / 'NativeAES.o').read_bytes()
    aes_found = object_symbols(aes_raw)
    aes_entries = object_vtable(aes_raw, aes_found, '__ZTV9NativeAES', len(aes_slots))
    require(all(aes_entries), f'__ZTV9NativeAES: expected {len(aes_slots)} entries')
    for i, (name, word) in enumerate(aes_entries):
        require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == aes_slots[i][1],
                f'__ZTV9NativeAES slot {i} ({name}) signed with original diversity {aes_slots[i][1]:#x}')
    aes_bindings = {n: int(v, 16) + aes_slide for n, v in aes_abi['bindings'].items()}
    AES_DATA = {
        '__ZN16IOAESAccelerator10_aes_devswE', '__ZN16IOAESAccelerator10_aes_majorE',
        '__ZN16IOAESAccelerator10gMetaClassE', '__ZN16IOAESAccelerator10superClassE',
        '__ZN16IOAESAccelerator9metaClassE', '__ZN16IOAESAccelerator13_aes_devArrayE',
        '__ZN16IOAESAccelerator8_devLockE', '__ZTV16IOAESAccelerator',
        '__ZN19IOCryptoAccelerator10gMetaClassE', '__ZN19IOCryptoAccelerator10superClassE',
        '__ZN19IOCryptoAccelerator9metaClassE',
    }
    aes_text, aes_addresses = '.text\n.p2align 2\n', ''
    for name, va in sorted(aes_bindings.items()):
        if name in AES_DATA:
            aes_addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
        else:
            aes_addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
            aes_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
    (aes_out / 'aes-bindings.S').write_text(aes_text)
    (aes_out / 'aes-addresses.S').write_text(aes_addresses)
    for stem in ('aes-bindings', 'aes-addresses'):
        run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c',
             aes_out / f'{stem}.S', '-o', aes_out / f'{stem}.o'])
    aes_late = aes_out / 'NativeAES.late.o'
    _late_transform_macho(aes_out / 'NativeAES.o', aes_late, '__GLOBAL__sub_I_NativeAES.cpp')
    compile_cpp(KITS / 'SoftwareAesProbe.cpp', aes_out / 'SoftwareAesProbe.o', ('-I', str(KITS)))
    aes_objects = [aes_late, aes_out / 'aes-bindings.o', aes_out / 'aes-addresses.o', aes_out / 'SoftwareAesProbe.o']
    aes_sources = [aes_abi_path, aes_src_dir / 'NativeAES.cpp', aes_src_dir / 'OriginalAESABI.h',
                   KITS / 'SoftwareAesProbe.cpp']

if ENABLE_NUWA_DPU9:
    stub_flags = ('-DNUWA_DPU9=1', *stub_flags)
compile_cpp(KITS / 'NuwaStage1Stubs.cpp', OUT / 'NuwaStage1Stubs.o', stub_flags)

hid_abi = json.loads(abi_fixture('hid-device').read_text())
hid_slots = [(int(t, 16), int(d, 16)) for t, d in hid_abi['slots']]
hid_pure = {i for i, (t, _) in enumerate(hid_slots) if t == PURE_TARGET}
hid_raw = (OUT / 'NativeHidInput.o').read_bytes()
hid_found = object_symbols(hid_raw)
hid_bindings = {n: int(v, 16) + slide for n, v in hid_abi['bindings'].items()}
# Wave 1 #30: compile NuwaSensorHid.cpp before generating hid-bindings.S so any
# additional IOHIDDevice vtable slots (e.g. start/stop) also get verified trampolines.
hid_event_path = abi_fixture('hid-event')
hid_event = json.loads(hid_event_path.read_text()) if hid_event_path.is_file() else None
HID_EVENT_HEADER = OUT / 'NuwaSensorEventAbi.h'
hid_event_objects = []
if hid_event:
    require(hid_event.get('kernelcache_sha256') == hid_abi.get('kernelcache_sha256'),
            'hid-event kernelcache pin matches hid-device')
    ev_slide = int(hid_event.get('collection_slide', '0x0'), 16)
    ev_driver_slots = [(int(t, 16) + ev_slide, int(d, 16)) for t, d in hid_event['driver_slots']]
    ev_slot_count = int(hid_event['driver_slot_count'])
    require(ev_slot_count == len(ev_driver_slots) == 220, 'hid-event driver slots')
    require(all(d <= 0xffff for _, d in ev_driver_slots), 'hid-event slot diversity is 16-bit')
    ev_methods = {k: int(v) for k, v in hid_event['driver_methods'].items()}
    require(ev_methods == {'setProperties': 44, 'dispatchEvent': 198, 'copyEvent': 201},
            'hid-event driver method slots')
    ev_bindings = {n: int(v, 16) + ev_slide for n, v in hid_event['bindings'].items()}
    for slot, name in ((44, '_nuwa_hid_driver_set_properties'), (198, '_nuwa_hid_driver_dispatch_event'),
                       (201, '_nuwa_hid_driver_copy_event')):
        require(ev_bindings.get(name) == ev_driver_slots[slot][0],
                f'hid-event {name} matches driver slot {slot}')
    tgt_rows = ',\n'.join(f'    {t:#x}ULL' for t, _ in ev_driver_slots)
    div_rows = ',\n'.join(f'    {d:#x}u' for _, d in ev_driver_slots)
    HID_EVENT_HEADER.write_text(
        '// SPDX-License-Identifier: BSD-2-Clause-Patent\n#pragma once\n#include <stdint.h>\n'
        '#define NUWA_HID_EVENT_ABI 1\n'
        f'static constexpr unsigned kNuwaDriverSlotCount = {ev_slot_count}u;\n'
        f'static constexpr unsigned kNuwaDriverSetPropertiesSlot = {ev_methods["setProperties"]}u;\n'
        f'static constexpr unsigned kNuwaDriverDispatchSlot = {ev_methods["dispatchEvent"]}u;\n'
        f'static constexpr unsigned kNuwaDriverCopyEventSlot = {ev_methods["copyEvent"]}u;\n'
        f'static constexpr uintptr_t kNuwaOriginalHidDriverVtable = {int(hid_event["driver_vtable"], 16) + ev_slide:#x}ULL;\n'
        'static constexpr uintptr_t kNuwaDriverSlotTargets[kNuwaDriverSlotCount] = {\n' + tgt_rows + '\n};\n'
        'static constexpr uint16_t kNuwaDriverSlotDiversities[kNuwaDriverSlotCount] = {\n' + div_rows + '\n};\n'
    )
    ev_text, ev_addresses = '.text\n.p2align 2\n', ''
    for name, va in sorted(ev_bindings.items()):
        ev_addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
        ev_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
    (OUT / 'hid-event-bindings.S').write_text(ev_text)
    (OUT / 'hid-event-addresses.S').write_text(ev_addresses)
    for stem in ('hid-event-bindings', 'hid-event-addresses'):
        run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', OUT / f'{stem}.S', '-o', OUT / f'{stem}.o'])
    hid_event_objects = [OUT / 'hid-event-bindings.o', OUT / 'hid-event-addresses.o']
else:
    HID_EVENT_HEADER.write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\n#pragma once\n#define NUWA_HID_EVENT_ABI 0\n')
compile_c(KITS / 'sensors/NuwaSensorsHid.c', OUT / 'NuwaSensorsHid.o', extra=('-I', str(KITS / 'sensors')))
compile_cpp(KITS / 'sensors/NuwaSensorHid.cpp', OUT / 'NuwaSensorHid.o',
            extra=('-DNATIVE_HID_SOURCE_API=1', '-I', str(OUT), '-I', str(KITS / 'sensors')),
            includes=('-I', str(hid_inc), '-idirafter', str(mac_kernel_hdrs)))
sns_hid_raw = (OUT / 'NuwaSensorHid.o').read_bytes()
sns_hid_found = object_symbols(sns_hid_raw)
hid_objs = [(hid_raw, hid_found), (sns_hid_raw, sns_hid_found)]
by_diversity = {}
for i, (_, d) in enumerate(hid_slots):
    by_diversity.setdefault(d, []).append(i)
slot_of = {}
for obj_raw, obj_found in hid_objs:
    for vt_name in [n for n, _, k in obj_found if n.startswith('__ZTV') and k != 1 and '9MetaClassE' not in n]:
        for i, entry in enumerate(object_vtable(obj_raw, obj_found, vt_name, len(hid_slots))):
            if entry and '11IOHIDDevice' in entry[0]:
                require(slot_of.setdefault(entry[0], i) == i, f'{entry[0]}: consistent slot')
all_hid_undef = {n for _, obj_found in hid_objs for n, _, k in obj_found if k == 1 and '11IOHIDDevice' in n}
for name in sorted(all_hid_undef - set(hid_bindings)):
    if name in slot_of:
        slot = slot_of[name]
    else:
        matches = by_diversity.get(discriminator(name[1:]), [])
        require(len(matches) == 1, f'{name}: unique IOHIDDevice slot for discriminator')
        slot = matches[0]
    require(slot not in hid_pure, f'{name}: concrete original slot')
    hid_bindings[name] = hid_slots[slot][0] + slide
for obj_raw, obj_found in hid_objs:
    for vt_name in [n for n, _, k in obj_found if n.startswith('__ZTV') and k != 1 and '9MetaClassE' not in n]:
        entries = object_vtable(obj_raw, obj_found, vt_name, len(hid_slots))
        require(all(entries), f'{vt_name}: complete IOHIDDevice vtable')
        for i, (name, word) in enumerate(entries):
            require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == hid_slots[i][1],
                    f'{vt_name} slot {i} ({name}) diversity mismatch')
            if '11IOHIDDevice' in name:
                require(hid_bindings.get(name) == hid_slots[i][0] + slide, f'{vt_name} slot {i} binding mismatch')

HID_DATA = {'__ZN11IOHIDDevice10gMetaClassE', '__ZTV11IOHIDDevice'}
hid_text, hid_addresses = '.text\n.p2align 2\n', ''
for name, va in sorted(hid_bindings.items()):
    if name in HID_DATA:
        hid_addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
    else:
        hid_addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
        hid_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
(OUT / 'hid-bindings.S').write_text(hid_text)
(OUT / 'hid-addresses.S').write_text(hid_addresses)
for stem in ('hid-bindings', 'hid-addresses'):
    run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', OUT / f'{stem}.S', '-o', OUT / f'{stem}.o'])
hid_late = OUT / 'NativeHidInput.late.o'
_late_transform_macho(OUT / 'NativeHidInput.o', hid_late, '__GLOBAL__sub_I_NativeHidInput.cpp')

nuwa_sensor_hid_late = OUT / 'NuwaSensorHid.late.o'
_late_transform_macho(OUT / 'NuwaSensorHid.o', nuwa_sensor_hid_late, '__GLOBAL__sub_I_NuwaSensorHid.cpp')
sensor_hid_objects = [nuwa_sensor_hid_late, OUT / 'NuwaSensorsHid.o', *hid_event_objects]

# USB device & host mode: native SM8550 subclasses of AppleUSBXDCI & AppleUSBXHCI (USB 2.0 high-speed on nuwa).
compile_c(ROOT / 'kits/Sm8550Platform/Sm8550Gcc.c', OUT / 'Sm8550Gcc.o',
          extra=('-I', str(ROOT / 'kits/Sm8550Platform')))
usb_abi = json.loads(Path(__file__).resolve().with_name(f'usb-xdci-{BUILD}.json').read_text())
NUWA_APPLE_USB = (
    (BUILD != '22G100' or os.environ.get('NUWA_IOS18_ENABLE_USB') == '1')
    and usb_abi['kernelcache_sha256'] == abi['kernelcache_sha256']
)
if NUWA_APPLE_USB:
    xhci_abi_early = json.loads(Path(__file__).resolve().with_name(f'usb-xhci-{BUILD}.json').read_text())
if not NUWA_APPLE_USB:
    usb_objects = []
    print('NativeLegacyDisplay: Apple USB (QcomDwc3) deferred: usb-xdci fixture kernelcache does not match')
else:
    usb_kernel_text = (
        range(*(int(x, 16) for x in xhci_abi_early['kernel_text']))
        if 'kernel_text' in xhci_abi_early
        else range(0xfffffe000b000000, 1 << 64)
    )
    usb_slide = int(usb_abi['collection_slide'], 16)
    usb_slots = [(int(t, 16), int(d, 16)) for t, d in usb_abi['slots']]
    usb_methods = {int(k): v for k, v in usb_abi['methods'].items()}
    usb_pure_target = int(usb_abi['pure_virtual_target'], 16) if 'pure_virtual_target' in usb_abi else PURE_TARGET
    usb_pure = {i for i, (t, _) in enumerate(usb_slots) if t == usb_pure_target}
    usb_base_slots = usb_abi.get('base_slots', 168)
    usb_slot_by_div = {d: t for t, d in usb_slots[:usb_base_slots]}
    USB = DEVICE / 'drivers/QcomDwc3'
    require((USB / 'QcomDwc3.cpp').exists(), 'QcomDwc3 module directory')
    USB_OUT = OUT / 'qcom-dwc3'
    USB_OUT.mkdir(parents=True, exist_ok=True)
    usb_names = ({int(k): v for k, v in usb_abi['macros'].items()} if 'macros' in usb_abi else
                 {179: 'XDCI_KEEP_CONFIGURATIONS', 227: 'XDCI_DESIRED_POWER', 267: 'XDCI_TRANSPORT_ACTIVE', 268: 'XDCI_POWER_ON',
                  269: 'XDCI_POWER_OFF', 270: 'XDCI_PARAMETERS', 275: 'XDCI_CONTROLLER_RESET', 277: 'XDCI_PERIODIC_USAGE',
                  278: 'XDCI_PERIODIC_SET'})
    usb_header = '''// Generated from the reviewed AppleUSBXDCI fixture; opaque private storage only.
    #pragma once
    #include <IOKit/IOService.h>
    '''
    for off_key, macro_name in (('map', 'XDCI_OFF_MAP'), ('va', 'XDCI_OFF_VA'), ('periodic', 'XDCI_OFF_PERIODIC'), ('params', 'XDCI_OFF_PARAMS')):
        if off_key in usb_abi.get('private_offsets', {}):
            usb_header += f'#define {macro_name} {usb_abi["private_offsets"][off_key]}\n'
    for slot, macro in usb_names.items():
        usb_header += f'#define {macro} {usb_methods[slot]["name"]}\n'
    xdci_base_overrides = [
        (None, ' void free() override;'),
        (None, ' bool init(OSDictionary *properties=nullptr) override;'),
        (None, ' IOReturn setProperties(OSObject *) override;'),
        (0xa51b, ' bool willTerminate(IOService *,IOOptionBits) override;'),
        (None, ' bool start(IOService *) override;'),
        (None, ' void stop(IOService *) override;'),
        (0x5ec5, ' bool terminate(IOOptionBits options=0) override;'),
        (None, ' IOWorkLoop *getWorkLoop() const override;'),
        (None, ' IOReturn callPlatformFunction(const OSSymbol *,bool,void *,void *,void *,void *) override;'),
        (0x699e, ' IOReturn setPowerState(unsigned long,IOService *) override;'),
        (0x2b52, ' unsigned long maxCapabilityForDomainState(IOPMPowerFlags) override;'),
        (0xf40e, ' unsigned long initialPowerStateForDomainState(IOPMPowerFlags) override;'),
        (0x0f88, ' IOReturn powerStateWillChangeTo(IOPMPowerFlags,unsigned long,IOService *) override;'),
        (0x8700, ' IOReturn powerStateDidChangeTo(IOPMPowerFlags,unsigned long,IOService *) override;'),
    ]
    usb_header += f'''class AppleUSBXDCI : public IOService {{
     OSDeclareAbstractStructors(AppleUSBXDCI)
     unsigned char originalPrivate[{usb_abi['instance_size']}-sizeof(IOService)];
    public:
    '''
    for div, decl in xdci_base_overrides:
        if div is not None and usb_slot_by_div.get(div) in usb_kernel_text:
            continue
        usb_header += decl + '\n'
    for i in range(usb_abi.get('base_slots', 168), len(usb_slots)):
        m = usb_methods[i]
        suffix = '=0' if i in usb_pure else ''
        usb_header += f' virtual {m["returns"]} {m["name"]}({m["parameters"]}){suffix};\n'
    usb_header += f'}};\nstatic_assert(sizeof(AppleUSBXDCI)=={usb_abi["instance_size"]},"Original controller instance size");\n'
    (USB_OUT / 'OriginalUsbXdciABI.h').write_text(usb_header)

    xhci_abi = json.loads(Path(__file__).resolve().with_name(f'usb-xhci-{BUILD}.json').read_text())
    xhci_slide = int(xhci_abi['collection_slide'], 16)
    xhci_slots = [(int(t, 16), int(d, 16)) for t, d in xhci_abi['slots']]
    xhci_methods = {int(k): v for k, v in xhci_abi['methods'].items()}
    xhci_names = ({int(k): v for k, v in xhci_abi['macros'].items()} if 'macros' in xhci_abi else
                  {188: 'XHCI_DESIRED_POWER', 315: 'XHCI_READ64', 317: 'XHCI_WRITE64'})
    xhci_header = '''// Generated from the reviewed AppleUSBXHCI fixture; opaque private storage only.
    #pragma once
    #include <IOKit/IOService.h>
    '''
    for slot, macro in xhci_names.items():
        xhci_header += f'#define {macro} {xhci_methods[slot]["name"]}\n'
    xhci_header += f'''class AppleUSBXHCI : public IOService {{
     OSDeclareAbstractStructors(AppleUSBXHCI)
     unsigned char originalPrivate[{xhci_abi['instance_size']}-sizeof(IOService)];
    public:
     void free() override;
     bool init(OSDictionary *properties=nullptr) override;
     IOReturn setProperties(OSObject *) override;
     bool didTerminate(IOService *,IOOptionBits,bool *) override;
     void systemWillShutdown(IOOptionBits) override;
     void registerService(IOOptionBits options=0) override;
     bool start(IOService *) override;
     void stop(IOService *) override;
     bool open(IOService *,IOOptionBits options=0,void *arg=nullptr) override;
     void close(IOService *,IOOptionBits options=0) override;
     bool handleOpen(IOService *,IOOptionBits,void *) override;
     void handleClose(IOService *,IOOptionBits) override;
     bool handleIsOpen(const IOService *) const override;
     bool terminate(IOOptionBits options=0) override;
     bool matchPropertyTable(OSDictionary *,SInt32 *) override;
    '''
    xhci_attach_target = next((int(t, 16) for t, d in xhci_abi_early['slots'][:xhci_abi_early.get('base_slots', 168)] if int(d, 16) == 0x9be9), None)
    if xhci_attach_target not in usb_kernel_text:
        xhci_header += ' bool attach(IOService *) override;\n'
    xhci_header += ''' IOWorkLoop *getWorkLoop() const override;
     IOReturn message(UInt32,IOService *,void *arg=nullptr) override;
    '''
    xhci_msgclients_target = next((int(t, 16) for t, d in xhci_abi_early['slots'][:xhci_abi_early.get('base_slots', 168)] if int(d, 16) == 0x63c4), None)
    if xhci_msgclients_target not in usb_kernel_text:
        xhci_header += ' IOReturn messageClients(UInt32,void * =nullptr,vm_size_t=0) override;\n'
    xhci_header += ''' void PMstop() override;
     IOReturn setPowerState(unsigned long,IOService *) override;
     unsigned long maxCapabilityForDomainState(IOPMPowerFlags) override;
     unsigned long initialPowerStateForDomainState(IOPMPowerFlags) override;
     IOReturn powerStateWillChangeTo(IOPMPowerFlags,unsigned long,IOService *) override;
     IOReturn powerStateDidChangeTo(IOPMPowerFlags,unsigned long,IOService *) override;
    '''
    for i in range(xhci_abi.get('base_slots', 168), len(xhci_slots)):
        m = xhci_methods[i]
        xhci_header += f' virtual {m["returns"]} {m["name"]}({m["parameters"]});\n'
    xhci_header += f'}};\nstatic_assert(sizeof(AppleUSBXHCI)=={xhci_abi["instance_size"]},"Original controller instance size");\n'
    (USB_OUT / 'OriginalUsbXhciABI.h').write_text(xhci_header)

    usb_flags = ('-I', str(USB_OUT), '-I', str(USB), '-I', str(KITS), '-DNUWA_USB2_ONLY=1')
    dwc3_src = (USB / 'QcomDwc3.cpp').read_text()
    dwc3_target = '    uint32_t XDCI_DESIRED_POWER() override {return gDeviceStackAllowed ? AppleUSBXDCI::XDCI_DESIRED_POWER() : 0;}'
    if dwc3_target in dwc3_src and '#ifdef XDCI_DESIRED_POWER' not in dwc3_src:
        dwc3_src = dwc3_src.replace(dwc3_target, f'#ifdef XDCI_DESIRED_POWER\n{dwc3_target}\n#endif', 1)
    else:
        require('#ifdef XDCI_DESIRED_POWER' in dwc3_src, 'QcomDwc3.cpp XDCI_DESIRED_POWER guard anchor')
    dwc3_gen = USB_OUT / 'QcomDwc3.cpp'
    dwc3_gen.write_text(dwc3_src)
    compile_cpp(dwc3_gen, USB_OUT / 'QcomDwc3.o', usb_flags)
    compile_cpp(KITS / 'UsbProbe.cpp', USB_OUT / 'UsbProbe.o', usb_flags)
    usb_raw = (USB_OUT / 'QcomDwc3.o').read_bytes()
    usb_found = object_symbols(usb_raw)
    usb_bindings = {n: int(v, 16) + usb_slide for n, v in usb_abi['bindings'].items()}
    usb_vt = '__ZTV12QcomDwc3Xdci'
    usb_entries = object_vtable(usb_raw, usb_found, usb_vt, len(usb_slots))
    require(all(usb_entries), f'{usb_vt}: at least the {len(usb_slots)} AppleUSBXDCI entries')
    for i, (name, word) in enumerate(usb_entries):
        require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == usb_slots[i][1],
                f'{usb_vt} slot {i} ({name}) signed with the original diversity {usb_slots[i][1]:#x}')
        if '12AppleUSBXDCI' in name:
            require(i not in usb_pure, f'{usb_vt} slot {i} ({name}) implements an abstract original slot')
            require(usb_bindings.setdefault(name, usb_slots[i][0] + usb_slide) == usb_slots[i][0] + usb_slide, f'{name}: one original address')
        elif not name.startswith(('__ZN12QcomDwc3Xdci', '__ZNK12QcomDwc3Xdci')):
            require(i < usb_abi.get('base_slots', 168), f'{usb_vt} slot {i} ({name}) is inherited from IOService')
    usb_slot_by_diversity = {d: i for i, (_, d) in enumerate(usb_slots)}
    for name in sorted({n for n, _, k in usb_found if k == 1 and '12AppleUSBXDCI' in n} - set(usb_bindings)):
        slot = usb_slot_by_diversity.get(discriminator(name[1:]))
        require(slot is not None and slot not in usb_pure, f'{name}: an original concrete AppleUSBXDCI slot')
        usb_bindings[name] = usb_slots[slot][0] + usb_slide

    xhci_bindings = {n: int(v, 16) + xhci_slide for n, v in xhci_abi['bindings'].items()}
    xhci_vt = '__ZTV12QcomDwc3Xhci'
    xhci_entries = object_vtable(usb_raw, usb_found, xhci_vt, len(xhci_slots))
    require(all(xhci_entries), f'{xhci_vt}: at least the {len(xhci_slots)} AppleUSBXHCI entries')
    for i, (name, word) in enumerate(xhci_entries):
        require(word >> 63 and word >> 48 & 1 and word >> 49 & 3 == 0 and (word >> 32) & 0xffff == xhci_slots[i][1],
                f'{xhci_vt} slot {i} ({name}) signed with the original diversity {xhci_slots[i][1]:#x}')
        if '12AppleUSBXHCI' in name:
            require(xhci_bindings.setdefault(name, xhci_slots[i][0] + xhci_slide) == xhci_slots[i][0] + xhci_slide, f'{name}: one original address')
        elif not name.startswith(('__ZN12QcomDwc3Xhci', '__ZNK12QcomDwc3Xhci')):
            require(i < xhci_abi.get('base_slots', 168), f'{xhci_vt} slot {i} ({name}) is inherited from IOService')
    XHCI_BASE = xhci_abi.get('base_slots', 168)
    kernel_text = usb_kernel_text
    xdci_io = {i for i, (t, _) in enumerate(usb_slots[:usb_base_slots]) if t not in kernel_text and i not in (0, 1, 7)}
    for i in sorted(xdci_io):
        require('12AppleUSBXDCI' in usb_entries[i][0] or 'QcomDwc3Xdci' in usb_entries[i][0], f'{usb_vt} slot {i} ({usb_entries[i][0]}) reaches the original override')
    xhci_io = {i for i, (t, _) in enumerate(xhci_slots[:XHCI_BASE]) if t not in kernel_text and i not in (0, 1, 7)}
    for i in sorted(xhci_io):
        require('12AppleUSBXHCI' in xhci_entries[i][0] or 'QcomDwc3Xhci' in xhci_entries[i][0], f'{xhci_vt} slot {i} ({xhci_entries[i][0]}) reaches the original override')
    xhci_slot_by_diversity = {d: i for i, (_, d) in enumerate(xhci_slots)}
    for name in sorted({n for n, _, k in usb_found if k == 1 and '12AppleUSBXHCI' in n} - set(xhci_bindings)):
        slot = xhci_slot_by_diversity.get(discriminator(name[1:]))
        require(slot is not None, f'{name}: an original concrete AppleUSBXHCI slot')
        xhci_bindings[name] = xhci_slots[slot][0] + xhci_slide
    usb_bindings.update(xhci_bindings)
    USB_DATA = {'__ZN12AppleUSBXDCI10gMetaClassE', '__ZTV12AppleUSBXDCI', '__ZN12AppleUSBXHCI10gMetaClassE', '__ZTV12AppleUSBXHCI'}
    for name, va in sorted(usb_bindings.items()):
        if name not in USB_DATA:
            unslid = va - (xhci_slide if '12AppleUSBXHCI' in name else usb_slide)
            require(unslid not in usb_kernel_text, f'{name} targets com.apple.kernel ({unslid:#x})')
    usb_text, usb_addresses = '.text\n.p2align 2\n', ''
    for name, va in sorted(usb_bindings.items()):
        if name in USB_DATA:
            usb_addresses += f'.globl {name}\n.set {name}, {va:#x}\n'
        else:
            usb_addresses += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
            usb_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
    (USB_OUT / 'usb-bindings.S').write_text(usb_text)
    (USB_OUT / 'usb-addresses.S').write_text(usb_addresses)
    for stem in ('usb-bindings', 'usb-addresses'):
        run(['xcrun', 'clang', '-target', TRIPLE, '-isysroot', sdk, '-c', USB_OUT / f'{stem}.S', '-o', USB_OUT / f'{stem}.o'])
    usb_late = USB_OUT / 'QcomDwc3.late.o'
    _late_transform_macho(USB_OUT / 'QcomDwc3.o', usb_late, '__GLOBAL__sub_I_QcomDwc3.cpp')
    usb_objects = [usb_late, USB_OUT / 'usb-bindings.o', USB_OUT / 'usb-addresses.o', USB_OUT / 'UsbProbe.o']

geni_spi_objects = []
if (ROOT / 'drivers/QcomGeniSpi/GeniSpi.c').is_file():
    compile_c(ROOT / 'drivers/QcomGeniSpi/GeniSpi.c', OUT / 'GeniSpi.o',
              extra=('-I', str(ROOT / 'drivers/QcomGeniSpi')))
    geni_spi_objects = [OUT / 'GeniSpi.o']

compile_cpp(KITS / 'nuwa-usb-debug/NuwaUsbDebug.cpp', OUT / 'NuwaUsbDebug.o',
            ('-I', str(KITS), '-I', str(KITS / 'nuwa-usb-debug'), '-I', str(KITS / 'nuwa-touch'), '-I', str(KITS / 'common')))
compile_c(KITS / 'nuwa-usb-debug/NuwaAutotestCore.c', OUT / 'NuwaAutotestCore.o',
          extra=('-I', str(KITS / 'nuwa-usb-debug')))

archive = OUT / 'libNativeLegacyDisplay.late.a'
archive.unlink(missing_ok=True)
_llvm_ar = shutil.which('llvm-ar')
_ar_cmd = [_llvm_ar, 'rcsD'] if _llvm_ar else ['xcrun', 'ar', 'rcs']
run([*_ar_cmd, archive, late, OUT / 'original-bindings.o', OUT / 'original-addresses.o',
     OUT / 'LegacyDisplayProbe.o', OUT / 'LegacyDisplaySupport27.o', gop_late,
     OUT / 'KeyStoreProbe.o', OUT / 'NuwaAcmProbe.o', keyevents_late,
     hid_late, OUT / 'hid-bindings.o', OUT / 'hid-addresses.o', OUT / 'HidInputProbe.o',
     *sensor_hid_objects,
     OUT / 'ButtonProbe.o', OUT / 'NuwaFtm5Touch.o', OUT / 'CpuFreqProbe.o',
     OUT / 'ThermalProbe.o', OUT / 'NuwaPanelProbe.o', OUT / 'NuwaHapticsProbe.o', OUT / 'NuwaFlashProbe.o', OUT / 'NuwaCamSensorProbe.o', OUT / 'NuwaCameraProbe.o', camera_late, OUT / 'GpuPowerProbe.o', OUT / 'NuwaStage1Stubs.o', OUT / 'Sm8550Gcc.o', OUT / 'NuwaUsbDebug.o', OUT / 'NuwaAutotestCore.o', *dpu9_objects, *adsp_objects, *hw_objects, *video_objects, *aes_objects, *usb_objects, *geni_spi_objects])

if ENABLE_QCA_BT:
    symbols = run(['xcrun', 'nm', '-gU', archive], text=True).splitlines()
    for symbol in ('_sheng_bluetooth_probe', '_qbt_boot', '_qbt_transport_init', '_qbt_geni_prepare',
                   '_sm8550_geni_uart14_source', '_sm8550_gcc_update32', '_sm8550_qup_dma_attach',
                   '_nuwa_flash_probe'):
        require(sum(line.split()[-2:] == ['T', symbol] for line in symbols) == 1,
                f'missing or duplicate Bluetooth archive definition: {symbol}')
if BUILD in ('22G100', '24A446') and (BUILD != '22G100' or (ROOT / 'scripts/build-qcom-iris.py').is_file()):
    symbols = run(['xcrun', 'nm', '-gU', archive], text=True).splitlines()
    required_syms = ['_sheng_video_probe', '_qcom_iris_video_publish', '_vt_paravirt_attach']
    if BUILD == '22G100' and (ROOT / 'scripts/build-qcom-iris.py').is_file():
        required_syms += ['_nuwa_camera_probe', '_nuwa_camera_service_start']
    else:
        required_syms += [
            '_nuwa_video_probe', '_nuwa_video_status_row', '_nuwa_video_diag_dump',
            '_nuwa_dpu9_backend_probe', '_native_dpu_ubwc_ready', '_native_dpu_set_scanout_slot',
            '_native_dpu_retain_ubwc_companion', '_native_dpu_ubwc_companion_matches',
            '_sheng_dpu_vblank_register', '_sheng_dpu_vblank_arm',
            '_sheng_dpu_vblank_last_abs', '_nuwa_vblank_get_stats',
            '_nuwa_vblank_set_suspended',
        ]
    for symbol in required_syms:
        require(sum(line.split()[-2:] == ['T', symbol] for line in symbols) == 1,
                f'missing or duplicate Video/Camera/DPU9 archive definition: {symbol}')

sources = [
    *bt_sources,
    *dpu9_sources,
    *vblank_sources,
    *video_sources,
    *aes_sources,
    *ioa2_sources,
    ROOT / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp',
    ROOT / 'drivers/GopFramebuffer/NativeLegacyRequest.h',
    ROOT / 'drivers/GopFramebuffer/NativeGOPPresenter.cpp',
    ROOT / 'drivers/GopFramebuffer/NativeGOPWire.h',
    ROOT / 'drivers/GopFramebuffer/NativeHalfCodes.h',
    ROOT / 'drivers/GopFramebuffer/NativeLatchSchedule.h',
    ROOT / 'drivers/GopFramebuffer/NativeScanReturn.h',
    ROOT / 'drivers/GopFramebuffer/NativeSnapshotPin.h',
    ROOT / 'drivers/GopFramebuffer/NativeTimedPresent.h',
    KITS / 'LegacyDisplayProbe.cpp',
    ABI_PATH,
    KITS / 'KeyStoreProbe.cpp',
    KITS / 'passcode/NuwaAcmProbe.cpp',
    KITS / 'passcode/NuwaAcmCore.h',
    KITS / 'passcode/NuwaPasscodeCore.h',
    ROOT / 'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp',
    abi_fixture('hid-device'),
    abi_fixture('hid-event'),
    hid_src,
    KITS / 'HidInputProbe.cpp',
    KITS / 'ButtonProbe.cpp',
    KITS / 'NuwaFtm5Touch.cpp',
    KITS / 'NuwaFtm5Core.h',
    KITS / 'nuwa-touch' / 'NuwaEdgeFilter.h',
    KITS / 'NuwaButtonCore.h',
    KITS / 'NuwaTapToWakeCore.h',
    PLAT_BUS / 'AppsSmmuLock.h',
    KITS / 'CpuFreqProbe.cpp',
    KITS / 'CpuFreqSnapshot.h',
    KITS / 'ThermalPolicy.h',
    KITS / 'ThermalProbe.cpp',
    KITS / 'ThermalProbe.h',
    KITS / 'ThermalLevel.cpp',
    KITS / 'ThermalLevel.h',
    KITS / 'NuwaPanelProbe.cpp',
    KITS / 'NuwaPanelCore.h',
    KITS / 'NuwaHapticsProbe.cpp',
    KITS / 'NuwaHapticsCore.h',
    KITS / 'NuwaFlashProbe.cpp',
    KITS / 'NuwaFlashCore.h',
    KITS / 'NuwaCamSensorProbe.cpp',
    KITS / 'NuwaCamProbeCore.h',
    KITS / 'NuwaCamRegs.h',
    KITS / 'NuwaCameraProbe.cpp',
    KITS / 'NuwaCameraService.cpp',
    KITS / 'GpuPowerProbe.cpp',
    KITS / 'GpuPowerBoard.h',
    KITS / 'NuwaStage1Stubs.cpp',
    KITS / 'AdspProbe.cpp',
    KITS / 'AdspFirmware.c',
    KITS / 'BatteryProbe.cpp',
    KITS / 'ShengBattery.cpp',
    KITS / 'ShengBattmgr.c',
    KITS / 'ShengBattmgr.h',
    KITS / 'ShengChargeAuth.c',
    KITS / 'ShengChargeAuth.h',
    KITS / 'NuwaUcsi.c',
    KITS / 'NuwaUcsiCore.h',
    KITS / 'NuwaBatteryPolicy.h',
    *(KITS / 'sensors' / f for f in (
        'NuwaExt4Ro.c', 'NuwaExt4Ro.h', 'NuwaPersistOverlay.c', 'NuwaPersistOverlay.h',
        'SensorsPb.c', 'SensorsPb.h', 'SensorsSsc.c', 'SensorsSsc.h',
        'SensorsFixed.c', 'SensorsFixed.h', 'SensorsOrient.c', 'SensorsOrient.h',
        'NuwaSensorSleepPolicy.h', 'NuwaProxHidPolicy.h',
        'NuwaSensorsHid.c', 'NuwaSensorsHid.h', 'NuwaSensorHid.cpp', 'NuwaSensorHid.h',
        'NuwaSensorProbe.cpp',
    )),
    KITS / 'FatVolume.c',
    PLAT_IPC / 'QcomMdt.c',
    KITS / 'QcomQrtr.c',
    KITS / 'ShengQrtr.c',
    PLAT_IPC / 'QcomSmem.c',
    PLAT_IPC / 'QcomSmp2p.c',
    PLAT_IPC / 'QcomGlink.c',
    PLAT_IPC / 'QcomQmp.c',
    PLAT_IPC / 'QcomRpmh.c',
    KITS / 'BootResetCore.h',
    KITS / 'ShengSleep.cpp',
    KITS / 'ShengSleep.h',
    KITS / 'power/NuwaSleepPolicy.h',
    KITS / 'power/NuwaRtcOffsetCore.h',
    KITS / 'power/NuwaRtcPersist.cpp',
    KITS / 'BacklightProbe.cpp',
    KITS / 'AppleARMBacklight.cpp',
    KITS / 'LidClamshell.h',
    KITS / 'NuwaWakeRampPolicy.h',
    KITS / 'NuwaBacklightCurve.h',
    KITS / 'power/NuwaPowerOptPolicy.h',
    KITS / 'WifiProbe.cpp',
    KITS / 'WifiNet.cpp',
    PLAT_BUS / 'WifiPcieTables.h',
    KITS / 'WifiScan.h',
    KITS / 'WifiScanResult.h',
    KITS / 'WifiScanPolicy.h',
    KITS / 'NuwaWifiScanCursor.h',
    KITS / 'WifiProtocol.h',
    KITS / 'WcnPower.h',
    PLAT_BUS / 'MhiBoot.c',
    PLAT_BUS / 'MhiBoot.h',
    KITS / 'AudioProbe.cpp',
    KITS / 'AudioI2cDiag.h',
    KITS / 'NuwaAudioI2cClock.h',
    KITS / 'NuwaAudioRetry.h',
    KITS / 'NuwaAudioPd.h',
    KITS / 'ShengAudioService.cpp',
    KITS / 'ShengAudioAbi.h',
    KITS / 'ShengGpr.c',
    KITS / 'ShengGpr.h',
    KITS / 'ShengAudioReach.c',
    KITS / 'ShengAudioReach.h',
    KITS / 'ShengCs35l43.h',
    KITS / 'NuwaCs35l41.c',
    KITS / 'NuwaCs35Halo.c',
    KITS / 'NuwaCs35Halo.h',
    KITS / 'NuwaStockAudio.h',
    ROOT / 'scripts/prepare-nuwa-stock-audio.py',
    ROOT / 'scripts/prepare-nuwa-stock-sensors.py',
    KITS / 'GeniI2c.c',
    KITS / 'GeniI2c.h',
    ROOT / 'kits/Sm8550Platform/Sm8550Gcc.c',
    KITS / 'nuwa-usb-debug/NuwaUsbDebug.cpp',
    KITS / 'nuwa-usb-debug/NuwaAutotestCore.c',
    *([
        USB / 'QcomDwc3.cpp',
        USB / 'QcomDwc3Pm.h',
        USB / 'QcomEusb2Phy.h',
        USB / 'QcomUcsi.h',
        USB / 'QcomUsbRole.h',
        KITS / 'UsbProbe.cpp',
    ] if NUWA_APPLE_USB else []),
]


def source_name(path):
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


(OUT / 'build-report.json').write_text(json.dumps(dict(
    source_sha256={source_name(p): sha(p) for p in sources if Path(p).exists()},
    generated_abi_sha256=sha(OUT / 'OriginalLegacyFramebufferABI.h'),
    kernelcache_sha256=abi['kernelcache_sha256'],
    compiled_object_sha256=sha(obj),
    archive_sha256=sha(archive),
    bindings={n: hex(v) for n, v in bindings.items()},
    virtual_entries=len(slots),
    owned_entries=owned,
    inherited_native_entries=native,
    original_bindings='fixed-collection-addresses',
    original_instructions_modified=False,
), indent=2) + '\n')
print(f'Built Stage 1 nuwa legacy display + HID archive: {archive} ({len(owned)} owned, {len(native)} native, {len(bindings)} bindings)')
