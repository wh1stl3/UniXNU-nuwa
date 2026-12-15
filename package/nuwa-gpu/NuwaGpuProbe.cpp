/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "ShengGmuCommandDb.h"
#include "ShengGmuCommandDbSource.h"
#include "NuwaGmuVotesSource.h"
#include "NuwaGmuSource.h"
#include "NuwaGpuSmmuSource.h"

extern "C" {
extern char boot_progress_ext[8][48];
extern char boot_progress_ext_wide[2][112];
void nuwa_gpu_probe_install(void);
}

namespace {

constexpr uint64_t kNuwaCmdDbPhys = NUWA_GMU_COMMAND_DB_BASE;
constexpr size_t kNuwaCmdDbBytes = SHENG_GMU_COMMAND_DB_BYTES; /* 0x20000 */

/* Verified mainline Linux SM8550 GCC & GPUCC offsets */
constexpr uint64_t kGccBase = 0x00100000ULL;
constexpr size_t kGccSize = 0x80000u;
constexpr uint32_t kGccGpuCfgAhbCbcr = 0x71004u;

constexpr uint64_t kGpuccBase = 0x03d90000ULL;
constexpr size_t kGpuccSize = 0xa000u;
constexpr uint32_t kGpuccHlos1VoteSmmuCbcr = 0x7000u;
constexpr uint32_t kGpuccCxoAonCbcr = 0x9004u;
constexpr uint32_t kGpuccDemetCbcr = 0x900cu;
constexpr uint32_t kGpuccCxGdscr = 0x9108u;
constexpr uint32_t kGpuccAhbCbcr = 0x911cu;
constexpr uint32_t kGpuccCxGmuCbcr = 0x913cu;
constexpr uint32_t kGpuccCxoCbcr = 0x9144u;

/* KGSL-SMMU & GMU windows from NuwaGpuSmmuSource.h / NuwaGmuSource.h */
constexpr uint64_t kKgslSmmuBase = 0x03da0000ULL;
constexpr size_t kKgslSmmuSize = 0x40000u;
constexpr uint64_t kGmuCoreBase = 0x03d6a000ULL;
constexpr size_t kGmuCoreSize = 0x35000u;
constexpr uint64_t kRsccBase = 0x03d50000ULL;
constexpr size_t kRsccSize = 0x10000u;
constexpr uint64_t kCxMiscBase = 0x03d9e000ULL;
constexpr size_t kCxMiscSize = 0x1000u;

static inline uint32_t mmioRead32(volatile uint8_t *base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void mmioWrite32(volatile uint8_t *base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
}

static uint32_t readLe32(const uint8_t *p) {
	return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
	       (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static uint16_t readLe16(const uint8_t *p) {
	return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

static void auxMaxLevel(const ShengGmuAux &aux, uint16_t *outMax) {
	uint16_t hi = 0;
	for (size_t off = 0; off + 2 <= aux.bytes; off += 2) {
		uint16_t v = readLe16(aux.data + off);
		if (v > hi) {
			hi = v;
		}
	}
	*outMax = hi;
}

static void publishExt(unsigned slot, const char *msg) {
	if (slot >= 8u) {
		return;
	}
	size_t n = strlen(msg);
	if (n > 47u) {
		n = 47u;
	}
	memcpy(boot_progress_ext[slot], msg, n);
	boot_progress_ext[slot][n] = '\0';
}

static void publishWide(unsigned slot, const char *msg) {
	if (slot >= 2u) {
		return;
	}
	size_t n = strlen(msg);
	if (n > 111u) {
		n = 111u;
	}
	memcpy(boot_progress_ext_wide[slot], msg, n);
	boot_progress_ext_wide[slot][n] = '\0';
}

static bool enableCbcr(volatile uint8_t *base, uint32_t off, uint32_t *outVal) {
	uint32_t v = mmioRead32(base, off);
	if ((v & 1u) == 0u) {
		mmioWrite32(base, off, v | 1u);
	}
	v = mmioRead32(base, off);
	if ((v & (1u << 1)) != 0u) {
		/* Hardware clock gating (HW_CTL, bit 1): CLK_OFF stays 1 while bus is idle. */
		IODelay(20);
		if (outVal) *outVal = mmioRead32(base, off);
		return true;
	}
	for (unsigned i = 0; i < 500u; ++i) {
		v = mmioRead32(base, off);
		if ((v & (1u << 31)) == 0u) {
			if (outVal) *outVal = v;
			return true;
		}
		IODelay(10);
	}
	if (outVal) *outVal = v;
	return false;
}

static bool enableGdsc(volatile uint8_t *base, uint32_t off, uint32_t *outVal) {
	uint32_t v = mmioRead32(base, off);
	if ((v & 1u) != 0u) {
		mmioWrite32(base, off, v & ~1u);
	}
	for (unsigned i = 0; i < 1000u; ++i) {
		v = mmioRead32(base, off);
		if ((v & (1u << 31)) != 0u) {
			if (outVal) *outVal = v;
			return true;
		}
		IODelay(10);
	}
	if (outVal) *outVal = v;
	return false;
}

static void probeCommandDb() {
	IODeviceMemory *mem = IODeviceMemory::withRange(kNuwaCmdDbPhys, kNuwaCmdDbBytes);
	if (!mem) {
		publishExt(4, "cmd-db: IODeviceMemory failed");
		return;
	}
	IOMemoryMap *map = mem->map(kIOMapInhibitCache | kIOMapReadOnly);
	if (!map || !map->getVirtualAddress() || map->getLength() < kNuwaCmdDbBytes) {
		if (map) map->release();
		mem->release();
		publishExt(4, "cmd-db: map failed");
		return;
	}

	uint8_t *snap = static_cast<uint8_t *>(IOMalloc(kNuwaCmdDbBytes));
	if (!snap) {
		map->release();
		mem->release();
		publishExt(4, "cmd-db: IOMalloc failed");
		return;
	}

	const volatile uint8_t *src = reinterpret_cast<const volatile uint8_t *>(map->getVirtualAddress());
	for (size_t i = 0; i < kNuwaCmdDbBytes; ++i) {
		snap[i] = src[i];
	}
	map->release();
	mem->release();

	const uint32_t ver = readLe32(snap + 0);
	const uint32_t magic = readLe32(snap + 4);

	ShengGmuVoteInputs inputs;
	memset(&inputs, 0, sizeof(inputs));
	inputs.chip_id = NUWA_GMU_VOTES_CHIP_ID;
	inputs.enable_acd = 0;
	inputs.enable_ifpc = 0;

	const ShengGmuDbStatus dbSt = ShengGmuCommandDbInputs(
	    snap, kNuwaCmdDbBytes, NUWA_GMU_COMMAND_DB_EXPECTED_VERSION, &inputs);
	AdrenoHfiStartupConfig cfg;
	memset(&cfg, 0, sizeof(cfg));
	int voteSt = -1;
	if (dbSt == ShengGmuDbSuccess) {
		voteSt = static_cast<int>(ShengGmuBuildStartup(&inputs, &cfg));
	}

	char row3[48];
	snprintf(row3, sizeof(row3), "cmdb v=%x m=%x db=%d vs=%d gx=%u",
	         ver, magic, static_cast<int>(dbSt), voteSt, inputs.gmxc_present);
	publishExt(4, row3);

	if (dbSt == ShengGmuDbSuccess) {
		uint16_t gfxHi = 0, mxHi = 0, cxHi = 0, gxHi = 0;
		auxMaxLevel(inputs.gfx, &gfxHi);
		auxMaxLevel(inputs.mx, &mxHi);
		auxMaxLevel(inputs.cx, &cxHi);
		if (inputs.gmxc_present) {
			auxMaxLevel(inputs.gmxc, &gxHi);
		}
		char row4[48];
		snprintf(row4, sizeof(row4), "lvl g=%zu/%x m=%zu/%x c=%zu/%x x=%zu/%x",
		         inputs.gfx.bytes, gfxHi, inputs.mx.bytes, mxHi,
		         inputs.cx.bytes, cxHi, inputs.gmxc.bytes, gxHi);
		publishExt(5, row4);

		char wide0[112];
		snprintf(wide0, sizeof(wide0),
		         "bcm SH0=%x(%zu) MC0=%x(%zu) ACV=%x(%zu) CN0=%x opp=%u/%u bw=%u",
		         inputs.sh0.address, inputs.sh0.aux.bytes,
		         inputs.mc0.address, inputs.mc0.aux.bytes,
		         inputs.acv.address, inputs.acv.aux.bytes,
		         inputs.cn0_address, cfg.gpu_count, cfg.gmu_count, cfg.bandwidth_count);
		publishWide(0, wide0);
		IOLog("nuwa-gpu-probe: %s | %s | %s\n", row3, row4, wide0);
	} else {
		IOLog("nuwa-gpu-probe: %s\n", row3);
	}

	IOFree(snap, kNuwaCmdDbBytes);
}

static void probeSmmuAndGmu() {
	/* 1. Enable GCC_GPU_CFG_AHB_CLK before touching GPUCC. */
	IODeviceMemory *gccMem = IODeviceMemory::withRange(kGccBase, kGccSize);
	if (!gccMem) {
		publishExt(6, "gcc: mem failed");
		return;
	}
	IOMemoryMap *gccMap = gccMem->map(kIOMapInhibitCache);
	if (!gccMap || !gccMap->getVirtualAddress() || gccMap->getLength() < kGccSize) {
		if (gccMap) gccMap->release();
		gccMem->release();
		publishExt(6, "gcc: map failed");
		return;
	}
	volatile uint8_t *gcc = reinterpret_cast<volatile uint8_t *>(gccMap->getVirtualAddress());
	uint32_t ahbVal = 0;
	bool gccOk = enableCbcr(gcc, kGccGpuCfgAhbCbcr, &ahbVal);
	gccMap->release();
	gccMem->release();
	if (!gccOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gcc ahb fail v=%x", ahbVal);
		publishExt(6, msg);
		return;
	}

	/* 2. Enable GPUCC CX GDSC + GMU/AHB/SMMU clocks before touching SMMU/GMU. */
	IODeviceMemory *gpuccMem = IODeviceMemory::withRange(kGpuccBase, kGpuccSize);
	if (!gpuccMem) {
		publishExt(6, "gpucc: mem failed");
		return;
	}
	IOMemoryMap *gpuccMap = gpuccMem->map(kIOMapInhibitCache);
	if (!gpuccMap || !gpuccMap->getVirtualAddress() || gpuccMap->getLength() < kGpuccSize) {
		if (gpuccMap) gpuccMap->release();
		gpuccMem->release();
		publishExt(6, "gpucc: map failed");
		return;
	}
	volatile uint8_t *gpucc = reinterpret_cast<volatile uint8_t *>(gpuccMap->getVirtualAddress());
	uint32_t vCxoAon = 0, vDemet = 0, vGdsc = 0, vAhb = 0, vGmu = 0, vCxo = 0, vSmmu = 0;
	(void)enableCbcr(gpucc, kGpuccCxoAonCbcr, &vCxoAon);
	(void)enableCbcr(gpucc, kGpuccDemetCbcr, &vDemet);
	bool gdscOk = enableGdsc(gpucc, kGpuccCxGdscr, &vGdsc);
	(void)enableCbcr(gpucc, kGpuccAhbCbcr, &vAhb);
	bool gmuClkOk = enableCbcr(gpucc, kGpuccCxGmuCbcr, &vGmu);
	(void)enableCbcr(gpucc, kGpuccCxoCbcr, &vCxo);
	bool smmuClkOk = enableCbcr(gpucc, kGpuccHlos1VoteSmmuCbcr, &vSmmu);
	gpuccMap->release();
	gpuccMem->release();

	if (!gdscOk || !smmuClkOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gpucc fail gd=%x sm=%x gm=%x", vGdsc, vSmmu, vGmu);
		publishExt(6, msg);
		IOLog("nuwa-gpu-probe: %s (ahb=%x cxo=%x)\n", msg, vAhb, vCxo);
		return;
	}

	/* 3. Read-only KGSL-SMMU (0x03da0000) snapshot. */
	IODeviceMemory *smmuMem = IODeviceMemory::withRange(kKgslSmmuBase, kKgslSmmuSize);
	IOMemoryMap *smmuMap = smmuMem ? smmuMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
	if (!smmuMap || !smmuMap->getVirtualAddress() || smmuMap->getLength() < kKgslSmmuSize) {
		if (smmuMap) smmuMap->release();
		if (smmuMem) smmuMem->release();
		publishExt(6, "smmu: map failed");
		return;
	}
	volatile uint8_t *smmu = reinterpret_cast<volatile uint8_t *>(smmuMap->getVirtualAddress());
	const uint32_t scr0 = mmioRead32(smmu, 0x00u);
	const uint32_t idr0 = mmioRead32(smmu, 0x20u);
	const uint32_t idr1 = mmioRead32(smmu, 0x24u);
	const uint32_t idr2 = mmioRead32(smmu, 0x28u);
	const uint32_t gfsr = mmioRead32(smmu, 0x48u);

	const unsigned numSmrg = idr0 & 0xffu;
	const unsigned exids = (idr0 >> 8) & 1u;
	const unsigned numCb = idr1 & 0xffu;
	const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
	const uint32_t pageBytes = 1u << pageShift;
	const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
	const uint32_t cbBase = numPages * pageBytes;

	unsigned freeSmr = 0;
	uint32_t usedCbMask = 0;
	char sidInfo[40];
	size_t sidPos = 0;
	sidInfo[0] = '\0';
	for (unsigned i = 0; i < numSmrg && i < 128u; ++i) {
		const uint32_t smr = mmioRead32(smmu, 0x800u + 4u * i);
		const uint32_t s2cr = mmioRead32(smmu, 0xc00u + 4u * i);
		const bool valid = exids ? ((s2cr & (1u << 10)) != 0u) : ((smr & (1u << 31)) != 0u);
		if (!valid) {
			freeSmr++;
		} else {
			const unsigned sid = smr & 0x7fffu;
			const unsigned cb = s2cr & 0xffu;
			if (cb < 32u) {
				usedCbMask |= (1u << cb);
			}
			if (sid <= 7u && sidPos + 8u < sizeof(sidInfo)) {
				int w = snprintf(sidInfo + sidPos, sizeof(sidInfo) - sidPos, "%u:%u ", sid, cb);
				if (w > 0) sidPos += static_cast<size_t>(w);
			}
		}
	}

	uint32_t activeCbMask = 0;
	unsigned freeCb = 0;
	for (unsigned b = 0; b < numCb && b < 32u; ++b) {
		const uint32_t cbOff = cbBase + b * pageBytes;
		if (cbOff + 0x4u <= kKgslSmmuSize) {
			const uint32_t sctlr = mmioRead32(smmu, cbOff);
			if (sctlr & 1u) {
				activeCbMask |= (1u << b);
			}
		}
		if (((usedCbMask | activeCbMask) & (1u << b)) == 0u) {
			freeCb++;
		}
	}
	smmuMap->release();
	smmuMem->release();

	char row5[48];
	snprintf(row5, sizeof(row5), "smmu cr0=%x id0=%x id1=%x gf=%x", scr0, idr0, idr1, gfsr);
	publishExt(6, row5);

	/* 4. Read-only GMU / RSCC / CX_MISC preflight. */
	uint32_t cm3Rst = 0xdeadbeefu, tcmRet = 0xdeadbeefu, rsccBusy = 0xdeadbeefu, hfiSt = 0xdeadbeefu;
	if (gmuClkOk) {
		IODeviceMemory *gmuMem = IODeviceMemory::withRange(kGmuCoreBase, kGmuCoreSize);
		IOMemoryMap *gmuMap = gmuMem ? gmuMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (gmuMap && gmuMap->getVirtualAddress() && gmuMap->getLength() >= kGmuCoreSize) {
			volatile uint8_t *gmu = reinterpret_cast<volatile uint8_t *>(gmuMap->getVirtualAddress());
			cm3Rst = mmioRead32(gmu, 0x1f800u * 4u - 0x6a000u);
			hfiSt = mmioRead32(gmu, 0x1f980u * 4u - 0x6a000u);
		}
		if (gmuMap) gmuMap->release();
		if (gmuMem) gmuMem->release();

		IODeviceMemory *cxMem = IODeviceMemory::withRange(kCxMiscBase, kCxMiscSize);
		IOMemoryMap *cxMap = cxMem ? cxMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (cxMap && cxMap->getVirtualAddress() && cxMap->getLength() >= kCxMiscSize) {
			volatile uint8_t *cx = reinterpret_cast<volatile uint8_t *>(cxMap->getVirtualAddress());
			tcmRet = mmioRead32(cx, 0x39u * 4u);
		}
		if (cxMap) cxMap->release();
		if (cxMem) cxMem->release();

		IODeviceMemory *rsccMem = IODeviceMemory::withRange(kRsccBase, kRsccSize);
		IOMemoryMap *rsccMap = rsccMem ? rsccMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (rsccMap && rsccMap->getVirtualAddress() && rsccMap->getLength() >= kRsccSize) {
			volatile uint8_t *rscc = reinterpret_cast<volatile uint8_t *>(rsccMap->getVirtualAddress());
			rsccBusy = mmioRead32(rscc, 0x101u * 4u);
		}
		if (rsccMap) rsccMap->release();
		if (rsccMem) rsccMem->release();
	}

	char row6[48];
	snprintf(row6, sizeof(row6), "gmu rst=%x ret=%x rsc=%x hfi=%x", cm3Rst, tcmRet, rsccBusy, hfiSt);
	publishExt(7, row6);

	char wide1[112];
	snprintf(wide1, sizeof(wide1),
	         "smmu smr=%u/%u cb=%u/%u used=%x act=%x id2=%x sids=[%s]",
	         freeSmr, numSmrg, freeCb, numCb, usedCbMask, activeCbMask, idr2, sidInfo);
	publishWide(1, wide1);
	IOLog("nuwa-gpu-probe2: %s | %s | %s\n", row5, row6, wide1);
}

}  // namespace

extern "C" void nuwa_gpu_probe_install(void) {
	uint32_t mode = 0;
	if (!PE_parse_boot_argn("nuwa-gpu-probe", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	probeCommandDb();
	if (mode >= 2u) {
		probeSmmuAndGmu();
	}
}
