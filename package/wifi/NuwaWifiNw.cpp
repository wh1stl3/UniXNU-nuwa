// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board glue for Ath12kWifiLegacy (WCN7850) on nuwa (SM8550, iOS 16.7.16).
// Adapted from arm64e-fuxi FuxiWifiNw21.cpp: DMA arena + cached packet slab, PCIe0 DWC iMSI
// (GIC SPI 141), LUN 4 /image/kiwi/ firmware loader, and nw_wifi_start/step runtime.
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IORegistryEntry.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <string.h>

#include <sys/errno.h>
#include <sys/kern_control.h>
#include <sys/kpi_mbuf.h>
#include "nw_abi.h"
#include "nw_control_endpoint.h"

extern "C" void _disable_preemption(void);
extern "C" void _enable_preemption(void);

extern kmod_info_t g_kernel_kmod_info;
extern "C" int armcpu_spi_attach(uint32_t, bool, void (*)(void *), void *, uint32_t *, uint64_t *) __attribute__((weak_import));
extern "C" int nuwa_wifi_embedded_fw_get(const char *name, const uint8_t **data, size_t *size) __attribute__((weak_import));
extern "C" int nuwa_wifi_firmware_get(const char *name, const uint8_t **data, size_t *size);
extern "C" uint8_t *nuwa_wifi_dma_cached_alias(const uint8_t *wc);
extern "C" void nuwa_wifi_net_static_init(void) __asm__("__GLOBAL__sub_I_NuwaWifiNet.cpp");
extern "C" void nuwa_wifi_net_start(const uint8_t mac[6]);
extern "C" void nuwa_wifi_net_flush_rx(void);
extern "C" void thread_yield_to_preemption(void);
extern "C" volatile uint32_t nuwa_wifi_net_stats[4];
extern "C" volatile uint32_t nuwa_wifi_dp_stats[4] __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_wifi_ip4_be __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_wifi_net_hist[8];
extern "C" volatile uint32_t nuwa_wifi_net_hist_pos;

namespace {

volatile uint32_t *gCfg = nullptr, *gDbi = nullptr, *gBar = nullptr;
volatile uint32_t *gFault = nullptr;
volatile uint64_t *gFar = nullptr;
unsigned gLogLevel = 6u;
uint32_t gLogRepeats = 0, gDebugLines = 0;
char gLastNwLog[96] = "none";
char gLastFwName[24] = "none";
volatile int32_t gLastFwRc = 0;
volatile uint32_t gLastFwSz = 0;

bool has(const char *s, const char *w) {
	for (; *s; ++s) {
		size_t k = 0;
		while (w[k] && s[k] == w[k]) ++k;
		if (!w[k]) return true;
	}
	return false;
}

uint64_t pNow() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ULL;
}

uint64_t pNowNs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

uint64_t pBootNs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
	return ns;
}

void pBusyDelayUs(unsigned int us) {
	if (us > 0u) IODelay(us);
}

void pLog(int level, const char *line) {
	if (level > static_cast<int>(gLogLevel)) return;
	if (level >= 7 && ++gDebugLines > 4000u) return;
	if (has(line, "chan scan list") || has(line, "mac channel [")) { ++gLogRepeats; return; }
	static uint32_t recent[16];
	static uint64_t first = 0;
	uint32_t h = 2166136261u;
	for (const char *c = line; *c; ++c) h = (h ^ static_cast<uint8_t>(*c)) * 16777619u;
	h ^= static_cast<uint32_t>(level);
	for (uint32_t r : recent) if (r == h) { ++gLogRepeats; return; }
	memmove(&recent[1], &recent[0], sizeof(recent) - sizeof(recent[0]));
	recent[0] = h;
	const uint64_t now = pNow();
	if (!first) first = now;
	strlcpy(gLastNwLog, line, sizeof(gLastNwLog));
	IOLog("[NuwaNw] %u %d %.150s\n", static_cast<unsigned>(now - first), level, line);
}

void nwLog(int level, const char *fmt, ...) {
	char line[180];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	pLog(level, line);
}

// ---- DMA arena (first 4 KiB page reserved as MSI target; buffers >= 4 KiB power-of-2 aligned) ----
constexpr unsigned kArenaBlocks = 16384u;
struct Arena {
	uint8_t *va;
	uint64_t iova;
	size_t bytes;
	struct Block { uint32_t off, size; bool used; } *blocks;
	unsigned count;
	size_t used, peak;
	unsigned failures;
} gArena;

bool arenaInit(uint8_t *va, uint64_t iova, size_t bytes) {
	if (!va || bytes < (1u << 20)) return false;
	if (!gArena.blocks) gArena.blocks = static_cast<Arena::Block *>(IOMallocData(kArenaBlocks * sizeof(Arena::Block)));
	if (!gArena.blocks) return false;
	gArena.va = va;
	gArena.iova = iova;
	gArena.bytes = bytes;
	gArena.blocks[0] = { 4096u, static_cast<uint32_t>(bytes - 4096u), false };
	gArena.count = 1u;
	gArena.used = gArena.peak = 4096u;
	gArena.failures = 0u;
	return true;
}

void *arenaAlloc(size_t n, uint64_t *bus) {
	n = (n + 63u) & ~static_cast<size_t>(63u);
	if (n >= 4096u) n = (n + 4095u) & ~static_cast<size_t>(4095u);
	uint32_t align = 64u;
	if (n >= 4096u) { align = 4096u; while (align < n) align <<= 1; }
	for (unsigned i = 0; i < gArena.count; ++i) {
		Arena::Block &b = gArena.blocks[i];
		if (b.used) continue;
		const uint32_t start = (b.off + align - 1u) & ~(align - 1u);
		const uint32_t pad = start - b.off;
		if (b.size < pad + n) continue;
		const bool tail = b.size > pad + n;
		const unsigned extra = (pad ? 1u : 0u) + (tail ? 1u : 0u);
		if (gArena.count + extra > kArenaBlocks) continue;
		const Arena::Block whole = b;
		memmove(&gArena.blocks[i + extra], &gArena.blocks[i], (gArena.count - i) * sizeof(Arena::Block));
		gArena.count += extra;
		unsigned at = i;
		if (pad) { gArena.blocks[at] = { whole.off, pad, false }; ++at; }
		gArena.blocks[at] = { start, static_cast<uint32_t>(n), true };
		if (tail) gArena.blocks[at + 1] = { start + static_cast<uint32_t>(n), whole.size - pad - static_cast<uint32_t>(n), false };
		uint8_t *p = gArena.va + start;
		gArena.used += n;
		if (gArena.used > gArena.peak) gArena.peak = gArena.used;
		bzero(p, n);
		if (bus) *bus = gArena.iova + start;
		return p;
	}
	++gArena.failures;
	return nullptr;
}

void arenaFree(void *p) {
	if (!p || static_cast<uint8_t *>(p) < gArena.va || static_cast<uint8_t *>(p) >= gArena.va + gArena.bytes) return;
	const uint32_t off = static_cast<uint32_t>(static_cast<uint8_t *>(p) - gArena.va);
	for (unsigned i = 0; i < gArena.count; ++i) {
		if (gArena.blocks[i].off != off || !gArena.blocks[i].used) continue;
		gArena.used -= gArena.blocks[i].size;
		gArena.blocks[i].used = false;
		if (i + 1 < gArena.count && !gArena.blocks[i + 1].used) {
			gArena.blocks[i].size += gArena.blocks[i + 1].size;
			memmove(&gArena.blocks[i + 1], &gArena.blocks[i + 2], (gArena.count - i - 2u) * sizeof(Arena::Block));
			--gArena.count;
		}
		if (i > 0 && !gArena.blocks[i - 1].used) {
			gArena.blocks[i - 1].size += gArena.blocks[i].size;
			memmove(&gArena.blocks[i], &gArena.blocks[i + 1], (gArena.count - i - 1u) * sizeof(Arena::Block));
			--gArena.count;
		}
		return;
	}
}

// ---- Cached packet slab (top 64 MiB of DMA window via cached alias) ----
constexpr size_t kStreamBytes = 64u << 20;
constexpr unsigned kStreamClasses = 8u;
struct Stream {
	uint8_t *va;
	uint64_t iova;
	size_t bytes, next;
	void *free[kStreamClasses];
	unsigned live, failures;
} gStream;
bool gStreamOn = false;
IOSimpleLock *gStreamLock = nullptr;

inline bool inStream(const void *p) { return gStreamOn && static_cast<const uint8_t *>(p) >= gStream.va && static_cast<const uint8_t *>(p) < gStream.va + gStream.bytes; }
inline bool busInStream(uint64_t bus) { return gStreamOn && bus >= gStream.iova && bus < gStream.iova + gStream.bytes; }

void cacheLines(const uint8_t *p, size_t n, bool invalidate) {
	uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~static_cast<uintptr_t>(63u);
	const uintptr_t end = reinterpret_cast<uintptr_t>(p) + n;
	if (invalidate) {
		for (; a < end; a += 64u) __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
	} else {
		for (; a < end; a += 64u) __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

void *streamAlloc(size_t n, uint64_t *bus) {
	unsigned c = 0;
	while (c < kStreamClasses && (512u << c) < n) ++c;
	if (c == kStreamClasses) return nullptr;
	const size_t block = 64u + (512u << c);
	IOSimpleLockLock(gStreamLock);
	uint8_t *h = static_cast<uint8_t *>(gStream.free[c]);
	if (h) gStream.free[c] = *reinterpret_cast<void **>(h + 8);
	else if (gStream.next + block <= gStream.bytes) { h = gStream.va + gStream.next; gStream.next += block; }
	if (h) ++gStream.live; else ++gStream.failures;
	IOSimpleLockUnlock(gStreamLock);
	if (!h) return nullptr;
	*reinterpret_cast<uint32_t *>(h) = c;
	if (bus) *bus = gStream.iova + static_cast<uint64_t>(h + 64 - gStream.va);
	return h + 64;
}

void streamFree(void *p) {
	uint8_t *h = static_cast<uint8_t *>(p) - 64;
	const uint32_t c = *reinterpret_cast<uint32_t *>(h);
	if (c >= kStreamClasses) return;
	IOSimpleLockLock(gStreamLock);
	*reinterpret_cast<void **>(h + 8) = gStream.free[c];
	gStream.free[c] = h;
	--gStream.live;
	IOSimpleLockUnlock(gStreamLock);
}

size_t streamInit(uint8_t *va, uint64_t iova, size_t bytes) {
	uint8_t *cached = nuwa_wifi_dma_cached_alias(va);
	if (cached && bytes >= 2u * kStreamBytes && (gStreamLock = IOSimpleLockAlloc())) {
		gStream.va = cached + (bytes - kStreamBytes);
		gStream.iova = iova + (bytes - kStreamBytes);
		gStream.bytes = kStreamBytes;
		gStream.next = 0;
		gStreamOn = true;
		bytes -= kStreamBytes;
	}
	return bytes;
}

void *pDmaAlloc(size_t n, uint64_t *bus) { return arenaAlloc(n, bus); }
void pDmaFree(size_t, void *p, uint64_t) { if (inStream(p)) streamFree(p); else arenaFree(p); }
uint64_t pDmaMap(void *p, size_t n, int dir) {
	if (inStream(p)) {
		cacheLines(static_cast<const uint8_t *>(p), n, dir != 1);
		return gStream.iova + static_cast<uint64_t>(static_cast<uint8_t *>(p) - gStream.va);
	}
	if (static_cast<uint8_t *>(p) < gArena.va || static_cast<uint8_t *>(p) >= gArena.va + gArena.bytes) return 0;
	return gArena.iova + static_cast<uint64_t>(static_cast<uint8_t *>(p) - gArena.va);
}
void pDmaSync(uint64_t bus, size_t n, int dir) {
	if (busInStream(bus)) { cacheLines(gStream.va + (bus - gStream.iova), n, dir != 1); return; }
	__asm__ volatile("dsb sy" ::: "memory");
}
void pSleep(unsigned ms) { IOSleep(ms); }
void pPoll() {}
void pHalt() { for (;;) IOSleep(1000); }
void *hAlloc(size_t n) {
	uint8_t *p = static_cast<uint8_t *>(IOMallocData(n + 16u));
	if (!p) return nullptr;
	*reinterpret_cast<size_t *>(p) = n + 16u;
	return p + 16;
}
void hFree(void *q) {
	if (!q) return;
	uint8_t *p = static_cast<uint8_t *>(q) - 16;
	IOFreeData(p, *reinterpret_cast<size_t *>(p));
}

bool boardMac(uint8_t m[6]) {
	IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
	OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
	uint64_t seed = 0;
	if (id && id->getLength() >= sizeof(seed)) memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
	OSSafeReleaseNULL(chosen);
	if (!seed) seed = 0x4ACAB8DB00000001ULL;
	uint64_t h = 0xCBF29CE484222325ULL;
	for (unsigned i = 0; i < 8u; ++i) h = (h ^ ((seed >> (8u * i)) & 0xFFu)) * 0x100000001B3ULL;
	for (unsigned i = 0; i < 6u; ++i) m[i] = static_cast<uint8_t>(h >> (8u * i));
	m[0] = static_cast<uint8_t>((m[0] & 0xFEu) | 0x02u);
	return true;
}

void publishMac() {
	uint8_t m[6];
	if (!boardMac(m)) return;
	if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
		if (!chosen->getProperty("mac-address-wifi0")) chosen->setProperty("mac-address-wifi0", m, sizeof(m));
		chosen->release();
	}
	if (IORegistryEntry *wlan = IORegistryEntry::fromPath("/arm-io/wlan", gIODTPlane)) {
		if (!wlan->getProperty("local-mac-address")) wlan->setProperty("local-mac-address", m, sizeof(m));
		wlan->release();
	}
}

int pFwGet(const char *path, const uint8_t **data, size_t *size) {
	const char *base = path;
	for (const char *c = path; *c; ++c) if (*c == '/') base = c + 1;
	if (strcmp(base, "wlan_mac.bin") == 0) {
		static char text[40];
		static size_t len = 0;
		if (!len) {
			uint8_t m[6];
			boardMac(m);
			len = static_cast<size_t>(snprintf(text, sizeof(text), "address=%02x%02x%02x%02x%02x%02x\n",
			                                   m[0], m[1], m[2], m[3], m[4], m[5]));
		}
		*data = reinterpret_cast<const uint8_t *>(text);
		*size = len;
		return 0;
	}
	int rc = (&nuwa_wifi_embedded_fw_get != nullptr) ? nuwa_wifi_embedded_fw_get(base, data, size) : -2;
	if (rc == -2) rc = nuwa_wifi_firmware_get(base, data, size);
	strlcpy(gLastFwName, base, sizeof(gLastFwName));
	__atomic_store_n(&gLastFwRc, rc, __ATOMIC_RELEASE);
	__atomic_store_n(&gLastFwSz, (rc == 0 && size) ? static_cast<uint32_t>(*size) : 0u, __ATOMIC_RELEASE);
	return rc;
}

uint32_t gPcieCap = 0, gMsiCap = 0;
bool findCaps() {
	uint8_t cap = static_cast<uint8_t>(gCfg[0x34 / 4] & 0xFFu);
	for (unsigned guard = 0; cap >= 0x40u && guard < 48u; ++guard) {
		const uint32_t w = gCfg[cap / 4];
		if (static_cast<uint8_t>(w) == 0x10u) gPcieCap = cap;
		if (static_cast<uint8_t>(w) == 0x05u) gMsiCap = cap;
		cap = static_cast<uint8_t>(w >> 8);
	}
	return gPcieCap && gMsiCap;
}

int pCfgRead(int off, int size, uint32_t *v) {
	uint32_t o = static_cast<uint32_t>(off);
	if (o & 0x80000000u) o = gPcieCap + (o & 0x7FFFFFFFu);
	const uint32_t w = gCfg[(o & ~3u) / 4];
	*v = (size == 4) ? w : (size == 2 ? ((w >> ((o & 2u) * 8u)) & 0xFFFFu) : ((w >> ((o & 3u) * 8u)) & 0xFFu));
	return 0;
}

int pCfgWrite(int off, int size, uint32_t v) {
	uint32_t o = static_cast<uint32_t>(off);
	if (o & 0x80000000u) o = gPcieCap + (o & 0x7FFFFFFFu);
	if (size == 4) { gCfg[o / 4] = v; return 0; }
	const unsigned shift = ((size == 2) ? (o & 2u) : (o & 3u)) * 8u;
	const uint32_t mask = ((size == 2) ? 0xFFFFu : 0xFFu) << shift;
	gCfg[(o & ~3u) / 4] = (gCfg[(o & ~3u) / 4] & ~mask) | ((v << shift) & mask);
	return 0;
}

int pMsiTarget(uint32_t *lo, uint32_t *hi, uint32_t *data) {
	*lo = static_cast<uint32_t>(gArena.iova);
	*hi = static_cast<uint32_t>(gArena.iova >> 32);
	*data = 0u;
	return 0;
}

constexpr uint32_t kMsiAddrLo = 0x820u, kMsiAddrHi = 0x824u, kMsiEnable0 = 0x828u, kMsiMask0 = 0x82Cu, kMsiStatus0 = 0x830u, kMsiSpi = 141u;
// PCIe ASPM L1 (from UniXNU-sheng/package/ShengPowerBus.h & WifiProbe.cpp, BSD-2-Clause-Patent)
constexpr uint32_t kRcLinkCap  = 0x7Cu;
constexpr uint32_t kRcLinkCtl  = 0x80u;
constexpr uint32_t kAspmL1Cap  = (1u << 11);
constexpr uint32_t kAspmMask   = 0x3u;
constexpr uint32_t kAspmL1Bit  = 0x2u;
volatile uint32_t gAspmSup = 0, gAspmEn = 0, gAspmCtl = 0;

static inline uint32_t aspmL1Word(uint32_t cur, bool enable) {
	// Mask upper 16 bits (Link Status RW1C bits 30:31) to 0 so 32-bit RMW never clears status bits.
	return ((cur & 0xFFFFu) & ~kAspmMask) | (enable ? kAspmL1Bit : 0u);
}

static int applyWifiAspm(bool enable) {
	if (!gCfg || !gDbi || !gPcieCap || gPcieCap > 0xECu) return -1;
	const uint32_t rcCap = gDbi[kRcLinkCap / 4];
	const uint32_t epCap = gCfg[(gPcieCap + 0x0Cu) / 4];
	const bool sup = ((rcCap & kAspmL1Cap) != 0u) && ((epCap & kAspmL1Cap) != 0u);
	__atomic_store_n(&gAspmSup, sup ? 1u : 0u, __ATOMIC_RELEASE);
	if (enable && !sup) return -3;
	if (enable) {
		// PCIe Base Spec: enable upstream (Root Port) first, then downstream (Endpoint).
		gDbi[kRcLinkCtl / 4] = aspmL1Word(gDbi[kRcLinkCtl / 4], true);
		__asm__ volatile("dsb sy" ::: "memory");
		gCfg[(gPcieCap + 0x10u) / 4] = aspmL1Word(gCfg[(gPcieCap + 0x10u) / 4], true);
		__asm__ volatile("dsb sy" ::: "memory");
	} else {
		// Disable downstream (Endpoint) first, then upstream (Root Port).
		gCfg[(gPcieCap + 0x10u) / 4] = aspmL1Word(gCfg[(gPcieCap + 0x10u) / 4], false);
		__asm__ volatile("dsb sy" ::: "memory");
		gDbi[kRcLinkCtl / 4] = aspmL1Word(gDbi[kRcLinkCtl / 4], false);
		__asm__ volatile("dsb sy" ::: "memory");
	}
	const uint32_t rcCtl = gDbi[kRcLinkCtl / 4] & 0xFFFFu;
	const uint32_t epCtl = gCfg[(gPcieCap + 0x10u) / 4] & 0xFFFFu;
	__atomic_store_n(&gAspmCtl, (rcCtl << 16) | epCtl, __ATOMIC_RELEASE);
	const bool nowOn = ((rcCtl & kAspmL1Bit) != 0u) && ((epCtl & kAspmL1Bit) != 0u);
	__atomic_store_n(&gAspmEn, nowOn ? 1u : 0u, __ATOMIC_RELEASE);
	return 0;
}

volatile uint32_t gMsiCount = 0, gWake = 0, gStartDone = 0;
volatile int32_t gStartRc = -99;
bool gMsiAttached = false;

void wakeWorker() {
	__atomic_store_n(&gWake, 1u, __ATOMIC_RELEASE);
	thread_wakeup(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gWake)));
}

void msiIrq(void *) {
	const uint32_t status = gDbi[kMsiStatus0 / 4];
	if (status) gDbi[kMsiStatus0 / 4] = status;
	gMsiCount = gMsiCount + 1u;
	static uint32_t empty = 0;
	empty = status ? 0u : (empty + 1u);
	if (empty > 100000u) { gDbi[kMsiEnable0 / 4] = 0u; gMsiAttached = false; }
	wakeWorker();
}

int msiAttach() {
	if (!armcpu_spi_attach) return -78;
	gDbi[kMsiAddrLo / 4] = static_cast<uint32_t>(gArena.iova);
	gDbi[kMsiAddrHi / 4] = static_cast<uint32_t>(gArena.iova >> 32);
	gDbi[kMsiMask0 / 4] = 0u;
	gDbi[kMsiEnable0 / 4] = 0xFFFFFFFFu;
	const int rc = armcpu_spi_attach(32u + kMsiSpi, false, msiIrq, nullptr, nullptr, nullptr);
	gMsiAttached = (rc == 0);
	return rc;
}

void workerWait(unsigned ms) {
	if (__atomic_exchange_n(&gWake, 0u, __ATOMIC_ACQ_REL)) return;
	uint64_t deadline = 0;
	clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
	assert_wait_deadline(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gWake)), THREAD_UNINT, deadline);
	if (__atomic_exchange_n(&gWake, 0u, __ATOMIC_ACQ_REL)) {
		clear_wait(current_thread(), THREAD_AWAKENED);
		return;
	}
	(void)thread_block(THREAD_CONTINUE_NULL);
}

struct ControlClient { uint64_t session; uint32_t unit; };
kern_ctl_ref gControlRef = nullptr;
IOLock *gControlLock = nullptr;
ControlClient *gControlClient = nullptr;
volatile int32_t gControlRc = -1;

errno_t controlError(int status) {
	switch (status) {
	case NW_CONTROL_OK: return 0;
	case NW_CONTROL_INVALID: return EINVAL;
	case NW_CONTROL_BUSY: return EWOULDBLOCK;
	case NW_CONTROL_NOT_READY: return ENXIO;
	case NW_CONTROL_AUTH_FAILED: return EACCES;
	case NW_CONTROL_TIMED_OUT: return ETIMEDOUT;
	case NW_CONTROL_UNSUPPORTED: return EOPNOTSUPP;
	case NW_CONTROL_NO_MEMORY: return ENOBUFS;
	case NW_CONTROL_NOT_FOUND: return ENOENT;
	case NW_CONTROL_STALE: return ESTALE;
	default: return EIO;
	}
}

extern "C" void nuwa_wifi_net_on_control_attached(void) __attribute__((weak_import));

errno_t controlConnect(kern_ctl_ref, sockaddr_ctl *address, void **information) {
	auto *owner = static_cast<ControlClient *>(IOMallocData(sizeof(ControlClient)));
	if (!owner) return ENOMEM;
	const int status = nw_wifi_control_attach(&owner->session);
	if (status) { IOFreeData(owner, sizeof(*owner)); return controlError(status); }
	owner->unit = address->sc_unit;
	IOLockLock(gControlLock); gControlClient = owner; IOLockUnlock(gControlLock);
	*information = owner;
	if (&nuwa_wifi_net_on_control_attached != nullptr) nuwa_wifi_net_on_control_attached();
	return 0;
}

errno_t controlDisconnect(kern_ctl_ref, uint32_t, void *information) {
	if (!information) return 0;
	auto *owner = static_cast<ControlClient *>(information);
	nw_wifi_control_detach(owner->session);
	IOLockLock(gControlLock); if (gControlClient == owner) gControlClient = nullptr; IOLockUnlock(gControlLock);
	IOFreeData(owner, sizeof(*owner));
	return 0;
}

int controlReadMbuf(void *source, void *destination, size_t length) {
	return mbuf_copydata(static_cast<mbuf_t>(source), 0, length, destination);
}

errno_t controlReceive(kern_ctl_ref, uint32_t, void *information, mbuf_t packet, int) {
	auto *owner = static_cast<ControlClient *>(information);
	const int status = nw_wifi_control_receive(owner->session, mbuf_pkthdr_len(packet), controlReadMbuf, packet);
	mbuf_freem(packet);
	return controlError(status);
}

void controlReceived(kern_ctl_ref, uint32_t, void *information, int) {
	nw_wifi_control_writable(static_cast<ControlClient *>(information)->session);
}

errno_t controlGetOption(kern_ctl_ref, uint32_t, void *information, int option, void *bytes, size_t *length) {
	if (option != NW_CONTROL_GET_SESSION) return ENOPROTOOPT;
	if (!length) return EINVAL;
	if (!bytes || *length < sizeof(uint64_t)) { *length = sizeof(uint64_t); return EMSGSIZE; }
	const uint64_t session = static_cast<ControlClient *>(information)->session;
	memcpy(bytes, &session, sizeof(session));
	*length = sizeof(session);
	return 0;
}

int controlSend(void *, uint64_t session, const void *bytes, size_t length) {
	IOLockLock(gControlLock);
	const bool active = gControlClient && gControlClient->session == session;
	const uint32_t unit = active ? gControlClient->unit : 0u;
	IOLockUnlock(gControlLock);
	if (!active) return NW_CONTROL_SEND_CLOSED;
	const errno_t result = ctl_enqueuedata(gControlRef, unit, const_cast<void *>(bytes), length, CTL_DATA_EOR);
	if (!result) return NW_CONTROL_SEND_OK;
	if (result == ENOBUFS || result == EWOULDBLOCK) return NW_CONTROL_SEND_AGAIN;
	return NW_CONTROL_SEND_CLOSED;
}

void controlWake(void *) { wakeWorker(); }

int controlStart() {
	if (gControlRef) return 0;
	if (!gControlLock) gControlLock = IOLockAlloc();
	if (!gControlLock) return ENOMEM;
	kern_ctl_reg registration{};
	snprintf(registration.ctl_name, sizeof(registration.ctl_name), "%s", NW_CONTROL_NAME);
	registration.ctl_flags = CTL_FLAG_PRIVILEGED | CTL_FLAG_REG_EXTENDED;
	registration.ctl_sendsize = 256 * 1024;
	registration.ctl_recvsize = 512 * 1024;
	registration.ctl_connect = controlConnect;
	registration.ctl_disconnect = controlDisconnect;
	registration.ctl_send = controlReceive;
	registration.ctl_getopt = controlGetOption;
	registration.ctl_rcvd = controlReceived;
	const errno_t result = ctl_register(&registration, &gControlRef);
	if (result) return result;
	const nw_control_transport transport{ nullptr, controlSend, controlWake };
	const int status = nw_wifi_control_transport_set(&transport);
	if (status) { ctl_deregister(gControlRef); gControlRef = nullptr; return controlError(status); }
	return 0;
}

bool netStart() {
	struct nw_wifi_status status;
	nw_wifi_status_get(&status);
	void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	if (!handle) { nwLog(3, "wifi: network classes: no module handle"); return false; }
	nuwa_wifi_net_static_init();
	const OSReturn r = OSMetaClass::postModLoad(handle);
	if (r) { nwLog(3, "wifi: network classes not registered: %d", static_cast<int>(r)); return false; }
	nuwa_wifi_net_start(status.mac);
	return true;
}

}  // namespace

// Required by Ath12kWifiLegacy nw_net.c alloc_skb()
extern "C" void *fuxi_wifi_dma_alloc_stream(size_t n, uint64_t *bus) {
	if (gStreamOn) {
		if (void *p = streamAlloc(n, bus)) return p;
	}
	return arenaAlloc(n, bus);
}

extern "C" void nuwa_wifi_wake(void) { wakeWorker(); }
extern "C" int nuwa_wifi_file(const char *, const uint8_t **, size_t *) { return -1; }
extern "C" void native_wifi_logf(int level, const char *fmt, ...) {
	char line[180];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	pLog(level, line);
}
extern "C" void nuwa_wifi_publish_mac(void) { publishMac(); }

extern "C" void nuwa_wifi_nw_diag(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	uint32_t mhiSt = 0, ee = 0xFFFFFFFFu;
	if (gBar && gCfg && gCfg[0] == 0x110717CBu && (gCfg[1] & 2u)) {
		mhiSt = gBar[0x48 / 4];
		const uint32_t bhi = gBar[0x28 / 4];
		if (bhi >= 0x100u && bhi < 0x1000u && !(bhi & 3u)) {
			ee = gBar[(bhi + 0x28u) / 4];
		}
	}
	char hist[96];
	size_t ho = 0;
	const uint32_t hp = __atomic_load_n(&nuwa_wifi_net_hist_pos, __ATOMIC_RELAXED);
	const uint32_t hn = hp < 8u ? hp : 8u;
	for (uint32_t i = 0; i < hn && ho + 12u < sizeof(hist); ++i) {
		const uint32_t p = __atomic_load_n(&nuwa_wifi_net_hist[(hp - hn + i) & 7u], __ATOMIC_RELAXED);
		if (i) hist[ho++] = ',';
		ho += static_cast<size_t>(snprintf(hist + ho, sizeof(hist) - ho, "%u%c%u",
		                                   (p >> 16) & 0xFFFFu, (p & 0x8000u) ? 's' : 'g', (p >> 7) & 0xFFu));
	}
	hist[ho] = '\0';
	const uint32_t dpTx = (&nuwa_wifi_dp_stats != nullptr) ? __atomic_load_n(&nuwa_wifi_dp_stats[0], __ATOMIC_RELAXED) : 0u;
	const uint32_t dpRx = (&nuwa_wifi_dp_stats != nullptr) ? __atomic_load_n(&nuwa_wifi_dp_stats[1], __ATOMIC_RELAXED) : 0u;
	const uint32_t dpDo = (&nuwa_wifi_dp_stats != nullptr) ? __atomic_load_n(&nuwa_wifi_dp_stats[2], __ATOMIC_RELAXED) : 0u;
	const uint32_t dpDi = (&nuwa_wifi_dp_stats != nullptr) ? __atomic_load_n(&nuwa_wifi_dp_stats[3], __ATOMIC_RELAXED) : 0u;
	const uint32_t ip4 = (&nuwa_wifi_ip4_be != nullptr) ? __atomic_load_n(&nuwa_wifi_ip4_be, __ATOMIC_ACQUIRE) : 0u;
	const uint8_t *ipb = reinterpret_cast<const uint8_t *>(&ip4);
	struct nw_control_stats cstat{};
	nw_wifi_control_stats_get(&cstat);
	snprintf(buf, cap, "mhi=%x ee=%x flt=%x aspm=%u/%u/%x ctl=sess:%llu/conn:%llu/disc:%llu dma_fail=%u dp=%u/%u/%u/%u ip=%u.%u.%u.%u net=%u/%u/%u/%u[%s] log=[%.24s]",
	         mhiSt, ee, gFault ? static_cast<unsigned>(*gFault) : 0u,
	         __atomic_load_n(&gAspmEn, __ATOMIC_RELAXED),
	         __atomic_load_n(&gAspmSup, __ATOMIC_RELAXED),
	         __atomic_load_n(&gAspmCtl, __ATOMIC_RELAXED),
	         static_cast<unsigned long long>(cstat.active_session ? 1ULL : 0ULL),
	         static_cast<unsigned long long>(cstat.connections),
	         static_cast<unsigned long long>(cstat.disconnections),
	         gArena.failures,
	         dpTx, dpRx, dpDo, dpDi, ipb[0], ipb[1], ipb[2], ipb[3],
	         __atomic_load_n(&nuwa_wifi_net_stats[0], __ATOMIC_RELAXED),
	         __atomic_load_n(&nuwa_wifi_net_stats[1], __ATOMIC_RELAXED),
	         __atomic_load_n(&nuwa_wifi_net_stats[2], __ATOMIC_RELAXED),
	         __atomic_load_n(&nuwa_wifi_net_stats[3], __ATOMIC_RELAXED),
	         hist, gLastNwLog);
}

extern "C" void nuwa_wifi_scan_now(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	const uint32_t before = nw_wifi_stats.scans;
	(void)nw_wifi_scan(nullptr, 0);
	wakeWorker();
	for (unsigned i = 0; i < 60u && nw_wifi_stats.scans == before; ++i) IOSleep(100);
	const int n = nw_wifi_bss_count();
	size_t off = static_cast<size_t>(snprintf(buf, cap, "WIFI_SCAN_NOW bss=%d scans=%u\r\n", n, nw_wifi_stats.scans));
	for (int i = 0; i < n && i < 16 && off + 88u < cap; ++i) {
		struct nw_bss_info b{};
		if (nw_wifi_bss_get(i, &b) != 0) continue;
		char ssid[33];
		const size_t sl = b.ssid_len <= 32u ? b.ssid_len : 32u;
		memcpy(ssid, b.ssid, sl);
		ssid[sl] = '\0';
		const char *sec = (b.caps & 0x0010u) ? "WPA" : "OPEN";
		for (size_t p = 0; p + 2u <= b.ie_len; ) {
			const uint8_t eid = b.ie[p], elen = b.ie[p + 1u];
			if (p + 2u + elen > b.ie_len) break;
			if (eid == 48u && elen >= 8u) {
				sec = "WPA2";
				for (size_t q = p + 2u; q + 4u <= p + 2u + elen; ++q) {
					if (b.ie[q] == 0x00u && b.ie[q + 1u] == 0x0fu && b.ie[q + 2u] == 0xacu && b.ie[q + 3u] == 0x08u) {
						sec = "WPA3";
						break;
					}
				}
			}
			p += 2u + elen;
		}
		off += static_cast<size_t>(snprintf(buf + off, cap - off,
		    "  [%02d] %uMHz %ddBm %s ie=%u bssid=%02x:%02x:%02x:%02x:%02x:%02x ssid=%s\r\n",
		    i, b.freq_mhz, static_cast<int>(b.signal_dbm), sec, static_cast<unsigned>(b.ie_len),
		    b.bssid[0], b.bssid[1], b.bssid[2], b.bssid[3], b.bssid[4], b.bssid[5], ssid));
	}
}

extern "C" void nuwa_wifi_nw_status(uint32_t *outStart, int32_t *outRc, uint32_t *outStage,
                                    uint32_t *outScans, uint32_t *outBss, uint32_t *outMsi, int32_t *outErr) {
	if (outStart) *outStart = __atomic_load_n(&gStartDone, __ATOMIC_RELAXED);
	if (outRc)    *outRc    = __atomic_load_n(&gStartRc, __ATOMIC_RELAXED);
	if (outStage) *outStage = nw_wifi_stats.stage;
	if (outScans) *outScans = nw_wifi_stats.scans;
	if (outBss)   *outBss   = nw_wifi_stats.bss_seen;
	if (outMsi)   *outMsi   = __atomic_load_n(&gMsiCount, __ATOMIC_RELAXED);
	if (outErr)   *outErr   = nw_wifi_stats.last_err;
}

extern "C" void nuwa_wifi_nw_run(volatile uint32_t *bar, size_t barBytes,
                                 volatile uint32_t *cfg, volatile uint32_t *dbi,
                                 uint8_t *va, uint64_t iova, size_t bytes,
                                 volatile uint32_t *fault, volatile uint64_t *far) {
	gCfg = cfg; gDbi = dbi; gBar = bar; gFault = fault; gFar = far;
	if (!arenaInit(va, iova, streamInit(va, iova, bytes))) { gStartRc = -20; return; }
	if (!findCaps()) { gStartRc = -21; return; }
	publishMac();
	static const struct lx_platform plat = {
		pNow, pSleep, pPoll, pLog, pHalt, hAlloc, hFree, pDmaAlloc, pDmaFree, pDmaMap, pDmaSync, pFwGet,
		pNowNs, pBootNs, pBusyDelayUs, _disable_preemption, _enable_preemption
	};
	nw_wifi_set_platform(&plat);
	const int ctlRc = controlStart();
	__atomic_store_n(&gControlRc, ctlRc, __ATOMIC_RELEASE);
	nwLog(ctlRc ? 3 : 5, "wifi: control socket %s rc=%d", NW_CONTROL_NAME, ctlRc);
	static struct nw_board board;
	board.bar = const_cast<uint32_t *>(bar);
	board.bar_len = barBytes;
	board.device_id = static_cast<uint16_t>(gCfg[0] >> 16);
	board.msi_cap = static_cast<uint16_t>(gMsiCap);
	board.irq_base = 1000;
	board.cfg_read = pCfgRead;
	board.cfg_write = pCfgWrite;
	board.msi_target = pMsiTarget;
	board.map_phys = nullptr;
	board.diagnostics = 0u;
	board.pci_mrrs = 512u;

	const int r = nw_wifi_start(&plat, &board);
	__atomic_store_n(&gStartRc, r, __ATOMIC_RELEASE);
	__atomic_store_n(&gStartDone, 1u, __ATOMIC_RELEASE);
	nwLog(r ? 3 : 5, "wifi: nw_wifi_start rc=%d stage=%u", r, nw_wifi_stats.stage);
	if (r) for (;;) IOSleep(1000);

	(void)msiAttach();
	bool netDone = false;
	uint64_t sliceStarted = pNow();
	for (;;) {
		const int busy = nw_wifi_step();
		if (netDone) nuwa_wifi_net_flush_rx();
		if (!netDone && nw_wifi_stats.stage >= 4u) {
			netDone = true;
			unsigned aspmArg = 1u;
			(void)PE_parse_boot_argn("wifi-aspm", &aspmArg, sizeof(aspmArg));
			if (aspmArg != 0u) {
				const int arc = applyWifiAspm(true);
				nwLog(5, "wifi: ASPM L1 enable rc=%d en=%u sup=%u ctl=%08x",
				      arc, gAspmEn, gAspmSup, gAspmCtl);
			}
			nwLog(5, "wifi: network side %s", netStart() ? "started" : "failed");
		}
		if (!busy) {
			if (gMsiAttached) workerWait(10u);
			else IOSleep(1);
			sliceStarted = pNow();
		} else {
			const uint64_t now = pNow();
			if (now - sliceStarted >= 2ULL) {
				thread_yield_to_preemption();
				sliceStarted = pNow();
			}
		}
	}
}
