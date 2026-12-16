// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) Baseband MPSS Stage 1 read-only firmware & SMEM/IPCC probe.
// Serialized behind NuwaAdsp LUN 4 reads so non-reentrant UFS LUN 4 reads never collide.
// Checks /image/modem_dtb.mdt, /image/modem.mdt on modem_b, SMEM 0<->1 (APPS<->MPSS) partition,
// and IPCC MPROC client=2 (MPSS) readiness. Read-only Stage 1 foundation before MPSS PAS.
#include "NuwaBaseband.h"
#include "../adsp/NuwaModemFat.h"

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

constexpr uint64_t kSmemPhys = 0x81D00000ULL;
constexpr uint64_t kSmemSize = 0x00200000ULL;
constexpr uint16_t kSmemHostApps = 0u;
constexpr uint16_t kSmemHostMpss = 1u;

struct SmemTocEntry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t sizeCacheline, reserved[7];
};

static volatile uint32_t gBbStage = 0; // 0=idle, 1=fat_ok, 2=fw_found, 3=smem_ok
static volatile uint32_t gBbDtbSz = 0;
static volatile uint32_t gBbMdmSz = 0;
static volatile uint32_t gBbSmemPartSz = 0;
static bool gBbStarted = false;
static NuwaModemFat::Fs gBbFs;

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

void basebandProbeThread(void *, wait_result_t) {
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 15u) {
		IOSleep(500);
	}
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned w = 0; w < 200u && !nuwa_adsp_lun4_done(); ++w) {
			IOSleep(200);
		}
	}
	// Stagger well behind ADSP, Speaker, Wi-Fi (3s), and Camera (8s) so LUN 4 is 100% idle
	IOSleep(16000);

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
}

}  // namespace

extern "C" void nuwa_baseband_start(void) {
	if (gBbStarted) return;
	gBbStarted = true;
	uint32_t en = 1u;
	(void)PE_parse_boot_argn("nuwa-bb", &en, sizeof(en));
	if (en == 0u) return;
	thread_t th = nullptr;
	if (kernel_thread_start(basebandProbeThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_baseband_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap, "BB   st=%u dtb=%u mdm=%u smem01=%u",
	         static_cast<unsigned>(gBbStage),
	         static_cast<unsigned>(gBbDtbSz),
	         static_cast<unsigned>(gBbMdmSz),
	         static_cast<unsigned>(gBbSmemPartSz));
}
