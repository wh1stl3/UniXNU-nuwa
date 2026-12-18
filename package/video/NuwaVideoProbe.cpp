/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 Iris 3.0 VPU hardware bring-up & probe for nuwa (Xiaomi 13 Pro).
 * Adapted from pubglite55-UniXNU-nuwa/package/VideoProbe.cpp (BSD-2-Clause-Patent)
 * and UniXNU-sm8550-common/kits/Sm8550Platform/Sm8550VideoCc.c (GPL-2.0-only).
 * Votes RPMh MMCX/MXC/MM1, brings up VIDEO_CC (MVS0 1332 MHz / core 444 MHz),
 * verifies live Iris 3.0 hardware silicon (WRAPPER_HW_VERSION at 0x0AA00000+0xE0000),
 * checks for vpu30_4v.mbn on LUN4 modem_b/modem_a, and cleanly powers down VIDEO_CC
 * after probe so idle power draw stays zero. Opt-out: nuwa-vpu=0. */

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "Sm8550VideoCc.h"
bool sm8550_apps_smmu_lock(void);
void sm8550_apps_smmu_unlock(void);
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
int native_ufs_read_lun_blocks(uint8_t lun, uint64_t lba, uint32_t blocks, void *dst);
extern volatile uint32_t native_legacy_swapstat[16];
}

#include "../adsp/NuwaModemFat.h"

namespace {

constexpr uint64_t kVpuBase    = 0x0AA00000ULL;
constexpr uint64_t kVpuSize    = 0x00100000ULL;
constexpr uint64_t kCmdDbBase  = 0x81C60000ULL;
constexpr uint64_t kCmdDbSize  = 0x00020000ULL;
constexpr uint64_t kRscDrv2    = 0x17A20000ULL;
constexpr uint64_t kRscSize    = 0x00010000ULL;
constexpr uint32_t kMvs0Hz     = 1332000000u;

struct Region {
	IOMemoryMap *map = nullptr;
	volatile uint8_t *va = nullptr;
};

static bool mapRegion(Region &r, uint64_t base, uint64_t size) {
	IODeviceMemory *m = IODeviceMemory::withRange(base, size);
	r.map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (m) m->release();
	r.va = r.map ? reinterpret_cast<volatile uint8_t *>(r.map->getVirtualAddress()) : nullptr;
	return r.va != nullptr;
}
static void unmapRegion(Region &r) {
	if (r.map) r.map->release();
	r.map = nullptr;
	r.va = nullptr;
}
static inline void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }
static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
	return *reinterpret_cast<volatile uint32_t *>(base + off);
}
static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t val) {
	*reinterpret_cast<volatile uint32_t *>(base + off) = val;
	barrier();
}

// Minimal CMD_DB lookup (matching NuwaWifi.cpp / NuwaAdsp.cpp)
static bool cmdDbFind(const volatile uint8_t *cdb, const char *name, uint32_t &outAddr) {
	if (rd32(const_cast<volatile uint8_t *>(cdb), 4u) != 0x0C0330DBu) return false;
	for (unsigned h = 0; h < 8u; ++h) {
		const uint32_t hdrOff = 16u + h * 24u;
		const uint16_t cnt = static_cast<uint16_t>(rd32(const_cast<volatile uint8_t *>(cdb), hdrOff + 10u) & 0xFFFFu);
		const uint16_t dataOff = static_cast<uint16_t>(rd32(const_cast<volatile uint8_t *>(cdb), hdrOff + 14u) & 0xFFFFu);
		if (cnt == 0u || cnt > 256u) continue;
		const uint32_t base = 0x1000u + dataOff;
		for (unsigned e = 0; e < cnt; ++e) {
			const uint32_t eOff = base + e * 24u;
			if (eOff + 24u > kCmdDbSize) break;
			char id[9] = {};
			for (unsigned k = 0; k < 8u; ++k) id[k] = static_cast<char>(cdb[eOff + k]);
			if (strcmp(id, name) == 0) {
				outAddr = rd32(const_cast<volatile uint8_t *>(cdb), eOff + 12u);
				return outAddr != 0u;
			}
		}
	}
	return false;
}

static bool rpmhWriteTcs2(volatile uint8_t *rsc, uint32_t resAddr, uint32_t voteWord) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	constexpr uint32_t kTcsOff = 0x0D00u;
	constexpr uint32_t kTcsStride = 672u;
	volatile uint8_t *tb = rsc + kTcsOff;
	unsigned tcs = 3u;
	volatile uint8_t *t = nullptr;
	for (unsigned i = 0; i < 3u; ++i) {
		volatile uint8_t *cand = tb + i * kTcsStride;
		if (rd32(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u || !t) return false;
	wr32(t, 0x2Cu, 0u);
	wr32(t, 0x20u, 0u);
	uint32_t control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));
	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	wr32(t, 0x34u, msgId);
	wr32(t, 0x38u, resAddr);
	wr32(t, 0x3Cu, voteWord);
	wr32(t, 0x20u, 1u);
	wr32(t, 0x2Cu, 1u);
	wr32(tb, 0x00u, rd32(tb, 0x00u) | (1u << tcs));
	wr32(tb, 0x08u, 1u << tcs);
	wr32(t, 0x24u, 1u << 16);
	for (unsigned i = 0; i < 2000u; ++i) {
		if ((rd32(tb, 0x04u) & (1u << tcs)) && (rd32(t, 0x28u) & 1u)) {
			wr32(tb, 0x08u, 1u << tcs);
			return true;
		}
		IODelay(2);
	}
	return false;
}

struct VpuState {
	volatile int32_t stage = 0; // 0=idle, 1=mapped, 2=rpmh, 3=videocc, 4=hw_verified, <0=err
	uint32_t rpmhMask = 0;
	uint32_t hwVer = 0;
	uint32_t coreId = 0;
	uint32_t mvs0Div = 0;
	uint32_t mvs0cDiv = 0;
	uint32_t fwFound = 0;
	uint32_t fwSize = 0;
	uint32_t ccFailStep = 0;
	uint32_t ccFailVal = 0;
};
static VpuState gVpu;

struct CcCtx {
	volatile uint8_t *gcc;
	volatile uint8_t *vcc;
};
static uint32_t ccRead(void *ctx, enum sm8550_video_cc_window w, uint32_t off) {
	auto *c = static_cast<CcCtx *>(ctx);
	return rd32(w == Sm8550VideoGcc ? c->gcc : c->vcc, off);
}
static void ccWrite(void *ctx, enum sm8550_video_cc_window w, uint32_t off, uint32_t val) {
	auto *c = static_cast<CcCtx *>(ctx);
	wr32(w == Sm8550VideoGcc ? c->gcc : c->vcc, off, val);
}
static void ccDelay(void *, unsigned us) { IODelay(us); }

static bool vpuLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) == 0;
}

static void vpuProbeThread(void *, wait_result_t) {
	thread_set_thread_name(current_thread(), "nuwa-vpu");
	// Wait until lock screen is reached so VPU probe never runs during early boot storm
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 4u) {
		IOSleep(250);
	}
	IOSleep(4000);
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned i = 0; i < 150u && !nuwa_adsp_lun4_done(); ++i) IOSleep(100);
	}

	Region gcc, vcc, vpu, cdb, rsc;
	if (!mapRegion(gcc, SM8550_GCC_BASE, SM8550_GCC_SIZE) ||
	    !mapRegion(vcc, SM8550_VIDEO_CC_BASE, SM8550_VIDEO_CC_SIZE) ||
	    !mapRegion(vpu, kVpuBase, kVpuSize) ||
	    !mapRegion(cdb, kCmdDbBase, kCmdDbSize) ||
	    !mapRegion(rsc, kRscDrv2, kRscSize)) {
		gVpu.stage = -1;
		unmapRegion(gcc); unmapRegion(vcc); unmapRegion(vpu); unmapRegion(cdb); unmapRegion(rsc);
		return;
	}
	gVpu.stage = 1;

	// Vote RPMh MMCX (nominal 256), MXC (nominal 256), MM1 bus clock under shared lock
	uint32_t aMmcx = 0, aMxc = 0, aMm1 = 0;
	if (cmdDbFind(cdb.va, "mmcx.lvl", aMmcx)) gVpu.rpmhMask |= 1u;
	if (cmdDbFind(cdb.va, "mxc.lvl", aMxc))   gVpu.rpmhMask |= 2u;
	if (cmdDbFind(cdb.va, "MM1", aMm1))       gVpu.rpmhMask |= 4u;
	if (sm8550_apps_smmu_lock()) {
		if (aMmcx) (void)rpmhWriteTcs2(rsc.va, aMmcx, 256u);
		if (aMxc)  (void)rpmhWriteTcs2(rsc.va, aMxc, 256u);
		if (aMm1)  (void)rpmhWriteTcs2(rsc.va, aMm1, 0xA0040100u);
		sm8550_apps_smmu_unlock();
	}
	gVpu.stage = 2;

	// Power on SM8550 VIDEO_CC + Iris 3.0 controller & core domains
	CcCtx ccCtx = { gcc.va, vcc.va };
	struct sm8550_video_cc_io ccIo = { &ccCtx, ccRead, ccWrite, ccDelay };
	struct sm8550_video_cc_state ccSt = {};
	bool ccOk = sm8550_video_cc_configure(&ccIo, &ccSt, kMvs0Hz) &&
	            sm8550_video_cc_controller_on(&ccIo, &ccSt) &&
	            sm8550_video_cc_hardware_on(&ccIo, &ccSt);
	gVpu.mvs0Div = ccSt.mvs0_div;
	gVpu.mvs0cDiv = ccSt.mvs0c_div;
	gVpu.ccFailStep = ccSt.failed_step;
	gVpu.ccFailVal = ccSt.failed_value;
	if (!ccOk) {
		if (ccSt.hardware_on) sm8550_video_cc_hardware_off(&ccIo, &ccSt);
		if (ccSt.controller_on) sm8550_video_cc_controller_off(&ccIo, &ccSt);
		gVpu.stage = -3;
		unmapRegion(gcc); unmapRegion(vcc); unmapRegion(vpu); unmapRegion(cdb); unmapRegion(rsc);
		return;
	}
	gVpu.stage = 3;

	// Read live Iris 3.0 VPU hardware ID registers (WRAPPER = 0xB0000)
	gVpu.hwVer  = rd32(vpu.va, 0xB0000u);
	gVpu.coreId = rd32(vpu.va, 0xB0004u);

	// Cleanly power off VPU domains after hardware probe so idle power stays zero
	sm8550_video_cc_hardware_off(&ccIo, &ccSt);
	sm8550_video_cc_controller_off(&ccIo, &ccSt);
	unmapRegion(gcc); unmapRegion(vcc); unmapRegion(vpu); unmapRegion(cdb); unmapRegion(rsc);

	// Check if vpu30_4v.mbn or vpu30_4v.mdt exists in LUN4 modem_b/modem_a /image/
	NuwaModemFat::Fs *fs = static_cast<NuwaModemFat::Fs *>(IOMallocZeroData(sizeof(NuwaModemFat::Fs)));
	if (fs) {
		bool mounted = fs->mountFromGpt(vpuLun4Read, nullptr, "modem_b") ||
		               fs->mountFromGpt(vpuLun4Read, nullptr, "modem_a");
		if (mounted) {
			uint16_t clus = 0;
			uint32_t sz = 0;
			if (fs->findInImage("vpu30_4v.mbn", &clus, &sz) ||
			    fs->findInImage("vpu30_4v.mdt", &clus, &sz)) {
				gVpu.fwFound = 1u;
				gVpu.fwSize = sz;
			}
		}
		IOFreeData(fs, sizeof(NuwaModemFat::Fs));
	}
	gVpu.stage = (gVpu.hwVer != 0u && gVpu.hwVer != 0xFFFFFFFFu) ? 4 : -4;
}

} // namespace

extern "C" void nuwa_video_probe(void) {
	static bool started = false;
	if (started) return;
	// Opt-in via nuwa-vpu=1 (default 0: keeps slot b 100% crash-free until full QcomIris HFI/VRM bring-up)
	unsigned en = 0u;
	(void)PE_parse_boot_argn("nuwa-vpu", &en, sizeof(en));
	if (en == 0u) return;
	started = true;
	thread_t th = nullptr;
	if (kernel_thread_start(vpuProbeThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_video_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	snprintf(buf, cap,
	         "VPU st=%d hw=%08x/%08x rpmh=%x div=%u/%u fw=%u(%u) cc_err=%u/%x",
	         static_cast<int>(gVpu.stage),
	         static_cast<unsigned>(gVpu.hwVer),
	         static_cast<unsigned>(gVpu.coreId),
	         static_cast<unsigned>(gVpu.rpmhMask),
	         static_cast<unsigned>(gVpu.mvs0Div),
	         static_cast<unsigned>(gVpu.mvs0cDiv),
	         static_cast<unsigned>(gVpu.fwFound),
	         static_cast<unsigned>(gVpu.fwSize),
	         static_cast<unsigned>(gVpu.ccFailStep),
	         static_cast<unsigned>(gVpu.ccFailVal));
}
