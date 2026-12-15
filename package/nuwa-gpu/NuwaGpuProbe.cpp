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
#include "ShengGmu.h"
#include "NuwaGmuVotesSource.h"
#include "NuwaGmuSource.h"
#include "NuwaGpuSmmuSource.h"
#include "NativeAdrenoFirmware.h"
#include "NativeAdrenoGmuContext.h"
#include "NativeAdrenoGmuPlatform.h"
#include "NativeAdrenoGpuContext.h"
#include "NativeAdrenoKernelTime.h"

extern "C" {
extern char boot_progress_ext[8][48];
extern char boot_progress_ext_wide[2][112];
extern const uint8_t native_adreno_firmware_image[];
extern const uint64_t native_adreno_firmware_image_size;
extern const uint8_t native_adreno_sqe_firmware_image[];
extern const uint64_t native_adreno_sqe_firmware_image_size;
void nuwa_gpu_probe_install(void);
}

namespace {

constexpr uint64_t kNuwaCmdDbPhys = NUWA_GMU_COMMAND_DB_BASE;
constexpr size_t kNuwaCmdDbBytes = SHENG_GMU_COMMAND_DB_BYTES; /* 0x20000 */

/* Verified mainline Linux SM8550 GCC & GPUCC offsets */
constexpr uint64_t kGccBase = 0x00100000ULL;
constexpr size_t kGccSize = 0x80000u;
constexpr uint32_t kGccGpuGpll0VoteReg = 0x52000u;
constexpr uint32_t kGccGpuGpll0Bit = 1u << 15;
constexpr uint32_t kGccGpuCfgAhbCbcr = 0x71004u;
constexpr uint32_t kGccGpuMemnocGfxCbcr = 0x71010u;
constexpr uint32_t kGccDdrssGpuAxiCbcr = 0x71154u;

constexpr uint64_t kGpuccBase = 0x03d90000ULL;
constexpr size_t kGpuccSize = 0xa000u;
constexpr uint32_t kGpuccHlos1VoteSmmuCbcr = 0x7000u;
constexpr uint32_t kGpuccCxoAonCbcr = 0x9004u;
constexpr uint32_t kGpuccDemetCbcr = 0x900cu;
constexpr uint32_t kGpuccCxGdscr = 0x9108u;
constexpr uint32_t kGpuccAhbCbcr = 0x911cu;
constexpr uint32_t kGpuccCxGmuCbcr = 0x913cu;
constexpr uint32_t kGpuccCxoCbcr = 0x9144u;
constexpr uint32_t kGpuccHubCxIntCbcr = 0x9148u;
constexpr uint32_t kGpuccGmuCmdRcgr = 0x9318u;
constexpr uint32_t kGpuccHubAonCbcr = 0x93e8u;
constexpr uint32_t kGpuccHubCmdRcgr = 0x93ecu;

/* KGSL-SMMU & GMU windows from NuwaGpuSmmuSource.h / NuwaGmuSource.h */
constexpr uint64_t kKgslSmmuBase = NUWA_GPU_SMMU_BASE;
constexpr size_t kKgslSmmuSize = NUWA_GPU_SMMU_BYTES;
constexpr uint64_t kGmuCoreBase = 0x03d6a000ULL;
constexpr size_t kGmuCoreSize = 0x35000u;
constexpr uint64_t kRsccBase = 0x03d50000ULL;
constexpr size_t kRsccSize = 0x10000u;
constexpr uint64_t kCxMiscBase = 0x03d9e000ULL;
constexpr size_t kCxMiscSize = 0x1000u;

/* Hardware-owned resources retained for the lifetime of the boot once Step 3 starts. */
static AdrenoHfiStartupConfig gStartupCfg;
static bool gStartupCfgReady = false;
static IODeviceMemory *gSmmuMem = nullptr;
static IOMemoryMap *gSmmuMap = nullptr;
static IODeviceMemory *gPayloadMem[5] = {};
static IOMemoryMap *gPayloadMap[5] = {};
static IODeviceMemory *gGmuWinMem[ShengGmuWindows] = {};
static IOMemoryMap *gGmuWinMap[ShengGmuWindows] = {};
static NativeAdrenoGmuPlatform gGmuPlat;
static ShengGmuDevice gGmuDev;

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

static bool configureRcg2(volatile uint8_t *base, uint32_t cmdOff, uint32_t srcSel, uint32_t hidDiv) {
	const uint32_t cfg = ((srcSel & 7u) << 8) | (hidDiv & 0x1fu);
	mmioWrite32(base, cmdOff + 4u, cfg);
	uint32_t cmd = mmioRead32(base, cmdOff);
	mmioWrite32(base, cmdOff, cmd | 1u);
	for (unsigned i = 0; i < 500u; ++i) {
		if ((mmioRead32(base, cmdOff) & 1u) == 0u) {
			return true;
		}
		IODelay(10);
	}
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
	memset(&gStartupCfg, 0, sizeof(gStartupCfg));
	gStartupCfgReady = false;
	int voteSt = -1;
	if (dbSt == ShengGmuDbSuccess) {
		voteSt = static_cast<int>(ShengGmuBuildStartup(&inputs, &gStartupCfg));
		if (voteSt == static_cast<int>(AdrenoHfiStartupSuccess)) {
			gStartupCfgReady = true;
		}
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
		         inputs.cn0_address, gStartupCfg.gpu_count,
		         gStartupCfg.gmu_count, gStartupCfg.bandwidth_count);
		publishWide(0, wide0);
		IOLog("nuwa-gpu-probe: %s | %s | %s\n", row3, row4, wide0);
	} else {
		IOLog("nuwa-gpu-probe: %s\n", row3);
	}

	IOFree(snap, kNuwaCmdDbBytes);
}

static void bringupGmuAndGpu(volatile uint8_t *smmu, bool gmuClkOk) {
	if (!gStartupCfgReady || !gmuClkOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "step3 prereq cfg=%u gmuclk=%u",
		         gStartupCfgReady ? 1u : 0u, gmuClkOk ? 1u : 0u);
		publishExt(6, msg);
		return;
	}

	/* 1. Build GMU SMMU context: bank=1, asid=1, SMR slot=1, SID=5. */
	NativeAdrenoGmuContextReport gmuCtxRep;
	memset(&gmuCtxRep, 0, sizeof(gmuCtxRep));
	IOReturn st = NativeAdrenoGmuContextBringup(
	    smmu, kKgslSmmuSize, 1u, 1u, 1u, NUWA_GPU_SMMU_GMU_SID, nullptr, &gmuCtxRep);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuC fail st=%x s=%u p=%u/%u r=%u",
		         static_cast<unsigned>(st), gmuCtxRep.step,
		         gmuCtxRep.program_phase, gmuCtxRep.program_status, gmuCtxRep.route_status);
		publishExt(6, msg);
		IOLog("nuwa-gpu-step3: %s mm=%x\n", msg, gmuCtxRep.mismatch);
		return;
	}

	/* 2. Map GMU payloads as Normal non-cacheable (matching GMU MAIR index 0) and retain forever. */
	NativeAdrenoGmuPayload payloads[5];
	memset(payloads, 0, sizeof(payloads));
	st = NativeAdrenoGmuContextPayloads(payloads);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuPay fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}
	for (unsigned i = 0; i < 5u; ++i) {
		gPayloadMem[i] = IODeviceMemory::withRange(payloads[i].physical, payloads[i].bytes);
		gPayloadMap[i] = gPayloadMem[i] ? gPayloadMem[i]->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (!gPayloadMap[i] || !gPayloadMap[i]->getVirtualAddress() ||
		    gPayloadMap[i]->getLength() < payloads[i].bytes) {
			char msg[48];
			snprintf(msg, sizeof(msg), "gmuPay map%u fail", i);
			publishExt(6, msg);
			return;
		}
	}

	/* 3. Map the 5 GMU MMIO windows and retain forever. */
	NativeAdrenoGmuWindow gmuWins[ShengGmuWindows];
	memset(gmuWins, 0, sizeof(gmuWins));
	for (unsigned i = 0; i < ShengGmuWindows; ++i) {
		gGmuWinMem[i] = IODeviceMemory::withRange(nuwa_gmu_window_physical[i], nuwa_gmu_window_bytes[i]);
		gGmuWinMap[i] = gGmuWinMem[i] ? gGmuWinMem[i]->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (!gGmuWinMap[i] || !gGmuWinMap[i]->getVirtualAddress() ||
		    gGmuWinMap[i]->getLength() < nuwa_gmu_window_bytes[i]) {
			char msg[48];
			snprintf(msg, sizeof(msg), "gmuWin map%u fail", i);
			publishExt(6, msg);
			return;
		}
		gmuWins[i].base = reinterpret_cast<volatile uint8_t *>(gGmuWinMap[i]->getVirtualAddress());
		gmuWins[i].bytes = nuwa_gmu_window_bytes[i];
	}

	memset(&gGmuDev, 0, sizeof(gGmuDev));
	st = gGmuPlat.bind(gmuWins, &gGmuDev.io);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuBind fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}
	NativeAdrenoGmuTime gmuTime{nullptr, NativeAdrenoKernelTime::now_us, NativeAdrenoKernelTime::wait_us};
	st = NativeAdrenoGmuPlatform::services(&gmuTime, &gGmuDev.services);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuSvc fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}

	/* 4. Validate embedded GMU firmware and assemble ShengGmuConfig. */
	NativeAdrenoFirmwareRules fwRules;
	memset(&fwRules, 0, sizeof(fwRules));
	fwRules.bytes = NUWA_GMU_FIRMWARE_BYTES;
	memcpy(fwRules.sha256, nuwa_gmu_firmware_sha256, 32u);
	NativeAdrenoFirmwareView fwView;
	memset(&fwView, 0, sizeof(fwView));
	st = NativeAdrenoFirmware::validate(
	    native_adreno_firmware_image, native_adreno_firmware_image_size, &fwRules, &fwView);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuFw fail st=%x sz=%llu",
		         static_cast<unsigned>(st),
		         static_cast<unsigned long long>(native_adreno_firmware_image_size));
		publishExt(6, msg);
		return;
	}

	ShengGmuConfig gmuCfg;
	memset(&gmuCfg, 0, sizeof(gmuCfg));
	gmuCfg.chip_id = NUWA_GMU_CHIP_ID;
	gmuCfg.firmware = fwView.bytes;
	gmuCfg.firmware_bytes = fwView.length;
	gmuCfg.poll_budget = 1000u;
	ShengGmuMemory *cfgMems[5] = {
	    &gmuCfg.icache, &gmuCfg.dummy, &gmuCfg.debug, &gmuCfg.log, &gmuCfg.hfi
	};
	for (unsigned i = 0; i < 5u; ++i) {
		cfgMems[i]->cpu = reinterpret_cast<volatile uint32_t *>(gPayloadMap[i]->getVirtualAddress());
		cfgMems[i]->bytes = static_cast<size_t>(payloads[i].bytes);
		cfgMems[i]->iova = payloads[i].iova;
	}

	/* 5. Execute ShengGmuColdStart (firmware load + CM3 boot + HFI startup exchange). */
	ShengGmuStartupLimits limits{200u, 100u, 200000u, 1000000u};
	ShengGmuStartupResult coldRes;
	memset(&coldRes, 0, sizeof(coldRes));
	const ShengGmuStatus coldSt = ShengGmuColdStart(&gGmuDev, &gmuCfg, &gStartupCfg, &limits, &coldRes);

	char row5[48];
	snprintf(row5, sizeof(row5), "gmu st=%d ph=%u fw=%u hfi=%u ps=%d sg=%u",
	         static_cast<int>(coldSt), coldRes.load.phase,
	         coldRes.load.firmware_ready_observed, coldRes.load.hfi_ready_observed,
	         static_cast<int>(coldRes.protocol_status), coldRes.protocol.stage);
	publishExt(6, row5);

	char row6[48];
	if (coldSt == ShengGmuSuccess) {
		snprintf(row6, sizeof(row6), "gmu fi=%x hs=%x ao=%x cm3=%x",
		         coldRes.load.firmware_init_result, coldRes.load.hfi_status,
		         coldRes.load.ao_fault_status, coldRes.load.cm3_fault_status);
	} else {
		const uint32_t gfsr = mmioRead32(smmu, 0x48u);
		const uint32_t idr1 = mmioRead32(smmu, 0x24u);
		const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
		const uint32_t pageBytes = 1u << pageShift;
		const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
		const uint32_t cb1Off = numPages * pageBytes + pageBytes;
		uint32_t cb1Fsr = 0, cb1FarLo = 0;
		if (cb1Off + 0x64u <= kKgslSmmuSize) {
			cb1Fsr = mmioRead32(smmu, cb1Off + 0x58u);
			cb1FarLo = mmioRead32(smmu, cb1Off + 0x60u);
		}
		snprintf(row6, sizeof(row6), "gmu fi=%x gf=%x f1=%x far=%x",
		         coldRes.load.firmware_init_result, gfsr, cb1Fsr, cb1FarLo);
	}
	publishExt(7, row6);

	/* 6. Build GPU SMMU context: bank=0, asid=2, SMR slots={0,2}, SIDs={0,1}. */
	NativeAdrenoGmuContextReport gpuCtxRep;
	memset(&gpuCtxRep, 0, sizeof(gpuCtxRep));
	const IOReturn gpuCtxSt = NativeAdrenoGpuContextBringup(
	    smmu, kKgslSmmuSize, 0u, 2u, 0u, nuwa_gpu_smmu_sids[0],
	    2u, nuwa_gpu_smmu_sids[1], nullptr, &gpuCtxRep);

	char wide1[112];
	snprintf(wide1, sizeof(wide1),
	         "gpuC st=%x s=%u ias=%u oas=%u sp=%u sqe=%llu tt=%llx",
	         static_cast<unsigned>(gpuCtxSt), gpuCtxRep.step,
	         NativeAdrenoGpuContextInputBits(), gpuCtxRep.output_bits,
	         gpuCtxRep.spans,
	         static_cast<unsigned long long>(native_adreno_sqe_firmware_image_size),
	         static_cast<unsigned long long>(gpuCtxRep.ttbr0));
	publishWide(1, wide1);
	IOLog("nuwa-gpu-step3: %s | %s | %s\n", row5, row6, wide1);
}

static void probeSmmuAndGmu(uint32_t mode) {
	/* 1. Enable GCC_GPU_CFG_AHB_CLK (+ memnoc/axi) before touching GPUCC. */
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
	uint32_t ahbVal = 0, memnocVal = 0, axiVal = 0;
	bool gccOk = enableCbcr(gcc, kGccGpuCfgAhbCbcr, &ahbVal);
	if (mode >= 3u) {
		uint32_t gpllVote = mmioRead32(gcc, kGccGpuGpll0VoteReg);
		if ((gpllVote & kGccGpuGpll0Bit) == 0u) {
			mmioWrite32(gcc, kGccGpuGpll0VoteReg, gpllVote | kGccGpuGpll0Bit);
			IODelay(20);
		}
		(void)enableCbcr(gcc, kGccGpuMemnocGfxCbcr, &memnocVal);
		(void)enableCbcr(gcc, kGccDdrssGpuAxiCbcr, &axiVal);
	}
	gccMap->release();
	gccMem->release();
	if (!gccOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gcc ahb fail v=%x", ahbVal);
		publishExt(6, msg);
		return;
	}

	/* 2. Enable GPUCC CX GDSC + GMU/AHB/HUB/SMMU clocks before touching SMMU/GMU. */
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
	uint32_t vHubAon = 0, vHubCx = 0;
	(void)enableCbcr(gpucc, kGpuccCxoAonCbcr, &vCxoAon);
	(void)enableCbcr(gpucc, kGpuccDemetCbcr, &vDemet);
	bool gdscOk = enableGdsc(gpucc, kGpuccCxGdscr, &vGdsc);
	(void)enableCbcr(gpucc, kGpuccAhbCbcr, &vAhb);
	if (mode >= 3u) {
		/* Set gpu_cc_gmu_clk_src (0x9318) & gpu_cc_hub_clk_src (0x93ec) to GPLL0 (600 MHz, sel=5) / 3 (hid_div=5) = 200 MHz. */
		(void)configureRcg2(gpucc, kGpuccGmuCmdRcgr, 5u, 5u);
		(void)configureRcg2(gpucc, kGpuccHubCmdRcgr, 5u, 5u);
	}
	bool gmuClkOk = enableCbcr(gpucc, kGpuccCxGmuCbcr, &vGmu);
	(void)enableCbcr(gpucc, kGpuccCxoCbcr, &vCxo);
	if (mode >= 3u) {
		(void)enableCbcr(gpucc, kGpuccHubAonCbcr, &vHubAon);
		(void)enableCbcr(gpucc, kGpuccHubCxIntCbcr, &vHubCx);
	}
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

	/* 3. Map KGSL-SMMU (0x03da0000); retain RW mapping forever for mode >= 3. */
	IOOptionBits smmuOpts = (mode >= 3u) ? kIOMapInhibitCache : (kIOMapInhibitCache | kIOMapReadOnly);
	IODeviceMemory *smmuMem = IODeviceMemory::withRange(kKgslSmmuBase, kKgslSmmuSize);
	IOMemoryMap *smmuMap = smmuMem ? smmuMem->map(smmuOpts) : nullptr;
	if (!smmuMap || !smmuMap->getVirtualAddress() || smmuMap->getLength() < kKgslSmmuSize) {
		if (smmuMap) smmuMap->release();
		if (smmuMem) smmuMem->release();
		publishExt(6, "smmu: map failed");
		return;
	}
	volatile uint8_t *smmu = reinterpret_cast<volatile uint8_t *>(smmuMap->getVirtualAddress());

	if (mode >= 3u) {
		gSmmuMem = smmuMem;
		gSmmuMap = smmuMap;
		bringupGmuAndGpu(smmu, gmuClkOk);
		return;
	}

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
		probeSmmuAndGmu(mode);
	}
}
