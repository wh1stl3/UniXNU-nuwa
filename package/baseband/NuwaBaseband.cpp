// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) Baseband MPSS Stage 1 read-only firmware & SMEM/IPCC probe.
// Serialized behind NuwaAdsp LUN 4 reads so non-reentrant UFS LUN 4 reads never collide.
// Checks /image/modem_dtb.mdt, /image/modem.mdt on modem_b, SMEM 0<->1 (APPS<->MPSS) partition,
// and IPCC MPROC client=2 (MPSS) readiness. Read-only Stage 1 foundation before MPSS PAS.
#include "NuwaBaseband.h"
#include "../adsp/NuwaModemFat.h"
#include "../common/NuwaRpmhVrm.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
extern volatile uint32_t native_legacy_swapstat[16];
int native_ufs_read_lun_blocks(uint8_t lun, uint64_t lba, uint32_t blocks, void *dst);
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
}

namespace {

constexpr uint64_t kSmemPhys        = 0x81D00000ULL;
constexpr uint64_t kSmemSize        = 0x00200000ULL;
constexpr uint64_t kAopQmpPhys      = 0x0C300000ULL;
constexpr uint64_t kAopQmpSize      = 0x00000400ULL;
constexpr uint64_t kIpccPhys        = 0x00408000ULL;
constexpr uint64_t kIpccSize        = 0x00001000ULL;
constexpr uint32_t kIpccSendDoorbell = 0x0Cu;
constexpr uint32_t kIpccClientAop   = 0u;
constexpr uint16_t kSmemHostApps    = 0u;
constexpr uint16_t kSmemHostMpss    = 1u;
constexpr uint64_t kMpssDtbPhys        = 0x9B000000ULL; // q6_mpss_dtb_region@9b000000 (nuwa live.dts)
constexpr uint64_t kMpssDtbSize        = 0x00080000ULL; // 512 KiB
constexpr uint64_t kMpssScratchSize    = 0x00010000ULL; // 64 KiB metadata scratch
constexpr uint32_t kPasIdMpssDtb       = 0x26u;         // 38 (sm8550_mpss_resource.dtb_pas_id)
constexpr uint32_t kPasIdMpss          = 4u;            // sm8550_mpss_resource.pas_id

struct SmemTocEntry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t sizeCacheline, reserved[7];
};

struct Elf32Ehdr {
	uint8_t  e_ident[16];
	uint16_t e_type, e_machine;
	uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
	uint16_t e_ehsize, e_phentsize, e_phnum;
};

struct Elf32Phdr {
	uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
};

struct ScmRes { int64_t a0; uint64_t a1; };

static inline ScmRes bbScmSmc(uint32_t fid, uint32_t arginfo,
                              uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
	uint64_t first = fid, a6 = 0;
	for (unsigned resume = 0, busy = 0; resume < 10000u;) {
		register uint64_t x0 __asm__("x0") = first;
		register uint64_t x1 __asm__("x1") = arginfo;
		register uint64_t x2 __asm__("x2") = a0;
		register uint64_t x3 __asm__("x3") = a1;
		register uint64_t x4 __asm__("x4") = a2;
		register uint64_t x5 __asm__("x5") = a3;
		register uint64_t x6 __asm__("x6") = a6;
		register uint64_t x7 __asm__("x7") = 0;
		__asm__ volatile("smc #0"
		                 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
		                 :
		                 : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
		if (x0 == 1ULL) { first = 1ULL; a6 = x6; ++resume; continue; }
		if (static_cast<int64_t>(x0) == -12 && busy++ < 20u) { first = fid; a6 = 0; IOSleep(30); continue; }
		return {static_cast<int64_t>(x0), x1};
	}
	return {-1000, 0};
}

static inline int64_t bbScmErr(ScmRes r) { return r.a0 ? r.a0 : static_cast<int64_t>(r.a1); }

static void bbCacheClean(const void *va, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(va) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(va) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

static volatile uint32_t gBbStage = 0; // 0=idle, 1=fat, 2=fw, 3=smem, 4=dtb_pas, 5=mdm_init
static volatile uint32_t gBbDtbSz = 0;
static volatile uint32_t gBbMdmSz = 0;
static volatile uint32_t gBbSmemPartSz = 0;
static volatile int32_t  gBbDtbRc = -1;
static volatile int32_t  gBbMdmInitRc = -1;
static volatile uint32_t gBbMdmSpanMb = 0;
static volatile uint32_t gBbArcOk = 0;
static volatile int32_t  gBbQmpRc = -1;
static volatile uint64_t gBbLastPa = 0;
static bool gBbStarted = false;
static NuwaModemFat::Fs gBbFs;

bool bbVoteArc(uintptr_t rsc, uint32_t resAddr, uint32_t level) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	constexpr uint32_t kTcsOff = 0x0D00u, kTcsStride = 672u;
	const uintptr_t tb = rsc + kTcsOff;
	unsigned tcs = 3u;
	uintptr_t t = 0;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * kTcsStride;
		if (nuwa_rpmh::rd32(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;
	nuwa_rpmh::wr32(t, 0x2Cu, 0u);
	nuwa_rpmh::wr32(t, 0x20u, 0u);
	uint32_t ctrl = nuwa_rpmh::rd32(t, 0x24u);
	nuwa_rpmh::wr32(t, 0x24u, ctrl & ~(1u << 24));
	nuwa_rpmh::wr32(t, 0x24u, ctrl & ~((1u << 24) | (1u << 16)));
	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	nuwa_rpmh::wr32(t, 0x34u, msgId);
	nuwa_rpmh::wr32(t, 0x38u, resAddr);
	nuwa_rpmh::wr32(t, 0x3Cu, level);
	nuwa_rpmh::wr32(t, 0x20u, 1u);
	nuwa_rpmh::wr32(t, 0x2Cu, 1u);
	nuwa_rpmh::wr32(tb, 0x00u, nuwa_rpmh::rd32(tb, 0x00u) | (1u << tcs));
	nuwa_rpmh::wr32(tb, 0x08u, 1u << tcs);
	nuwa_rpmh::wr32(t, 0x24u, 1u << 16);
	nuwa_rpmh::wr32(t, 0x24u, (1u << 16) | (1u << 24));
	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (nuwa_rpmh::rd32(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	ctrl = nuwa_rpmh::rd32(t, 0x24u);
	nuwa_rpmh::wr32(t, 0x24u, ctrl & ~(1u << 24));
	nuwa_rpmh::wr32(t, 0x24u, ctrl & ~((1u << 24) | (1u << 16)));
	nuwa_rpmh::wr32(t, 0x2Cu, 0u);
	nuwa_rpmh::wr32(t, 0x20u, 0u);
	nuwa_rpmh::wr32(tb, 0x08u, 1u << tcs);
	return ok;
}

bool bbUfsLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) != 0;
}

uint32_t findSmemAppsMpssSize(const uint8_t *smemVa) {
	const uint8_t *toc = smemVa + kSmemSize - 4096u;
	if (NuwaModemFat::rdLe32(toc) != 0x434F5424u) return 0u; // "$TOC"
	const uint32_t n = NuwaModemFat::rdLe32(toc + 8u);
	if (n > 64u) return 0u;
	const SmemTocEntry *ents = reinterpret_cast<const SmemTocEntry *>(toc + 32u);
	for (uint32_t i = 0; i < n; ++i) {
		const bool match = (ents[i].host0 == kSmemHostApps && ents[i].host1 == kSmemHostMpss) ||
		                   (ents[i].host0 == kSmemHostMpss && ents[i].host1 == kSmemHostApps);
		if (match && ents[i].offset < kSmemSize && ents[i].size <= kSmemSize - ents[i].offset) {
			return ents[i].size;
		}
	}
	return 0u;
}

// Load <prefix>.mdt and, if split (no embedded hash segment), append the hash phdr (<prefix>.bNN)
// matching Linux drivers/soc/qcom/mdt_loader.c qcom_mdt_read_metadata().
uint32_t loadMdtWithHash(NuwaModemFat::Fs &fs, const char *prefix, uint8_t *buf, uint32_t maxSz) {
	char name[32];
	snprintf(name, sizeof(name), "%s.mdt", prefix);
	memset(buf, 0, maxSz);
	const uint32_t mdtSz = fs.readFile(name, buf, maxSz);
	if (mdtSz < sizeof(Elf32Ehdr)) return 0u;
	const auto *eh = reinterpret_cast<const Elf32Ehdr *>(buf);
	if (eh->e_ident[0] != 0x7Fu || eh->e_ident[1] != 'E' || eh->e_phnum == 0u || eh->e_phnum > 96u ||
	    eh->e_phentsize != sizeof(Elf32Phdr) || eh->e_phoff > mdtSz ||
	    uint64_t(eh->e_phnum) * sizeof(Elf32Phdr) > mdtSz - eh->e_phoff) {
		return mdtSz;
	}
	const uint32_t ehdrPhdrSz = eh->e_ehsize + static_cast<uint32_t>(eh->e_phnum) * eh->e_phentsize;
	if (mdtSz > ehdrPhdrSz) return mdtSz; // Hash segment already embedded in .mdt
	const auto *ph = reinterpret_cast<const Elf32Phdr *>(buf + eh->e_phoff);
	for (uint16_t i = 0; i < eh->e_phnum; ++i) {
		if ((ph[i].p_flags & (7u << 24)) == (2u << 24) && ph[i].p_filesz > 0u) {
			if (ehdrPhdrSz + ph[i].p_filesz > maxSz) return 0u;
			snprintf(name, sizeof(name), "%s.b%02u", prefix, static_cast<unsigned>(i));
			if (fs.readFile(name, buf + ehdrPhdrSz, ph[i].p_filesz) != ph[i].p_filesz) return 0u;
			return ehdrPhdrSz + ph[i].p_filesz;
		}
	}
	return mdtSz;
}

int bootMpssDtbPas(NuwaModemFat::Fs &fs) {
	IOBufferMemoryDescriptor *mdtDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, kMpssScratchSize, 0xFFFFFFF000ULL);
	if (!mdtDesc) return -10;
	uint8_t *mdtBuf = static_cast<uint8_t *>(mdtDesc->getBytesNoCopy());
	if (!mdtBuf) { mdtDesc->release(); return -11; }
	const uint32_t mdtSz = loadMdtWithHash(fs, "modem_dtb", mdtBuf, static_cast<uint32_t>(kMpssScratchSize));
	if (mdtSz < sizeof(Elf32Ehdr)) { mdtDesc->release(); return -13; }
	IOByteCount segLen = 0;
	const addr64_t mdtPhys = mdtDesc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!mdtPhys || segLen < mdtSz) { mdtDesc->release(); return -13; }
	__atomic_store_n(&gBbLastPa, static_cast<uint64_t>(mdtPhys), __ATOMIC_RELEASE);
	bbCacheClean(mdtBuf, (mdtSz + 0xFFFu) & ~0xFFFu);

	int64_t rc = bbScmErr(bbScmSmc(0x42000201u, 0x82u, kPasIdMpssDtb, mdtPhys, 0, 0));
	if (rc != 0) { mdtDesc->release(); return static_cast<int>(rc); }

	const auto *eh = reinterpret_cast<const Elf32Ehdr *>(mdtBuf);
	if (eh->e_ident[0] != 0x7Fu || eh->e_ident[1] != 'E' || eh->e_phnum == 0u || eh->e_phnum > 64u ||
	    eh->e_phentsize != sizeof(Elf32Phdr) || eh->e_phoff > mdtSz ||
	    uint64_t(eh->e_phnum) * sizeof(Elf32Phdr) > mdtSz - eh->e_phoff) {
		mdtDesc->release(); return -14;
	}
	uint64_t minPa = ~0ULL, maxPa = 0ULL;
	const auto *ph = reinterpret_cast<const Elf32Phdr *>(mdtBuf + eh->e_phoff);
	for (uint16_t i = 0; i < eh->e_phnum; ++i) {
		if (ph[i].p_type != 1u || ph[i].p_memsz == 0u) continue;
		if ((ph[i].p_flags & (7u << 24)) == (2u << 24)) continue;
		if (ph[i].p_paddr < minPa) minPa = ph[i].p_paddr;
		const uint64_t end = uint64_t(ph[i].p_paddr) + ph[i].p_memsz;
		if (end > maxPa) maxPa = end;
	}
	if (minPa >= maxPa || (maxPa - minPa) > kMpssDtbSize) { mdtDesc->release(); return -15; }
	const uint64_t loadSpan = (maxPa - minPa + 0xFFFULL) & ~0xFFFULL;

	rc = bbScmErr(bbScmSmc(0x42000202u, 0x03u, kPasIdMpssDtb, kMpssDtbPhys, loadSpan, 0));
	if (rc != 0) { mdtDesc->release(); return static_cast<int>(rc); }

	IODeviceMemory *pilMem = IODeviceMemory::withRange(kMpssDtbPhys, kMpssDtbSize);
	IOMemoryMap *pilMap = pilMem ? pilMem->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
	if (pilMem) pilMem->release();
	if (!pilMap) { mdtDesc->release(); return -16; }
	uint8_t *pilVa = reinterpret_cast<uint8_t *>(pilMap->getVirtualAddress());
	char name[32];
	for (uint16_t i = 0; i < eh->e_phnum; ++i) {
		if (ph[i].p_type != 1u || ph[i].p_memsz == 0u) continue;
		if ((ph[i].p_flags & (7u << 24)) == (2u << 24)) continue;
		const uint64_t rel = uint64_t(ph[i].p_paddr) - minPa;
		if (ph[i].p_filesz > ph[i].p_memsz || rel + ph[i].p_memsz > kMpssDtbSize) {
			pilMap->release(); mdtDesc->release(); return -17;
		}
		if (ph[i].p_filesz > 0u) {
			snprintf(name, sizeof(name), "modem_dtb.b%02u", static_cast<unsigned>(i));
			if (fs.readFile(name, pilVa + rel, ph[i].p_filesz) != ph[i].p_filesz) {
				pilMap->release(); mdtDesc->release(); return -100 - static_cast<int>(i);
			}
		}
		if (ph[i].p_memsz > ph[i].p_filesz) {
			memset(pilVa + rel + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
	pilMap->release();

	rc = bbScmErr(bbScmSmc(0x42000205u, 0x01u, kPasIdMpssDtb, 0, 0, 0));
	mdtDesc->release();
	return static_cast<int>(rc);
}

int initMpssImageMetadata(NuwaModemFat::Fs &fs, uint32_t *outSpanMb) {
	IOBufferMemoryDescriptor *mdtDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, kMpssScratchSize, 0xFFFFFFF000ULL);
	if (!mdtDesc) return -10;
	uint8_t *mdtBuf = static_cast<uint8_t *>(mdtDesc->getBytesNoCopy());
	if (!mdtBuf) { mdtDesc->release(); return -11; }
	const uint32_t mdtSz = loadMdtWithHash(fs, "modem", mdtBuf, static_cast<uint32_t>(kMpssScratchSize));
	if (mdtSz < sizeof(Elf32Ehdr)) { mdtDesc->release(); return -13; }
	IOByteCount segLen = 0;
	const addr64_t mdtPhys = mdtDesc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!mdtPhys || segLen < mdtSz) { mdtDesc->release(); return -13; }
	__atomic_store_n(&gBbLastPa, static_cast<uint64_t>(mdtPhys), __ATOMIC_RELEASE);
	bbCacheClean(mdtBuf, (mdtSz + 0xFFFu) & ~0xFFFu);

	const auto *eh = reinterpret_cast<const Elf32Ehdr *>(mdtBuf);
	if (eh->e_ident[0] == 0x7Fu && eh->e_ident[1] == 'E' && eh->e_phnum > 0u && eh->e_phnum <= 96u &&
	    eh->e_phentsize == sizeof(Elf32Phdr) && eh->e_phoff <= mdtSz &&
	    uint64_t(eh->e_phnum) * sizeof(Elf32Phdr) <= mdtSz - eh->e_phoff) {
		uint64_t minPa = ~0ULL, maxPa = 0ULL;
		const auto *ph = reinterpret_cast<const Elf32Phdr *>(mdtBuf + eh->e_phoff);
		for (uint16_t i = 0; i < eh->e_phnum; ++i) {
			if (ph[i].p_type != 1u || ph[i].p_memsz == 0u) continue;
			if ((ph[i].p_flags & (7u << 24)) == (2u << 24)) continue;
			if (ph[i].p_paddr < minPa) minPa = ph[i].p_paddr;
			const uint64_t end = uint64_t(ph[i].p_paddr) + ph[i].p_memsz;
			if (end > maxPa) maxPa = end;
		}
		if (minPa < maxPa && outSpanMb) {
			*outSpanMb = static_cast<uint32_t>((maxPa - minPa) >> 20);
		}
	}
	int64_t rc = bbScmErr(bbScmSmc(0x42000201u, 0x82u, kPasIdMpss, mdtPhys, 0, 0));
	mdtDesc->release();
	return static_cast<int>(rc);
}

int sendAopQmpModemOn() {
	IODeviceMemory *im = IODeviceMemory::withRange(kIpccPhys, kIpccSize);
	IOMemoryMap *imap = im ? im->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (im) im->release();
	if (!imap) return -1;
	IODeviceMemory *qm = IODeviceMemory::withRange(kAopQmpPhys, kAopQmpSize);
	IOMemoryMap *qmap = qm ? qm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (qm) qm->release();
	if (!qmap) { imap->release(); return -2; }
	volatile uint32_t *ipcc = reinterpret_cast<volatile uint32_t *>(imap->getVirtualAddress());
	volatile uint32_t *qmp  = reinterpret_cast<volatile uint32_t *>(qmap->getVirtualAddress());
	int rc = -3;
	if (qmp[0] == 0x4D41494Cu) { // "MAIL"
		static const char kMsg[] = "{class: image, res: load_state, name: modem, val: on}";
		const uint32_t len = (static_cast<uint32_t>(sizeof(kMsg)) + 3u) & ~3u;
		const uint32_t mboxSize = qmp[0x34u / 4u];
		const uint32_t mboxOff  = qmp[0x38u / 4u];
		if ((mboxOff & 3u) == 0u && mboxOff >= 0x40u && mboxOff + 4u + len <= kAopQmpSize && len <= mboxSize) {
			uint8_t padded[96] = {};
			memcpy(padded, kMsg, sizeof(kMsg));
			volatile uint32_t *mbox = qmp + (mboxOff / 4u);
			for (unsigned i = 0; i < 1000u && mbox[0] != 0u; ++i) IODelay(50);
			for (uint32_t w = 0; w < len / 4u; ++w) {
				uint32_t v = 0;
				memcpy(&v, padded + w * 4u, 4u);
				mbox[1u + w] = v;
			}
			__asm__ volatile("dsb sy" ::: "memory");
			mbox[0] = len;
			__asm__ volatile("dsb sy" ::: "memory");
			ipcc[kIpccSendDoorbell / 4u] = (kIpccClientAop << 16) | 0u;
			__asm__ volatile("dsb sy" ::: "memory");
			for (unsigned i = 0; i < 2000u && mbox[0] != 0u; ++i) IODelay(100);
			rc = (mbox[0] == 0u) ? 0 : -4;
			if (rc != 0) { mbox[0] = 0u; __asm__ volatile("dsb sy" ::: "memory"); }
		} else {
			rc = -5;
		}
	}
	qmap->release();
	imap->release();
	return rc;
}

void basebandProbeThread(void *, wait_result_t) {
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 15u) {
		IOSleep(500);
	}
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned w = 0; w < 200u && !nuwa_adsp_lun4_done(); ++w) {
			IOSleep(200);
		}
	}
	// Stagger cleanly behind ADSP & Wi-Fi LUN 4 reads
	IOSleep(9000);

	bool mounted = gBbFs.mountFromGpt(bbUfsLun4Read, nullptr, "modem_b");
	if (!mounted) mounted = gBbFs.mountFromGpt(bbUfsLun4Read, nullptr, "modem_a");
	if (!mounted) return;
	gBbStage = 1u;

	uint16_t clus = 0;
	uint32_t sz = 0;
	if (gBbFs.findInImage("modem_dtb.mdt", &clus, &sz)) gBbDtbSz = sz;
	if (gBbFs.findInImage("modem.mdt", &clus, &sz)) gBbMdmSz = sz;
	if (gBbDtbSz > 0u || gBbMdmSz > 0u) gBbStage = 2u;

	IODeviceMemory *smemMem = IODeviceMemory::withRange(kSmemPhys, kSmemSize);
	IOMemoryMap *smemMap = smemMem ? smemMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (smemMem) smemMem->release();
	if (smemMap) {
		const uint8_t *va = reinterpret_cast<const uint8_t *>(smemMap->getVirtualAddress());
		const uint32_t psz = va ? findSmemAppsMpssSize(va) : 0u;
		gBbSmemPartSz = psz;
		if (psz > 0u) gBbStage = 3u;
		smemMap->release();
	}

	// Vote cx.lvl + mss.lvl (ARC corner 6) via RPMh RSC DRV2 before MPSS PAS
	{
		IODeviceMemory *cm = IODeviceMemory::withRange(nuwa_rpmh::kCmdDbPhys, nuwa_rpmh::kCmdDbSize);
		IOMemoryMap *cmap = cm ? cm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (cm) cm->release();
		IODeviceMemory *rm = IODeviceMemory::withRange(nuwa_rpmh::kRscDrv2Phys, nuwa_rpmh::kRscDrv2Size);
		IOMemoryMap *rmap = rm ? rm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (rm) rm->release();
		if (cmap && rmap) {
			const auto *cdb = reinterpret_cast<const volatile uint8_t *>(cmap->getVirtualAddress());
			const uintptr_t rsc = static_cast<uintptr_t>(rmap->getVirtualAddress());
			uint32_t addr = 0u, mask = 0u;
			if (nuwa_rpmh::cmdDbFind(cdb, "cx.lvl", addr) && bbVoteArc(rsc, addr, 6u)) mask |= 1u;
			if (nuwa_rpmh::cmdDbFind(cdb, "mss.lvl", addr) && bbVoteArc(rsc, addr, 6u)) mask |= 2u;
			if (nuwa_rpmh::cmdDbFind(cdb, "mx.lvl", addr) && bbVoteArc(rsc, addr, 6u)) mask |= 4u;
			// Probe QCOM_SCM_PIL_PAS_IS_SUPPORTED (0x42000207, arginfo=1) for DTB (0x26) & MPSS (4)
			const ScmRes supDtb = bbScmSmc(0x42000207u, 0x01u, kPasIdMpssDtb, 0, 0, 0);
			if (supDtb.a0 == 0 && supDtb.a1 != 0) mask |= 0x10u;
			const ScmRes supMdm = bbScmSmc(0x42000207u, 0x01u, kPasIdMpss, 0, 0, 0);
			if (supMdm.a0 == 0 && supMdm.a1 != 0) mask |= 0x20u;
			__atomic_store_n(&gBbArcOk, mask, __ATOMIC_RELEASE);
		}
		if (rmap) rmap->release();
		if (cmap) cmap->release();
	}

	// Send AOP QMP load_state=modem ON (matching live.dts:9754 qcom,signal-aop & sm8550_mpss_resource)
	__atomic_store_n(&gBbQmpRc, sendAopQmpModemOn(), __ATOMIC_RELEASE);

	// Stage 1b: Authenticate & boot modem_dtb (PAS 0x26 -> 0x9B000000) and verify modem.mdt TZ signature (PAS 4)
	if (gBbDtbSz > 0u) {
		const int dtbRc = bootMpssDtbPas(gBbFs);
		__atomic_store_n(&gBbDtbRc, dtbRc, __ATOMIC_RELEASE);
		if (dtbRc == 0) gBbStage = 4u;
	}
	if (gBbMdmSz > 0u) {
		uint32_t spanMb = 0u;
		const int mdmRc = initMpssImageMetadata(gBbFs, &spanMb);
		__atomic_store_n(&gBbMdmSpanMb, spanMb, __ATOMIC_RELEASE);
		__atomic_store_n(&gBbMdmInitRc, mdmRc, __ATOMIC_RELEASE);
		if (mdmRc == 0 && gBbStage == 4u) gBbStage = 5u;
	}
}

}  // namespace

extern "C" void nuwa_baseband_start(void) {
	if (gBbStarted) return;
	gBbStarted = true;
	uint32_t en = 0u; /* Stage 2: default OFF (no cellular); explicit nuwa-bb=1 opts in */
	(void)PE_parse_boot_argn("nuwa-bb", &en, sizeof(en));
	if (en == 0u) return;
	thread_t th = nullptr;
	if (kernel_thread_start(basebandProbeThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_baseband_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap, "BB   st=%u dtb=%u(rc=%d) mdm=%u(rc=%d,span=%uMB) smem01=%u arc=%u qmp=%d pa=%llx",
	         static_cast<unsigned>(gBbStage),
	         static_cast<unsigned>(gBbDtbSz),
	         static_cast<int>(__atomic_load_n(&gBbDtbRc, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(gBbMdmSz),
	         static_cast<int>(__atomic_load_n(&gBbMdmInitRc, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gBbMdmSpanMb, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(gBbSmemPartSz),
	         static_cast<unsigned>(__atomic_load_n(&gBbArcOk, __ATOMIC_RELAXED)),
	         static_cast<int>(__atomic_load_n(&gBbQmpRc, __ATOMIC_RELAXED)),
	         static_cast<unsigned long long>(__atomic_load_n(&gBbLastPa, __ATOMIC_RELAXED)));
}
