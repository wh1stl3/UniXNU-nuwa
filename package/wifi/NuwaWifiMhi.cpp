// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) WCN7850 Stage-1 translated SMMU CB (0x80000000, 128 MiB) + BAR0/SID setup
// and handoff to Ath12kWifiLegacy (NuwaWifiNw.cpp). Adapted from arm64e-fuxi FuxiWifiMhi.cpp.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/task.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "ArmSmmu4K.h"
#include "ArmSmmu4KContext.h"
#include "ArmSmmu4KProgram.h"
#include "ArmSmmu4KStreams.h"
#include "NuwaWifiSid.h"
#include "../common/AppsSmmuLock.h"

extern "C" int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *) __attribute__((weak_import));
extern "C" void nuwa_wifi_nw_run(volatile uint32_t *bar, size_t barBytes,
                                 volatile uint32_t *cfg, volatile uint32_t *dbi,
                                 uint8_t *va, uint64_t iova, size_t bytes,
                                 volatile uint32_t *fault, volatile uint64_t *far);

namespace {

constexpr unsigned kTablePages = 72u;
constexpr unsigned kModuleDmaBytes = 128u << 20;
constexpr uint64_t kIova = 0x80000000ULL;

constexpr unsigned kCbSpi[] = {
	97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,
	181,182,183,184,185,186,187,188,189,190,191,192,
	315,316,317,318,319,320,321,322,323,324,325,326,327,328,329,330,331,332,333,334,335,336,
	337,338,339,340,341,342,343,344,345,
	395,396,397,398,399,400,401,402,403,404,405,406,407,408,409,
	418,419,412,421,706,423,424,425,689,690,691,692,693,694,695,696
};

struct Window {
	IOMemoryMap *map;
	volatile uint32_t *va;
};

struct Session {
	IOBufferMemoryDescriptor *data, *tableMemory;
	Window smmu, bar;
	uint8_t *va;
	uint64_t phys, tablePhys;
	unsigned bank, slot;
	uint64_t cb;
	ArmSmmu4KConfig config;
	ArmSmmu4KResult tables;
	ArmSmmu4KContextConfig context;
	ArmSmmu4KStreamState streams;
	ArmSmmu4KIo io;
	volatile uint32_t fault;
	volatile uint64_t far;
} g;

volatile uint32_t *gCfg = nullptr, *gDbi = nullptr;
ArmSmmu4KRange *gRanges = nullptr;
size_t gRangeCount = 0;
IOBufferMemoryDescriptor *gReserved = nullptr;
IOMemoryMap *gReservedWc = nullptr;
uint8_t *gReservedVa = nullptr;
uint8_t *gReservedCached = nullptr;
uint64_t gReservedPa = 0;
bool gReservedContiguous = false;
volatile int32_t gMhiPrepRc = 0;

bool mapWindow(Window &w, uint64_t base, uint64_t size, IOOptionBits cache = kIOMapInhibitCache) {
	IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
	w.map = memory ? memory->map(kIOMapAnywhere | cache) : nullptr;
	if (memory) memory->release();
	w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
	return w.va != nullptr;
}

void clean(void *p, size_t bytes) {
	uintptr_t at = reinterpret_cast<uintptr_t>(p) & ~63ULL;
	const uintptr_t end = reinterpret_cast<uintptr_t>(p) + bytes;
	for (; at < end; at += 64u) __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

int rd32(void *p, size_t o, uint32_t *v) { if ((o & 3u) || o + 4u > 0x100000u) return -1; *v = reinterpret_cast<volatile uint32_t *>(p)[o / 4u]; return 0; }
int rd64(void *p, size_t o, uint64_t *v) { if ((o & 7u) || o + 8u > 0x100000u) return -1; *v = reinterpret_cast<volatile uint64_t *>(p)[o / 8u]; return 0; }
int wr32(void *p, size_t o, uint32_t v)  { if ((o & 3u) || o + 4u > 0x100000u) return -1; reinterpret_cast<volatile uint32_t *>(p)[o / 4u] = v; __asm__ volatile("dsb sy" ::: "memory"); return 0; }
int wr64(void *p, size_t o, uint64_t v)  { if ((o & 7u) || o + 8u > 0x100000u) return -1; reinterpret_cast<volatile uint64_t *>(p)[o / 8u] = v; __asm__ volatile("dsb sy" ::: "memory"); return 0; }
int barrier(void *) { __asm__ volatile("dsb sy" ::: "memory"); return 0; }

void faultIrq(void *) {
	const uint32_t fsr = g.smmu.va[(g.cb + 0x58u) / 4u];
	if (!fsr) return;
	g.fault = fsr;
	g.far = reinterpret_cast<volatile uint64_t *>(g.smmu.va)[(g.cb + 0x60u) / 8u];
	if (gCfg) gCfg[1] = gCfg[1] & ~4u;
	g.smmu.va[(g.cb + 0x58u) / 4u] = fsr;
	__asm__ volatile("dsb sy" ::: "memory");
}

bool allocate(IOBufferMemoryDescriptor *&m, size_t bytes, uint64_t &pa, uint8_t *&va) {
	m = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task,
	    static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
	    bytes, 0xFFFFFFF000ULL);
	if (!m || m->prepare() != kIOReturnSuccess) return false;
	addr64_t length = 0;
	pa = m->getPhysicalSegment(0, &length);
	va = static_cast<uint8_t *>(m->getBytesNoCopy());
	return pa && !(pa & 4095u) && length >= bytes && va;
}

bool reserveModuleWindow(size_t bytes) {
	if (gReservedVa) return true;
	constexpr size_t kBlock = 2u << 20;
	IOBufferMemoryDescriptor *m = IOBufferMemoryDescriptor::inTaskWithOptions(
	    kernel_task,
	    static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) | static_cast<IOOptionBits>(kIOMemoryMapperNone),
	    bytes + kBlock, kBlock);
	const bool contiguous = (m != nullptr);
	if (!m) {
		m = IOBufferMemoryDescriptor::inTaskWithOptions(
		    kernel_task,
		    static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryMapperNone),
		    bytes, 4096u);
	}
	if (!m || m->prepare() != kIOReturnSuccess) { if (m) m->release(); return false; }
	uint8_t *cached = static_cast<uint8_t *>(m->getBytesNoCopy());
	const size_t total = contiguous ? (bytes + kBlock) : bytes;
	const size_t cap = bytes / 4096u;
	if (!gRanges) gRanges = static_cast<ArmSmmu4KRange *>(IOMallocData(cap * sizeof(ArmSmmu4KRange)));
	if (!cached || !gRanges) { m->complete(); m->release(); return false; }
	size_t shift = 0;
	gRangeCount = 0;
	if (contiguous) {
		const uint64_t pa = m->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
		shift = (kBlock - (pa & (kBlock - 1u))) & (kBlock - 1u);
		gRanges[0] = { kIova, pa + shift, bytes, ArmSmmu4KRead | ArmSmmu4KWrite, 1, 3 };
		gRangeCount = 1;
	} else {
		for (size_t off = 0; off < bytes;) {
			IOByteCount length = 0;
			const addr64_t pa = m->getPhysicalSegment(off, &length, kIOMemoryMapperNone);
			if (length > bytes - off) length = bytes - off;
			if (!pa || (pa & 4095u) || !length || (length & 4095u)) { m->complete(); m->release(); return false; }
			if (gRangeCount && gRanges[gRangeCount - 1].physical + gRanges[gRangeCount - 1].bytes == pa) {
				gRanges[gRangeCount - 1].bytes += length;
			} else {
				if (gRangeCount == cap) { m->complete(); m->release(); return false; }
				gRanges[gRangeCount++] = { kIova + off, pa, length, ArmSmmu4KRead | ArmSmmu4KWrite, 1, 3 };
			}
			off += length;
		}
	}
	bzero(cached, total);
	for (size_t off = 0; off < total; off += 64u) __asm__ volatile("dc civac, %0" :: "r"(cached + off) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
	IOMemoryMap *wc = m->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapWriteCombineCache);
	if (!wc) { m->complete(); m->release(); return false; }
	gReserved = m;
	gReservedWc = wc;
	gReservedVa = reinterpret_cast<uint8_t *>(wc->getVirtualAddress()) + shift;
	gReservedPa = gRanges[0].physical;
	gReservedContiguous = contiguous;
	gReservedCached = cached + shift;
	return true;
}

bool dmaPrepare() {
	uint8_t *pool = nullptr;
	if (!reserveModuleWindow(kModuleDmaBytes)) { gMhiPrepRc = -101; return false; }
	g.data = gReserved;
	g.va = gReservedVa;
	g.phys = gReservedPa;
	if (!allocate(g.tableMemory, kTablePages * 4096u, g.tablePhys, pool) ||
	    !mapWindow(g.smmu, 0x15000000ULL, 0x100000ULL)) {
		gMhiPrepRc = -102;
		return false;
	}
	AppsSmmuLock smmuLock;
	volatile uint32_t *s = g.smmu.va;
	const uint32_t id0 = s[0x20 / 4], id1 = s[0x24 / 4], id2 = s[0x28 / 4];
	const unsigned slots = id0 & 255u, banks = id1 & 255u, pages = 1u << (((id1 >> 28) & 7u) + 1u);
	if (!slots || slots > 128u || banks < 2u || banks > 128u || pages > 128u || ((id1 >> 31) & 1u)) {
		gMhiPrepRc = -103;
		return false;
	}
	bool used[128] = {};
	int slot = -1;
	unsigned exact = 0;
	for (unsigned i = 0; i < slots; ++i) {
		const uint32_t smr = s[(0x800 + 4 * i) / 4], s2 = s[(0xC00 + 4 * i) / 4];
		const bool valid = (id0 & 256u) ? ((s2 & 1024u) != 0u) : ((smr & 0x80000000u) != 0u);
		if (!valid) { if (slot < 0) slot = static_cast<int>(i); continue; }
		const unsigned mask = (smr >> 16) & ((id0 & 256u) ? 0xFFFFu : 0x7FFFu);
		if (!((smr ^ 0x1401u) & 0xFFFFu & ~mask)) {
			if (mask || ++exact > 1u) { gMhiPrepRc = -104; return false; }
			slot = static_cast<int>(i);
		}
		if (((s2 >> 16) & 3u) == 0u) used[s2 & 127u] = true;
	}
	if (slot < 0) { gMhiPrepRc = -105; return false; }
	int bank = -1;
	for (int i = static_cast<int>(banks) - 2; i >= 0; --i) {
		if (!used[i] && static_cast<unsigned>(i) < sizeof(kCbSpi) / sizeof(kCbSpi[0]) &&
		    !(s[((pages + static_cast<unsigned>(i)) * 4096u) / 4u] & 1u)) {
			bank = i;
			break;
		}
	}
	if (bank < 0) { gMhiPrepRc = -106; return false; }
	g.bank = static_cast<unsigned>(bank);
	g.slot = static_cast<unsigned>(slot);
	g.cb = static_cast<uint64_t>(pages + g.bank) * 4096ULL;
	const unsigned bits[] = { 32, 36, 40, 42, 44, 48 };
	const unsigned oas = (id2 >> 4) & 15u;
	if (oas > 5u) { gMhiPrepRc = -107; return false; }
	g.config = { 32, bits[oas], g.tablePhys, kModuleDmaBytes / 4096u };
	int rc = ArmSmmu4KBuild(&g.config, gRanges, gRangeCount, reinterpret_cast<uint64_t *>(pool), kTablePages, &g.tables);
	if (rc) { gMhiPrepRc = -108; return false; }
	clean(pool, g.tables.table_pages * 4096u);
	g.context = { &g.config, nullptr, &g.tables, nullptr, id0, id2, 128u + g.bank, 0, 0, 1, 0 };
	g.io = { reinterpret_cast<void *>(const_cast<uint32_t *>(s)), 0x100000u, rd32, rd64, wr32, wr64, barrier };
	wr32(g.io.cookie, 0xC00u + 4u * g.slot, 2u << 16);
	if (s[(0xC00 + 4 * g.slot) / 4] != (2u << 16)) { gMhiPrepRc = -109; return false; }
	ArmSmmu4KStream stream = { g.slot, 0x1401u };
	ArmSmmu4KStreamResult sr = {};
	rc = ArmSmmu4KCheckFaultedStreams(&g.io, &stream, 1, g.bank, &sr);
	if (rc) { gMhiPrepRc = -110; return false; }
	if (!armcpu_spi_attach || armcpu_spi_attach(32u + kCbSpi[g.bank], false, faultIrq, nullptr, nullptr, nullptr)) {
		gMhiPrepRc = -111;
		return false;
	}
	ArmSmmu4KProgramResult pr = {};
	rc = ArmSmmu4KProgramDisabledContext(&g.io, g.bank, &g.context, 10000u, &pr);
	if (!rc) rc = ArmSmmu4KAttachStreams(&g.io, &g.streams, &stream, 1, g.bank, &g.context, &sr);
	gMhiPrepRc = rc;
	IOLog("[NuwaWifi] DMA translated sid=1401 slot=%u bank=%u phys=%llx iova=%llx bytes=%u ranges=%lu rc=%d\n",
	      g.slot, g.bank, g.phys, kIova, kModuleDmaBytes, static_cast<unsigned long>(gRangeCount), rc);
	return rc == 0;
}

}  // namespace

extern "C" uint8_t *nuwa_wifi_dma_cached_alias(const uint8_t *wc) {
	return (gReservedCached && wc == gReservedVa) ? gReservedCached : nullptr;
}

extern "C" void nuwa_wifi_dma_reserve(void) {
	const bool ok = reserveModuleWindow(kModuleDmaBytes);
	IOLog("[NuwaWifi] DMA window reserved=%u bytes=%u contig=%u ranges=%lu pa=%llx\n",
	      ok ? 1u : 0u, kModuleDmaBytes, gReservedContiguous ? 1u : 0u,
	      static_cast<unsigned long>(gRangeCount), gReservedPa);
}

extern "C" int32_t nuwa_wifi_mhi_prep_rc(void) {
	return __atomic_load_n(&gMhiPrepRc, __ATOMIC_RELAXED);
}

extern "C" void nuwa_wifi_mhi_start(volatile uint32_t *atu, volatile uint32_t *cfg,
                                    volatile uint32_t *dbi, volatile uint32_t *parf,
                                    bool coldReset) {
	if (cfg[0] != 0x110717CBu) { gMhiPrepRc = -1; return; }
	gCfg = cfg;
	gDbi = dbi;
	cfg[1] = cfg[1] & ~4u;
	constexpr uint64_t base = 0x60300000ULL, limit = 0x64000000ULL;
	volatile uint32_t *r = atu + 0x200 / 4;
	r[2] = static_cast<uint32_t>(base);
	r[3] = 0u;
	r[4] = static_cast<uint32_t>(limit - 1u);
	r[8] = 0u;
	r[5] = static_cast<uint32_t>(base);
	r[6] = 0u;
	r[0] = 0u;
	r[1] = 1u << 31;
	dbi[0x20 / 4] = static_cast<uint32_t>(((limit - 1u) & 0xFFF00000u) | ((base >> 16) & 0xFFF0u));
	const uint32_t old = cfg[4];
	cfg[4] = ~0u;
	const uint32_t mask = cfg[4];
	cfg[4] = old;
	const uint32_t size = ~(mask & ~15u) + 1u;
	if (!size || size > 0x200000u || !(mask & ~15u)) { gMhiPrepRc = -2; return; }
	const uint32_t address = static_cast<uint32_t>((base + size - 1u) & ~static_cast<uint64_t>(size - 1u));
	cfg[4] = address | (mask & 15u);
	if ((mask & 6u) == 4u) cfg[5] = 0u;
	cfg[1] = (cfg[1] | 2u) & ~4u;
	if (!mapWindow(g.bar, address, size)) { gMhiPrepRc = -3; return; }

	dbi[1] = dbi[1] & ~4u;
	cfg[1] = cfg[1] & ~4u;
	__asm__ volatile("dsb sy" ::: "memory");
	IOSleep(1);

	NuwaWifiSidIo sidIo = {
		reinterpret_cast<void *>(const_cast<uint32_t *>(parf)),
		[](void *p, unsigned o) -> uint32_t { return reinterpret_cast<volatile uint32_t *>(p)[o / 4u]; },
		[](void *p, unsigned o, uint32_t v) { reinterpret_cast<volatile uint32_t *>(p)[o / 4u] = v; __asm__ volatile("dsb sy" ::: "memory"); }
	};
	unsigned oldNonzero = 0;
	const int sidRc = nuwa_wifi_sid_reset(&sidIo, coldReset, cfg[0], dbi[0x18 / 4], dbi[1], cfg[1], &oldNonzero);
	if (sidRc) { gMhiPrepRc = -10 + sidRc; return; }

	if (!dmaPrepare()) {
		gCfg[1] = gCfg[1] & ~4u;
		return;
	}
	gDbi[1] = gDbi[1] | 6u;
	gCfg[1] = (gCfg[1] & 0xFFFFu) | 6u;
	__asm__ volatile("dsb sy" ::: "memory");
	nuwa_wifi_nw_run(g.bar.va, size, cfg, dbi, g.va, kIova, kModuleDmaBytes, &g.fault, &g.far);
	gCfg[1] = gCfg[1] & ~4u;
}
