// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7850 (17cb:1107) Wi-Fi Stage 1 bring-up for nuwa (Xiaomi 13 Pro, SM8550, PCIe0).
// Performs RPMh VRM rail power-on (6 WCN7850 + 2 PCIe0 PHY), TLMM GPIO setup,
// GCC PCIe0 GDSC/reset/clock enable, QMP v6.5 PHY init (live.dts:21956),
// PARF/LTSSM link-up, iATU CFG0 setup, and ECAM VID/DID probe (0x110717CB).
#include "NuwaWifi.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "../adsp/NuwaModemFat.h"
#include "../nuwa-touch/SmmuBypass.h"

extern "C" {
#include "../nuwa-touch/BootResetCore.h"
extern volatile uint32_t native_legacy_swapstat[16];
int native_ufs_read_lun_blocks(uint8_t lun, uint64_t lba, uint32_t blocks, void *dst);
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
void nuwa_spmi_lock(void) __attribute__((weak_import));
void nuwa_spmi_unlock(void) __attribute__((weak_import));
void nuwa_wifi_dma_reserve(void) __attribute__((weak_import));
void nuwa_wifi_publish_mac(void) __attribute__((weak_import));
bool nuwa_wifi_embedded_fw_get(const char *name, const uint8_t **outData, size_t *outSize) __attribute__((weak_import));
void nuwa_wifi_mhi_start(volatile uint32_t *atu, volatile uint32_t *cfg,
                         volatile uint32_t *dbi, volatile uint32_t *parf,
                         bool coldReset) __attribute__((weak_import));
int32_t nuwa_wifi_mhi_prep_rc(void) __attribute__((weak_import));
void nuwa_wifi_nw_status(uint32_t *outStart, int32_t *outRc, uint32_t *outStage,
                         uint32_t *outScans, uint32_t *outBss, uint32_t *outMsi, int32_t *outErr) __attribute__((weak_import));
void nuwa_wifi_nw_diag(char *buf, size_t cap) __attribute__((weak_import));
}

namespace {

// ---- SM8550 Physical Bases (live.dts) ----
constexpr uint64_t kGccPhys       = 0x00100000ULL;
constexpr uint64_t kGccSize       = 0x00090000ULL; // covers 0x52020, 0x6Bxxx, 0x6Cxxx, 0x71158, 0x82014
constexpr uint64_t kTlmmPhys      = 0x0F100000ULL;
constexpr uint64_t kTlmmSize      = 0x00070000ULL; // covers GPIO 0..111 (80, 94, 95, 96)
constexpr uint64_t kCmdDbPhys     = 0x81C60000ULL;
constexpr uint64_t kCmdDbSize     = 0x00020000ULL;
constexpr uint64_t kRscDrv2Phys   = 0x17A20000ULL;
constexpr uint64_t kRscDrv2Size   = 0x00010000ULL;

constexpr uint64_t kParfPhys      = 0x01C00000ULL;
constexpr uint64_t kParfSize      = 0x00003000ULL;
constexpr uint64_t kPhyPhys       = 0x01C06000ULL;
constexpr uint64_t kPhySize       = 0x00002000ULL;
constexpr uint64_t kTcsrClkRefPhys = 0x01FD5000ULL;
constexpr uint64_t kTcsrClkRefSize = 0x00001000ULL;
constexpr uint32_t kTcsrPcie0ClkRefOff = 0x100u; // TCSR_PCIE_0_CLKREF_EN (0x01FD5100)
constexpr uint64_t kDbiPhys       = 0x60000000ULL;
constexpr uint64_t kDbiSize       = 0x00002000ULL; // DBI (0x0..0xFFF) + iATU (0x1000..0x1FFF)
constexpr uint64_t kEcamPhys      = 0x60100000ULL;
constexpr uint64_t kEcamSize      = 0x00004000ULL; // Bus 1 Dev 0 Fn 0 config space

// ---- TLMM GPIOs ----
constexpr uint32_t kTlmmStride    = 0x1000u;
constexpr uint32_t kGpioWlanEn    = 80u;
constexpr uint32_t kGpioPerst     = 94u;
constexpr uint32_t kGpioClkreq    = 95u;
constexpr uint32_t kGpioWake      = 96u;

// ---- GCC Offsets (upstream Linux drivers/clk/qcom/gcc-sm8550.c) ----
constexpr uint32_t kGccCollapseVote = 0x52020u;
constexpr uint32_t kGccPcie0Bcr     = 0x6B000u;
constexpr uint32_t kGccPcie0Gdscr   = 0x6B004u;
constexpr uint32_t kGccPcie0PipeMux = 0x6B070u; // gcc_pcie_0_pipe_clk_src per Linux gcc-sm8550.c
constexpr uint32_t kGccPcie0PhyGdsc = 0x6C000u;
constexpr uint32_t kGccPcie0PhyBcr  = 0x6C01Cu;

struct VotedClkSpec {
	uint32_t enableReg;
	uint32_t enableMask;
	uint32_t haltReg;
	bool pollHalt;
};
static constexpr VotedClkSpec kPcie0Clks[] = {
	{ 0x52008u, 1u << 3,  0x6B03Cu, true  }, // gcc_pcie_0_aux_clk
	{ 0x52008u, 1u << 2,  0x6B038u, true  }, // gcc_pcie_0_cfg_ahb_clk
	{ 0x52008u, 1u << 1,  0x6B02Cu, false }, // gcc_pcie_0_mstr_axi_clk (BRANCH_HALT_SKIP)
	{ 0x52008u, 1u << 0,  0x6B020u, true  }, // gcc_pcie_0_slv_axi_clk
	{ 0x52008u, 1u << 5,  0x6B01Cu, true  }, // gcc_pcie_0_slv_q2a_axi_clk
	{ 0x52008u, 1u << 6,  0x10030u, false }, // gcc_pcie_0_cnoc_sf_axi_clk (BRANCH_HALT_SKIP)
	{ 0x52000u, 1u << 22, 0x6B054u, true  }, // gcc_pcie_0_phy_rchng_clk
	{ 0x52000u, 1u << 12, 0x1003Cu, false }, // gcc_aggre_noc_pcie_axi_clk (BRANCH_HALT_SKIP)
	{ 0x52000u, 1u << 19, 0x1004Cu, false }, // gcc_ddrss_pcie_sf_qtb_clk (BRANCH_HALT_SKIP)
	{ 0x52000u, 1u << 20, 0x10028u, false }, // gcc_cfg_noc_pcie_anoc_ahb_clk (BRANCH_HALT_SKIP)
};
static constexpr VotedClkSpec kPcie0PipeClk = { 0x52008u, 1u << 4, 0x6B048u, false };

// ---- Exact QMP v6.5 PHY init sequence from nuwa live.dts:21956 ----
struct PhyPair { uint16_t off; uint8_t val; };
static constexpr PhyPair kPhySeq[] = {
	{0x0240, 0x03}, {0x00c0, 0x01}, {0x00cc, 0x62}, {0x00d0, 0x02},
	{0x0060, 0xf8}, {0x0064, 0x01}, {0x0000, 0x93}, {0x0004, 0x01},
	{0x00e0, 0x90}, {0x00e4, 0x82}, {0x00f4, 0x07}, {0x0070, 0x02},
	{0x0010, 0x02}, {0x0074, 0x16}, {0x0014, 0x16}, {0x0078, 0x36},
	{0x0018, 0x36}, {0x0110, 0x08}, {0x00bc, 0x0a}, {0x0120, 0x42},
	{0x0080, 0x04}, {0x0084, 0x0d}, {0x0020, 0x0a}, {0x0024, 0x1a},
	{0x0088, 0x41}, {0x0028, 0x34}, {0x0090, 0xab}, {0x0094, 0xaa},
	{0x0098, 0x01}, {0x0030, 0x55}, {0x0034, 0x55}, {0x0038, 0x01},
	{0x0140, 0x14}, {0x0164, 0x34}, {0x003c, 0x01}, {0x001c, 0x04},
	{0x0174, 0x16}, {0x01bc, 0x0f}, {0x0170, 0xa0}, {0x11a4, 0x38},
	{0x10dc, 0x11}, {0x1160, 0xbf}, {0x1164, 0xbf}, {0x1168, 0xb7},
	{0x116c, 0xea}, {0x115c, 0x3f}, {0x1174, 0x5c}, {0x1178, 0x9c},
	{0x117c, 0x1a}, {0x1180, 0x89}, {0x1170, 0xdc}, {0x1188, 0x94},
	{0x118c, 0x5b}, {0x1190, 0x1a}, {0x1194, 0x89}, {0x10cc, 0x00},
	{0x1008, 0x09}, {0x1014, 0x05}, {0x104c, 0x08}, {0x1050, 0x08},
	{0x10d8, 0x0f}, {0x1118, 0x1c}, {0x10f8, 0x07}, {0x11f8, 0x08},
	{0x0e84, 0x15}, {0x0e90, 0x3f}, {0x0ee4, 0x02}, {0x0e40, 0x06},
	{0x0e3c, 0x18}, {0x19a4, 0x38}, {0x18dc, 0x11}, {0x1960, 0xbf},
	{0x1964, 0xbf}, {0x1968, 0xb7}, {0x196c, 0xea}, {0x195c, 0x3f},
	{0x1974, 0x5c}, {0x1978, 0x9c}, {0x197c, 0x1a}, {0x1980, 0x89},
	{0x1970, 0xdc}, {0x1988, 0x94}, {0x198c, 0x5b}, {0x1990, 0x1a},
	{0x1994, 0x89}, {0x18cc, 0x00}, {0x1808, 0x09}, {0x1814, 0x05},
	{0x184c, 0x08}, {0x1850, 0x08}, {0x18d8, 0x0f}, {0x1918, 0x1c},
	{0x18f8, 0x07}, {0x19f8, 0x08}, {0x1684, 0x15}, {0x1690, 0x3f},
	{0x16e4, 0x02}, {0x1640, 0x06}, {0x163c, 0x18}, {0x02dc, 0x05},
	{0x0388, 0x77}, {0x0398, 0x0b}, {0x06a4, 0x1e}, {0x03e0, 0x0f},
	{0x060c, 0x1d}, {0x0614, 0x07}, {0x0620, 0xc1}, {0x0694, 0x00},
	{0x03d0, 0x8c}, {0x0200, 0x00}, {0x0244, 0x03},
};

struct RailSpec { const char *name; uint32_t mv; uint32_t mode; };
static constexpr RailSpec kRails[] = {
	{ "ldob15", 1800u, 4u }, // vdd-wlan-io
	{ "smpe4",   950u, 7u }, // vdd-wlan-dig
	{ "smpg2",   980u, 7u }, // vdd-wlan-aon
	{ "smpg5",  1000u, 7u }, // vdd-wlan
	{ "smpg4",  1350u, 7u }, // vdd-wlan-rfa2
	{ "smpg6",  1900u, 7u }, // vdd-wlan-rfa1
	{ "ldoe1",   880u, 4u }, // pcie0 vreg-0p9
	{ "ldoe3",  1200u, 4u }, // pcie0 vreg-1p2
};

struct Region {
	OSSharedPtr<IOMemoryMap> keep;
	uintptr_t va = 0;
};

// Stage: 0=idle, 1=rails, 2=gdsc/clks, 3=phy_ok, 4=link_up, 5=id_ok, 6=err_map, 7=err_phy, 8=err_link, 12=mhi_ok
static volatile uint32_t gWifiStage = 0;
static volatile uint32_t gWifiRailsOk = 0;
static volatile uint32_t gWifiPhyOk = 0;
static volatile uint32_t gWifiLtssm = 0;
static volatile uint32_t gWifiLinkSts = 0;
static volatile uint32_t gWifiVidDid = 0;
static volatile uint32_t gWifiMhiVer = 0;
static volatile uint32_t gWifiMhiSt = 0;
static volatile uint32_t gWifiBhieOff = 0;
static volatile uint32_t gWifiBhiEe = 0;
static volatile uint32_t gWifiBhiSt = 0;
static volatile uint32_t gWifiBhiErr = 0;
static volatile uint32_t gWifiSmmuGfsr = 0;
static volatile uint32_t gWifiBhiOff = 0;
static volatile uint32_t gWifiSblMagic = 0;
static volatile uint32_t gWifiBhiDbg1 = 0;
static volatile uint32_t gWifiBhiDbg2 = 0;
static volatile uint32_t gWifiBhiDbg3 = 0;
static volatile uint32_t gWifiSn7Ok = 0;
static volatile uint32_t gWifiSmmuGlobal = 0;
static volatile uint32_t gWifiFwSz = 0;
static bool gStarted = false;
static NuwaModemFat::Fs gWifiModemFs;

static bool wifiUfsLun4Read(void *, uint64_t lba, uint32_t blocks, void *dst) {
	return native_ufs_read_lun_blocks(4u, lba, blocks, dst) != 0;
}

static void wifiDmaClean(const void *addr, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(addr) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy; isb" ::: "memory");
}

// Configure dedicated Stage-1 SMMU context bank (banks - 2) mapping 32-bit IOVA 0xA0000000
// to the 512 KiB SBL physical buffer, and bind both RC SID 0x1400 and EP SID 0x1401 to it.
static bool wifiSmmuMapSbl32(uintptr_t smmuVa, uint64_t sblPa, uint32_t sblBytes,
                             IOBufferMemoryDescriptor **outPtDesc, uint32_t *outCbOff) {
	if (!smmuVa || !sblPa || (sblPa & 0xFFFull) != 0ULL || sblBytes == 0u || sblBytes > 0x200000u) return false;
	const uint32_t idr0 = *reinterpret_cast<volatile uint32_t *>(smmuVa + 0x20u);
	const uint32_t idr1 = *reinterpret_cast<volatile uint32_t *>(smmuVa + 0x24u);
	const uint32_t idr2 = *reinterpret_cast<volatile uint32_t *>(smmuVa + 0x28u);
	const uint32_t smrCount = (idr0 & 0xFFu) > 128u ? 128u : (idr0 & 0xFFu);
	const uint32_t banks = idr1 & 0xFFu;
	const uint32_t pages = 1u << (((idr1 >> 28) & 7u) + 1u);
	if ((idr1 >> 31) || smrCount == 0u || banks < 4u || banks > 128u || (pages + banks) * 4096u > 0xD0000u) {
		return false;
	}
	const uint32_t cb = banks - 2u; // Dedicated CB right below shared bypass bank (banks - 1)
	const uint32_t cbOff = (pages + cb) * 4096u;
	auto rd = [&](uint32_t off) -> uint32_t {
		return *reinterpret_cast<volatile uint32_t *>(smmuVa + off);
	};
	auto wr = [&](uint32_t off, uint32_t v) {
		__asm__ volatile("dsb sy" ::: "memory");
		*reinterpret_cast<volatile uint32_t *>(smmuVa + off) = v;
		__asm__ volatile("dsb sy" ::: "memory");
	};
	if ((rd(cbOff) & 1u) != 0u) return false; // CB already active

	// Allocate 3 contiguous 4 KiB pages: L1 + L2 + 1x L3 (covers 0xA0000000..0xA01FFFFF = 2 MiB)
	constexpr size_t kPtBytes = 3u * 4096u;
	IOBufferMemoryDescriptor *ptDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, kPtBytes, 0xFFFFFF000ULL);
	if (!ptDesc || ptDesc->prepare() != kIOReturnSuccess) {
		if (ptDesc) ptDesc->release();
		return false;
	}
	uint64_t *ptVa = static_cast<uint64_t *>(ptDesc->getBytesNoCopy());
	const uint64_t ptPa = ptDesc->getPhysicalAddress();
	if (!ptVa || !ptPa || (ptPa & 0xFFFull) != 0ULL) {
		ptDesc->complete();
		ptDesc->release();
		return false;
	}
	memset(ptVa, 0, kPtBytes);
	constexpr uint64_t kIovaBase  = 0xA0000000ULL;
	constexpr uint64_t kPaMask    = 0x0000FFFFFFFFF000ULL;
	constexpr uint64_t kDescTable = 0x3ULL;
	constexpr uint64_t kDescLeaf  = 0x0060000000000F43ULL; // AF, ISH, nG, RW, UXN/PXN, Page, AttrIndx=0 (WB)
	uint64_t *l1 = ptVa;
	uint64_t *l2 = ptVa + 512u;
	uint64_t *l3 = ptVa + 1024u;
	l1[(kIovaBase >> 30) & 3u]   = ((ptPa + 4096ULL) & kPaMask) | kDescTable;
	l2[(kIovaBase >> 21) & 511u] = ((ptPa + 8192ULL) & kPaMask) | kDescTable;
	const uint32_t nPages = (sblBytes + 4095u) / 4096u;
	for (uint32_t p = 0u; p < nPages; ++p) {
		l3[p] = ((sblPa + static_cast<uint64_t>(p) * 4096ULL) & kPaMask) | kDescLeaf;
	}
	wifiDmaClean(ptVa, kPtBytes);

	// Configure GR1 CBA2R / CBAR for AArch64 Stage-1
	wr(cbOff, 0u);
	wr(0x1800u + 4u * cb, 1u);                // CBA2R: VA64=1
	wr(0x1000u + 4u * cb, 0x0001F300u);       // CBAR: S1_TRANS_S2_BYPASS (matches ArmSmmu4KContext.c)
	const uint32_t oas = (idr2 >> 4) & 7u;
	const uint32_t tcr2 = (7u << 15) | (1u << 4) | oas;
	const uint32_t tcr  = (2u << 30) | 0x3500u | 32u | (1u << 23);
	const uint64_t asidHi = 0xFBULL << 48;
	wr(cbOff + 0x10u, tcr2);
	wr(cbOff + 0x30u, tcr);
	wr(cbOff + 0x20u, static_cast<uint32_t>((ptPa & kPaMask) & 0xFFFFFFFFULL));
	wr(cbOff + 0x24u, static_cast<uint32_t>(((ptPa & kPaMask) | asidHi) >> 32));
	wr(cbOff + 0x28u, 0u);
	wr(cbOff + 0x2Cu, static_cast<uint32_t>(asidHi >> 32));
	wr(cbOff + 0x38u, 0x000044FFu);           // MAIR0: attr0=0xFF WB, attr1=0x44 NC
	wr(cbOff + 0x3Cu, 0u);
	wr(cbOff + 0x58u, 0xFFFFFFFFu);           // Clear stale FSR
	wr(cbOff + 0x618u, 0u);                   // TLBIALL
	wr(cbOff + 0x7F0u, 0u);                   // TLBSYNC
	for (unsigned i = 0; i < 10000u && (rd(cbOff + 0x7F4u) & 1u) != 0u; ++i) IODelay(1);
	wr(cbOff + 0x00u, 0x1167u);               // SCTLR: M=1, TRE=1, AFE=1, CFRE=1, HUPCF=1, ASIDPNE=1
	IODelay(50);

	// Bind both RC SID 0x1400 and EP SID 0x1401 to this CB using exact ArmSmmu4K EXIDS rules:
	// when IDR0.EXIDS (bit 8) == 1 (SM8550 apps-smmu), slot validity is S2CR[10] (EXIDVALID)
	// and SMR[31] is MASK[15] (must be 0, NOT 1<<31!).
	const bool hasExids = ((idr0 >> 8) & 1u) != 0u;
	const uint32_t smrValid = hasExids ? 0u : 0x80000000u;
	const uint32_t s2crValid = hasExids ? (1u << 10) : 0u;
	const uint32_t maskBits = hasExids ? 0xFFFFu : 0x7FFFu;
	const uint16_t sids[2] = { 0x1400u, 0x1401u };
	for (unsigned k = 0; k < 2u; ++k) {
		uint32_t slot = 0xFFFFFFFFu;
		for (uint32_t i = 0; i < smrCount; ++i) {
			const uint32_t smr  = rd(0x800u + 4u * i);
			const uint32_t s2cr = rd(0xC00u + 4u * i);
			const bool live = hasExids ? ((s2cr & (1u << 10)) != 0u) : ((smr & 0x80000000u) != 0u);
			if (live) {
				const uint32_t mask = (smr >> 16) & maskBits;
				if ((((smr ^ sids[k]) & 0xFFFFu) & ~mask) == 0u) {
					if (mask != 0u) {
						wr(cbOff, 0u);
						ptDesc->complete();
						ptDesc->release();
						return false;
					}
					slot = i;
					break;
				}
			} else if (slot == 0xFFFFFFFFu) {
				slot = i;
			}
		}
		if (slot == 0xFFFFFFFFu) {
			wr(cbOff, 0u);
			ptDesc->complete();
			ptDesc->release();
			return false;
		}
		// Program SMR while S2CR is FAULT/invalid, then activate S2CR with EXIDVALID (matching ArmSmmu4KStreams.c)
		wr(0xC00u + 4u * slot, 0x00020000u);
		wr(0x800u + 4u * slot, smrValid | sids[k]);
		wr(0xC00u + 4u * slot, cb | s2crValid);
	}
	*outPtDesc = ptDesc;
	*outCbOff = cbOff;
	return true;
}

bool mapRegion(uint64_t phys, uint64_t len, Region &r) {
	if (r.va) return true;
	IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
	if (!mem) return false;
	r.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
	mem->release();
	r.va = r.keep ? static_cast<uintptr_t>(r.keep->getVirtualAddress()) : 0;
	return r.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

uint16_t rd16le(const volatile uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32le(const volatile uint8_t *p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool cmdDbFind(const volatile uint8_t *base, const char *name, uint32_t &addr) {
	static const uint8_t magic[4] = {0xdb, 0x30, 0x03, 0x0c};
	for (unsigned i = 0; i < 4; ++i) if (base[4 + i] != magic[i]) return false;
	const size_t len = strlen(name);
	if (!len || len > 8) return false;
	const volatile uint8_t *data = base + 144;
	for (unsigned h = 0; h < 8; ++h) {
		const volatile uint8_t *hdr = base + 8 + h * 16;
		if (!rd16le(hdr)) break;
		const unsigned hdrOff = rd16le(hdr + 2), count = rd16le(hdr + 6);
		if (144u + hdrOff > kCmdDbSize) break;
		if (static_cast<uint64_t>(count) * 24ULL > kCmdDbSize - 144u - hdrOff) break;
		for (unsigned e = 0; e < count; ++e) {
			const volatile uint8_t *ent = data + hdrOff + e * 24;
			bool match = true;
			for (unsigned k = 0; k < 8 && match; ++k) {
				if (ent[k] != (k < len ? static_cast<uint8_t>(name[k]) : 0)) match = false;
			}
			if (match) { addr = rd32le(ent + 16); return true; }
		}
	}
	return false;
}

bool rpmhEnableVrm(uintptr_t rsc, uint32_t resAddr, uint32_t mv, uint32_t mode) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	constexpr uint32_t kTcsOff = 0x0D00u;
	constexpr uint32_t kTcsStride = 672u;
	const uintptr_t tb = rsc + kTcsOff;
	// Pick first free active TCS (0..2)
	unsigned tcs = 3u;
	uintptr_t t = 0;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * kTcsStride;
		if (rd32(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;

	wr32(t, 0x2Cu, 0u); // CMD_ENABLE
	wr32(t, 0x20u, 0u); // CMD_WAIT_FOR_CMPL
	uint32_t control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));

	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	const uint32_t addrs[3] = { resAddr, resAddr + 8u, resAddr + 4u };
	const uint32_t datas[3] = { mv, mode, 1u };
	for (unsigned i = 0; i < 3u; ++i) {
		wr32(t, 0x34u + i * 24u, msgId);
		wr32(t, 0x38u + i * 24u, addrs[i]);
		wr32(t, 0x3Cu + i * 24u, datas[i]);
	}
	wr32(t, 0x20u, 7u); // CMD_WAIT_FOR_CMPL
	wr32(t, 0x2Cu, 7u); // CMD_ENABLE
	wr32(tb, 0x00u, rd32(tb, 0x00u) | (1u << tcs)); // IRQ_ENABLE
	wr32(tb, 0x08u, 1u << tcs);                     // IRQ_CLEAR
	wr32(t, 0x24u, 1u << 16);                       // TCS_AMC_MODE_ENABLE
	wr32(t, 0x24u, (1u << 16) | (1u << 24));        // TCS_AMC_MODE_TRIGGER

	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (rd32(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));
	wr32(t, 0x2Cu, 0u);
	wr32(t, 0x20u, 0u);
	wr32(tb, 0x08u, 1u << tcs);
	return ok;
}

bool rpmhVoteBcm(uintptr_t rsc, uint32_t resAddr, uint32_t voteWord) {
	if (!resAddr || resAddr == 0xFFFFFFFFu || resAddr >= 0x80000u || (resAddr & 3u)) return false;
	constexpr uint32_t kTcsOff = 0x0D00u;
	constexpr uint32_t kTcsStride = 672u;
	const uintptr_t tb = rsc + kTcsOff;
	unsigned tcs = 3u;
	uintptr_t t = 0;
	for (unsigned i = 0; i < 3u; ++i) {
		uintptr_t cand = tb + i * kTcsStride;
		if (rd32(cand, 0x28u) & 1u) { tcs = i; t = cand; break; }
	}
	if (tcs >= 3u) return false;
	wr32(t, 0x2Cu, 0u);
	wr32(t, 0x20u, 0u);
	uint32_t control = rd32(t, 0x24u);
	wr32(t, 0x24u, control & ~(1u << 24));
	wr32(t, 0x24u, control & ~((1u << 24) | (1u << 16)));
	const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
	wr32(t, 0x34u, msgId);
	wr32(t, 0x38u, resAddr);
	wr32(t, 0x3Cu, voteWord);
	wr32(t, 0x20u, 1u); // CMD_WAIT_FOR_CMPL (cmd 0)
	wr32(t, 0x2Cu, 1u); // CMD_ENABLE (cmd 0)
	wr32(tb, 0x00u, rd32(tb, 0x00u) | (1u << tcs));
	wr32(tb, 0x08u, 1u << tcs);
	wr32(t, 0x24u, 1u << 16);
	wr32(t, 0x24u, (1u << 16) | (1u << 24));
	bool ok = false;
	for (unsigned i = 0; i < 5000u; ++i) {
		if (rd32(tb, 0x04u) & (1u << tcs)) { ok = true; break; }
		IODelay(100);
	}
	wr32(tb, 0x08u, 1u << tcs);
	return ok;
}

void tlmmConfigPin(uintptr_t tlmm, uint32_t gpio, uint32_t func, uint32_t pull,
                   uint32_t drive, bool output, bool level) {
	const uint32_t off = gpio * kTlmmStride;
	if (output) wr32(tlmm, off + 4u, level ? 2u : 0u);
	wr32(tlmm, off, (pull & 3u) | ((func & 0xFu) << 2) | ((drive & 7u) << 6) | (output ? (1u << 9) : 0u));
}

bool enableVotedClk(uintptr_t gcc, const VotedClkSpec &c) {
	wr32(gcc, c.enableReg, rd32(gcc, c.enableReg) | c.enableMask);
	if (!c.pollHalt) {
		IODelay(10);
		return true;
	}
	for (unsigned i = 0; i < 2000u; ++i) {
		if ((rd32(gcc, c.haltReg) & (1u << 31)) == 0u) return true;
		IODelay(10);
	}
	return false;
}

// Configure PMK8550 GPIO3 (PPID 0x0ba, WCN7850 32 kHz sleep clock) under shared SPMI lock
// matching FuxiWifiLink.cpp:77-112 + FuxiWifiClock.h (EE0 ownership check + masked RMW).
void prepareWifiSleepClock() {
	if (!&nuwa_spmi_lock || !&nuwa_spmi_unlock) return;
	Region core, cnfg, obs, chn;
	if (!mapRegion(0x0C400000ULL, 0x3000ULL, core) ||
	    !mapRegion(0x0C42D000ULL, 0x4000ULL, cnfg)) {
		return;
	}
	const uint32_t ver = rd32(core.va, 0u);
	const uint32_t count = rd32(core.va, BR_FEATURES) & BR_FEATURES_APIDS_MASK;
	if (ver < BR_VERSION_V7_MIN || ver >= BR_VERSION_V8_MIN || !count || count > 1024u) return;
	const uint64_t obsSz = ((static_cast<uint64_t>(count) * BR_OBS_APID_STRIDE) + 4095ULL) & ~4095ULL;
	const uint64_t chnSz = static_cast<uint64_t>(count) * BR_CHNL_APID_STRIDE;
	if (!mapRegion(0x0C440000ULL, obsSz, obs) || !mapRegion(0x0C500000ULL, chnSz, chn)) return;
	int apid = -1;
	for (uint32_t i = 0; i < count; ++i) {
		const uint32_t m = rd32(core.va, BR_APID_MAP + 4u * i);
		if (m && ((m >> 8) & 0xFFFu) == 0x0BAu && (rd32(cnfg.va, 4u * i) & 7u) == 0u) {
			apid = static_cast<int>(i);
			break;
		}
	}
	if (apid < 0) return;
	volatile uint32_t *coreP = reinterpret_cast<volatile uint32_t *>(core.va);
	volatile uint32_t *cnfgP = reinterpret_cast<volatile uint32_t *>(cnfg.va);
	volatile uint32_t *obsP  = reinterpret_cast<volatile uint32_t *>(obs.va);
	volatile uint32_t *chnP  = reinterpret_cast<volatile uint32_t *>(chn.va);
	br_arbiter arb = { coreP, cnfgP, 0 };
	nuwa_spmi_lock();
	uint8_t sub = 0, mode = 0, src = 0, en = 0;
	if (br_read8(obsP, &arb, apid, 0x05u, &sub) == 0 && sub >= 0x10u && sub <= 0x13u &&
	    br_read8(obsP, &arb, apid, 0x40u, &mode) == 0 &&
	    br_read8(obsP, &arb, apid, 0x44u, &src) == 0 &&
	    br_read8(obsP, &arb, apid, 0x46u, &en) == 0) {
		if (!((en & 0x80u) && (mode & 3u) == 1u && (src & 0x0Fu) == 2u)) {
			static constexpr uint8_t kRegs[5] = { 0x42u, 0x41u, 0x44u, 0x40u, 0x46u };
			static constexpr uint8_t kVals[5] = { 0x05u, 0x00u, 0x02u, 0x01u, 0x80u };
			static constexpr uint8_t kMsks[5] = { 0x07u, 0x07u, 0x8Fu, 0x03u, 0x80u };
			volatile uint32_t *ch = chnP + (BR_CHNL_APID_STRIDE * static_cast<uint32_t>(apid)) / 4u;
			for (unsigned r = 0; r < 5u; ++r) {
				uint8_t cur = 0;
				if (br_read8(obsP, &arb, apid, kRegs[r], &cur) != 0) break;
				const uint8_t want = static_cast<uint8_t>((cur & ~kMsks[r]) | (kVals[r] & kMsks[r]));
				if (cur != want) {
					ch[BR_WDATA0 / 4u] = want;
					__asm__ volatile("dsb sy" ::: "memory");
					ch[BR_CMD / 4u] = br_cmd(BR_OP_EXT_WRITEL, kRegs[r], 0u);
					__asm__ volatile("dsb sy" ::: "memory");
					if (br_wait(ch) != 0) break;
					if (ch[BR_STATUS / 4u] & (1u << 2)) break;
				}
			}
		}
	}
	nuwa_spmi_unlock();
}

void wifiBringupThread(void *, wait_result_t) {
	// Publish /chosen/mac-address-wifi0 immediately at early boot BEFORE launchd starts
	// MobileGestalt/wifid/configd, and bring up WCN7850 + en0 early (firmware is embedded
	// in kernel RAM via NuwaWifiFwStore, so it never touches UFS LUN 4 and completes well
	// before ADSP starts at flips >= 15 + 5s).
	if (&nuwa_wifi_publish_mac != nullptr) {
		nuwa_wifi_publish_mac();
	}
	IOSleep(2000);

	Region gcc, tlmm, cmddb, rsc, parf, phy, tcsr, dbi, ecam;
	if (!mapRegion(kGccPhys, kGccSize, gcc) ||
	    !mapRegion(kTlmmPhys, kTlmmSize, tlmm) ||
	    !mapRegion(kCmdDbPhys, kCmdDbSize, cmddb) ||
	    !mapRegion(kRscDrv2Phys, kRscDrv2Size, rsc) ||
	    !mapRegion(kParfPhys, kParfSize, parf) ||
	    !mapRegion(kPhyPhys, kPhySize, phy) ||
	    !mapRegion(kTcsrClkRefPhys, kTcsrClkRefSize, tcsr) ||
	    !mapRegion(kDbiPhys, kDbiSize, dbi) ||
	    !mapRegion(kEcamPhys, kEcamSize, ecam)) {
		gWifiStage = 6;
		return;
	}

	// 1. Assert PERST# LOW, configure CLKREQ# & WAKE#, power on 8 RPMh VRM rails.
	tlmmConfigPin(tlmm.va, kGpioPerst,  0u, 1u, 0u, true,  false);
	tlmmConfigPin(tlmm.va, kGpioClkreq, 1u, 3u, 0u, false, false);
	tlmmConfigPin(tlmm.va, kGpioWake,   0u, 3u, 0u, false, false);

	uint32_t okRails = 0;
	const volatile uint8_t *cdb = reinterpret_cast<const volatile uint8_t *>(cmddb.va);
	for (unsigned i = 0; i < sizeof(kRails) / sizeof(kRails[0]); ++i) {
		uint32_t addr = 0;
		if (cmdDbFind(cdb, kRails[i].name, addr) &&
		    rpmhEnableVrm(rsc.va, addr, kRails[i].mv, kRails[i].mode)) {
			++okRails;
		}
	}
	gWifiRailsOk = okRails;
	// Vote SM8550 pcie_anoc BCM "SN7" (COMMIT | VALID | ab=16 | ib=256) so inbound PCIe0 Master AXI
	// DMA reaches pcie_qtb -> apps-smmu -> DDR instead of getting gated on pcie_anoc.
	uint32_t sn7Addr = 0;
	if (cmdDbFind(cdb, "SN7", sn7Addr) && rpmhVoteBcm(rsc.va, sn7Addr, 0xA0040100u)) {
		gWifiSn7Ok = 1u;
	}
	gWifiStage = 1;
	IOSleep(5);

	prepareWifiSleepClock();
	// Cold-cycle WLAN_EN (LOW 150 ms -> HIGH 60 ms, matching pwrseq-qcom-wcn / FuxiWifiLink.cpp:163)
	tlmmConfigPin(tlmm.va, kGpioWlanEn, 0u, 0u, 7u, true, false);
	IOSleep(150);
	tlmmConfigPin(tlmm.va, kGpioWlanEn, 0u, 3u, 7u, true, true);
	IOSleep(60);

	// 2. Enable PCIe0 core & PHY GDSCs (clear SW_COLLAPSE bit 0 on GDSCR + collapse vote)
	wr32(gcc.va, kGccCollapseVote, rd32(gcc.va, kGccCollapseVote) & ~((1u << 0) | (1u << 3)));
	wr32(gcc.va, kGccPcie0Gdscr,   rd32(gcc.va, kGccPcie0Gdscr)   & ~1u);
	wr32(gcc.va, kGccPcie0PhyGdsc, rd32(gcc.va, kGccPcie0PhyGdsc) & ~1u);
	bool gdscOk = false;
	for (unsigned i = 0; i < 2000u; ++i) {
		if ((rd32(gcc.va, kGccPcie0Gdscr) & (1u << 31)) &&
		    (rd32(gcc.va, kGccPcie0PhyGdsc) & (1u << 31))) {
			gdscOk = true;
			break;
		}
		IODelay(10);
	}
	if (!gdscOk) { gWifiStage = 9; return; }
	wr32(gcc.va, kGccPcie0Bcr, 1u);
	wr32(gcc.va, kGccPcie0PhyBcr, 1u);
	IODelay(1000);
	wr32(gcc.va, kGccPcie0Bcr, 0u);

	for (unsigned i = 0; i < sizeof(kPcie0Clks) / sizeof(kPcie0Clks[0]); ++i) {
		if (!enableVotedClk(gcc.va, kPcie0Clks[i])) {
			gWifiStage = 10;
			return;
		}
	}
	gWifiStage = 2;

	// 3. Enable TCSR PCIe0 refclk (0x01FD5100) and run QMP v6.5 PHY init (live.dts:21956)
	wr32(tcsr.va, kTcsrPcie0ClkRefOff, rd32(tcsr.va, kTcsrPcie0ClkRefOff) | 1u);
	IODelay(100);
	wr32(gcc.va, kGccPcie0PhyBcr, 0u);
	IODelay(200);
	for (unsigned i = 0; i < sizeof(kPhySeq) / sizeof(kPhySeq[0]); ++i) {
		wr32(phy.va, kPhySeq[i].off, kPhySeq[i].val);
	}
	// Enable pipe_clk_src -> PHY and gcc_pcie_0_pipe_clk BEFORE polling PCS_STATUS (0x214)
	// per Linux phy-qcom-qmp-pcie.c qmp_pcie_power_on().
	wr32(gcc.va, kGccPcie0PipeMux, 0u);
	(void)enableVotedClk(gcc.va, kPcie0PipeClk);
	bool phyOk = false;
	uint32_t lastPcs = 0;
	for (unsigned i = 0; i < 5000u; ++i) {
		lastPcs = rd32(phy.va, 0x214u);
		if ((lastPcs & (1u << 6)) == 0u) {
			phyOk = true;
			break;
		}
		IODelay(10);
	}
	gWifiPhyOk = phyOk ? 1u : 0u;
	if (!phyOk) { gWifiLinkSts = lastPcs; gWifiStage = 7; return; }
	gWifiStage = 3;

	// 4. PARF V2 + RC mode + BDF-to-SID (01:00.0 -> SID 0x1401) + DBI RC setup + PERST# + LTSSM
	// Matches Linux pcie-qcom.c (qcom_pcie_init_2_7_0 / qcom_pcie_config_sid_1_9_0) and SM8550 live.dts.
	wr32(parf.va, 0x0000u, (rd32(parf.va, 0x0000u) & ~(1u << 29)) | (1u << 6) | (1u << 10) | (1u << 12) | (1u << 13)); // SYS_CTRL: +MSTR_ACLK_CGC_DIS | SLV_WAKEUP_EN | MST_WAKEUP_EN
	wr32(parf.va, 0x0174u, rd32(parf.va, 0x0174u) | 0x13u);                     // MHI_CLK_RST: BYPASS | MSTR_AXI_CLK_EN | AHB_CLK_EN
	wr32(parf.va, 0x1000u, 0x4u);                                               // PARF_DEVICE_TYPE = RC
	wr32(parf.va, 0x0350u, static_cast<uint32_t>(kDbiPhys));                    // PARF_DBI_BASE_ADDR_V2
	wr32(parf.va, 0x0354u, 0u);                                                 // PARF_DBI_BASE_ADDR_V2_HI
	wr32(parf.va, 0x0634u, static_cast<uint32_t>(kDbiPhys + 0x1000u));          // PARF_ATU_BASE_ADDR
	wr32(parf.va, 0x0638u, 0u);                                                 // PARF_ATU_BASE_ADDR_HI
	wr32(parf.va, 0x0358u, 0u);                                                 // PARF_SLV_ADDR_SPACE_SIZE_V2
	wr32(parf.va, 0x035Cu, 0x80000000u);                                        // PARF_SLV_ADDR_SPACE_SIZE_V2_HI
	wr32(parf.va, 0x0020u, rd32(parf.va, 0x0020u) & ~(1u << 5));                // PM_CTRL: clr REQ_EXIT_L1
	wr32(parf.va, 0x01A8u, rd32(parf.va, 0x01A8u) | (1u << 31));                // PARF_AXI_MSTR_WR_ADDR_HALT_V2 EN
	// Program BDF-to-SID table (matching Linux pcie-qcom.c qcom_pcie_config_sid_1_9_0 & UniXNU-sheng):
	// base SID is hardwired 0x1400 on SM8550, offset=0.
	// CRC-8 (poly 0x07, MSB-first, init 0) over big-endian BDF {0x01, 0x00} = 0x15 -> maps EP 01:00.0 to SID 0x1401.
	for (uint32_t i = 0; i < 256u; ++i) {
		wr32(parf.va, 0x2000u + i * 4u, 0u);
	}
	wr32(parf.va, 0x2C00u, rd32(parf.va, 0x2C00u) & ~1u);                       // BDF_TO_SID_CFG: BYPASS=0
	wr32(parf.va, 0x2000u + (0x15u * 4u), (0x0100u << 16) | (1u << 8));         // BDF 01:00.0 -> SID +1 (0x1401)

	// Configure DBI RC bridge & clear RC BAR0/BAR1/PREF/IO windows so inbound EP DMA never collides.
	wr32(dbi.va, 0x08BCu, rd32(dbi.va, 0x08BCu) | 1u);                          // DBI_RO_WR_EN
	wr32(dbi.va, 0x0008u, 0x06040000u);                                         // Class = PCI-to-PCI bridge
	wr32(dbi.va, 0x0010u, 0u);                                                  // Clear RC BAR0
	wr32(dbi.va, 0x0014u, 0u);                                                  // Clear RC BAR1
	wr32(dbi.va, 0x0018u, 0x00010100u);                                         // Primary=0, Sec=1, Sub=1
	wr32(dbi.va, 0x001Cu, 0x000000F0u);                                         // Disable IO window
	wr32(dbi.va, 0x0024u, 0x0000FFF0u);                                         // Disable Prefetchable MEM window
	wr32(dbi.va, 0x0028u, 0u);                                                  // Prefetchable Base Upper 32b = 0
	wr32(dbi.va, 0x002Cu, 0u);                                                  // Prefetchable Limit Upper 32b = 0
	wr32(dbi.va, 0x08BCu, rd32(dbi.va, 0x08BCu) & ~1u);                         // clear DBI_RO_WR_EN

	tlmmConfigPin(tlmm.va, kGpioPerst, 0u, 0u, 0u, true, true);
	IOSleep(50);
	wr32(parf.va, 0x01B0u, rd32(parf.va, 0x01B0u) | (1u << 8)); // PARF_LTSSM_EN

	bool linkUp = false;
	for (unsigned i = 0; i < 200u; ++i) {
		uint32_t ltssm = rd32(parf.va, 0x01B0u) & 0x3Fu;
		uint32_t lnk   = rd32(dbi.va, 0x80u);
		gWifiLtssm = ltssm;
		gWifiLinkSts = lnk;
		if (ltssm == 0x11u || (lnk & (1u << 29))) {
			linkUp = true;
			break;
		}
		IOSleep(2);
	}
	if (!linkUp) { gWifiStage = 8; return; }
	gWifiStage = 4;

	// 5. Program iATU Outbound Region 0 (CFG0 -> Bus 1 Dev 0 Fn 0) and read VID/DID
	const uintptr_t iatu = dbi.va + 0x1000u;
	wr32(iatu, 0x008u, static_cast<uint32_t>(kEcamPhys & 0xFFFFFFFFu));
	wr32(iatu, 0x00Cu, 0u);
	wr32(iatu, 0x010u, static_cast<uint32_t>((kEcamPhys + 0xFFFFFu) & 0xFFFFFFFFu));
	wr32(iatu, 0x014u, 0x01000000u); // Bus 1, Dev 0, Fn 0
	wr32(iatu, 0x018u, 0u);
	wr32(iatu, 0x000u, 0x00000004u); // CTRL1: CFG0
	wr32(iatu, 0x004u, 0x80000000u); // CTRL2: REGION_EN
	IODelay(100);

	uint32_t viddid = rd32(ecam.va, 0x0u);
	gWifiVidDid = viddid;
	if (viddid != 0x110717CBu) {
		gWifiStage = 4u;
		return;
	}
	gWifiStage = 5u;

	// Stage 2/3 handoff to Ath12kWifiLegacy (NuwaWifiMhi.cpp + NuwaWifiNw.cpp):
	// Wait for NuwaAdsp LUN 4 reads to finish, mount modem_b/modem_a FAT16 once for
	// nuwa_wifi_firmware_get(), then hand off BAR0/SID/SMMU(0x80000000)/MHI/QMI/WMI.
	if (&nuwa_wifi_mhi_start != nullptr) {
		if (&nuwa_wifi_embedded_fw_get == nullptr) {
			if (&nuwa_adsp_lun4_done != nullptr) {
				for (unsigned w = 0; w < 200u && !nuwa_adsp_lun4_done(); ++w) {
					IOSleep(200);
				}
			}
			if (!gWifiModemFs.mountFromGpt(wifiUfsLun4Read, nullptr, "modem_b")) {
				(void)gWifiModemFs.mountFromGpt(wifiUfsLun4Read, nullptr, "modem_a");
			}
		}
		gWifiStage = 12u;
		nuwa_wifi_mhi_start(
		    reinterpret_cast<volatile uint32_t *>(iatu),
		    reinterpret_cast<volatile uint32_t *>(ecam.va),
		    reinterpret_cast<volatile uint32_t *>(dbi.va),
		    reinterpret_cast<volatile uint32_t *>(parf.va),
		    true);
		return;
	}

	// 6. Stage 2a: Probe EP BAR0 size mask cleanly via ECAM, program RC/EP MEM BAR0 (0x60400000 inside
	// sm8550.dtsi MEM window 0x60300000..0x64000000), iATU Region 1 (MEM), and read MHI/BHI registers.
	constexpr uint64_t kBar0Phys = 0x60400000ULL;
	constexpr uint64_t kBar0Size = 0x00200000ULL;
	wr32(ecam.va, 0x10u, 0xFFFFFFFFu);
	const uint32_t bar0Mask = rd32(ecam.va, 0x10u);
	wr32(dbi.va, 0x20u, 0x60506040u); // RC Memory Base=0x60400000, Limit=0x605FFFFF
	wr32(dbi.va, 0x04u, rd32(dbi.va, 0x04u) | 0x0006u); // RC MEM | BUS_MASTER
	wr32(ecam.va, 0x10u, static_cast<uint32_t>(kBar0Phys));
	wr32(ecam.va, 0x14u, 0u);
	wr32(ecam.va, 0x04u, rd32(ecam.va, 0x04u) | 0x0006u); // EP MEM | BUS_MASTER
	// Disable ASPM on EP PCIe capability (0x10) so link stays in L0 during PBL BHI DMA
	{
		uint8_t cap = static_cast<uint8_t>(rd32(ecam.va, 0x34u) & 0xFFu);
		for (unsigned g = 0; cap >= 0x40u && g < 48u; ++g) {
			const uint32_t w = rd32(ecam.va, cap);
			if ((w & 0xFFu) == 0x10u) {
				wr32(ecam.va, cap + 0x10u, rd32(ecam.va, cap + 0x10u) & ~3u);
				break;
			}
			cap = static_cast<uint8_t>((w >> 8) & 0xFFu);
		}
	}
	// iATU Outbound Region 1 at iatu + 0x200
	wr32(iatu, 0x208u, static_cast<uint32_t>(kBar0Phys));
	wr32(iatu, 0x20Cu, 0u);
	wr32(iatu, 0x210u, static_cast<uint32_t>(kBar0Phys + kBar0Size - 1u));
	wr32(iatu, 0x214u, static_cast<uint32_t>(kBar0Phys));
	wr32(iatu, 0x218u, 0u);
	wr32(iatu, 0x200u, 0x00000000u); // CTRL1: MEM
	wr32(iatu, 0x204u, 0x80000000u); // CTRL2: REGION_EN
	IODelay(100);

	gWifiMhiSt = bar0Mask;
	Region bar0;
	if (mapRegion(kBar0Phys, kBar0Size, bar0)) {
		const uint32_t mhiVer  = rd32(bar0.va, 0x08u);
		const uint32_t bhiOff  = rd32(bar0.va, 0x28u);
		const uint32_t bhieOff = rd32(bar0.va, 0x2Cu);
		uint32_t bhiEe = 0xFFFFFFFFu;
		if (bhiOff > 0u && (bhiOff & 3u) == 0u &&
		    static_cast<uint64_t>(bhiOff) + 0x40ULL <= kBar0Size) {
			bhiEe = rd32(bar0.va, bhiOff + 0x28u);
		}
		gWifiMhiVer = mhiVer;
		gWifiBhiOff = bhiOff;
		gWifiBhieOff = bhieOff;
		gWifiBhiEe  = bhiEe;
		if (mhiVer != 0u && mhiVer != 0xFFFFFFFFu) {
			gWifiStage = 12u;
		}

		// 7. Stage 2b: Load first 512 KiB of /image/kiwi/amss.bin from LUN 4 modem_b,
		// configure apps-smmu SID 0x1401 bypass, and run BHI SBL boot (EE=0 -> EE=1).
		// Wait until NuwaAdsp finishes its LUN 4 UFS reads so non-reentrant LUN 4 reads never collide.
		if (bhiEe == 0u && bhiOff > 0u && (bhiOff & 3u) == 0u &&
		    static_cast<uint64_t>(bhiOff) + 0x40ULL <= kBar0Size) {
			bool lun4Ready = true;
			if (&nuwa_adsp_lun4_done != nullptr) {
				lun4Ready = false;
				for (unsigned w = 0; w < 200u; ++w) {
					if (nuwa_adsp_lun4_done()) { lun4Ready = true; break; }
					IOSleep(200);
				}
			}
			if (lun4Ready) {
			NuwaModemFat::Fs &fs = gWifiModemFs;
			bool mounted = fs.mountFromGpt(wifiUfsLun4Read, nullptr, "modem_b");
			if (!mounted) mounted = fs.mountFromGpt(wifiUfsLun4Read, nullptr, "modem_a");
			uint16_t clus = 0;
			uint32_t fwSz = 0;
			if (mounted && fs.findInSubdir("kiwi", "amss.bin", &clus, &fwSz) && fwSz >= 0x80000u) {
				gWifiFwSz = fwSz;
				constexpr uint32_t kSblBytes   = 0x80000u;     // 512 KiB SBL segment (head of amss.bin)
				constexpr uint32_t kSblLowPhys = 0xD0100000u;  // Low 32-bit DRAM (unallocated gap 0xD0100000..0xD4D00000)
				constexpr uint32_t kMaxFwBytes = 0x780000u;    // 7.5 MiB max full amss.bin
				constexpr uint32_t kTableOff   = 0x780000u;    // +7.5 MiB: 4 KiB BHIe vector table
				constexpr uint32_t kCtxOff     = 0x781000u;    // +7.5 MiB + 4 KiB: 32 KiB MHI contexts + ER0/ER1/CR rings
				constexpr uint32_t kSinkOff    = 0x789000u;    // +7.5 MiB + 36 KiB: 4 KiB MSI sink page
				constexpr uint32_t kMapTotal   = 0x790000u;    // ~7.56 MiB total WC window
				const uint32_t fullFwBytes = (fwSz <= kMaxFwBytes) ? ((fwSz + 4095u) & ~4095u) : kSblBytes;
				IODeviceMemory *sblMem = IODeviceMemory::withRange(kSblLowPhys, kMapTotal);
				IOMemoryMap *sblMap = sblMem ? sblMem->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
				if (sblMem) sblMem->release();
				if (sblMap) {
					uint8_t *sblVa = reinterpret_cast<uint8_t *>(sblMap->getVirtualAddress());
					// Read full amss.bin cluster-by-cluster directly into WC low DRAM
					uint32_t rem = fullFwBytes, off = 0;
					uint16_t cur = clus;
					bool readOk = (sblVa != nullptr);
					unsigned guard = 0;
					while (readOk && rem > 0u && cur >= 2u && cur < 0xFFF8u && ++guard < 4096u) {
						const uint32_t baseLba = fs.dataStart + (static_cast<uint32_t>(cur - 2u) * fs.spc);
						for (uint32_t s = 0; s < fs.spc && rem >= 4096u; ++s) {
							if (!fs.readPartBlock(baseLba + s, sblVa + off)) { readOk = false; break; }
							off += 4096u; rem -= 4096u;
						}
						if (rem > 0u) cur = fs.nextCluster(cur);
					}
					if (readOk && rem == 0u) {
						uint32_t magic = 0;
						memcpy(&magic, sblVa, 4u);
						gWifiSblMagic = magic;
						__asm__ volatile("dsb sy" ::: "memory");
						Region smmu;
						if (mapRegion(0x15000000ULL, 0xD0000ULL, smmu)) {
							// Bind SID 0x1400 & 0x1401 to the shared bypass CB (banks - 1) using EXIDS-aware rules
							// (matching verified ADSP bypass CB & UniXNU-sheng pass-through stream 0x1401).
							const uint32_t idr0 = rd32(smmu.va, 0x20u);
							const uint32_t idr1 = rd32(smmu.va, 0x24u);
							const uint32_t smrCnt = (idr0 & 0xFFu) > 128u ? 128u : (idr0 & 0xFFu);
							const uint32_t banks = idr1 & 0xFFu;
							const uint32_t pages = 1u << (((idr1 >> 28) & 7u) + 1u);
							const bool hasExids = ((idr0 >> 8) & 1u) != 0u;
							bool smmuOk = false;
							if (smrCnt > 0u && banks >= 2u && banks <= 128u && (pages + banks) * 4096u <= 0xD0000u) {
								const uint32_t bank = banks - 1u;
								const uint32_t bOff = (pages + bank) * 4096u;
								if ((rd32(smmu.va, bOff) & 1u) == 0u) {
									if (rd32(smmu.va, 0x1000u + 4u * bank) != 0x10000u ||
									    (rd32(smmu.va, 0x1800u + 4u * bank) & 1u) == 0u) {
										wr32(smmu.va, bOff, 0u);
										wr32(smmu.va, 0x1800u + 4u * bank, 1u);
										wr32(smmu.va, 0x1000u + 4u * bank, 0x10000u);
									}
									static constexpr uint16_t kSids[2] = { 0x1400u, 0x1401u };
									smmuOk = true;
									for (unsigned k = 0; k < 2u; ++k) {
										uint32_t freeSlot = smrCnt;
										uint32_t matchSlot = smrCnt;
										for (uint32_t i = 0; i < smrCnt; ++i) {
											const uint32_t smr = rd32(smmu.va, 0x800u + 4u * i);
											const uint32_t s2cr = rd32(smmu.va, 0xC00u + 4u * i);
											const bool live = hasExids ? ((s2cr & (1u << 10)) != 0u) : ((smr & 0x80000000u) != 0u);
											if (live) {
												if ((smr & (hasExids ? 0xFFFFu : 0x7FFFu)) == kSids[k]) {
													matchSlot = i;
													break;
												}
											} else if (freeSlot == smrCnt) {
												freeSlot = i;
											}
										}
										const uint32_t targetSlot = (matchSlot < smrCnt) ? matchSlot : freeSlot;
										if (targetSlot < smrCnt) {
											wr32(smmu.va, 0xC00u + 4u * targetSlot, 0x00020000u);
											wr32(smmu.va, 0x800u + 4u * targetSlot, (hasExids ? 0u : 0x80000000u) | kSids[k]);
											wr32(smmu.va, 0xC00u + 4u * targetSlot, bank | (hasExids ? (1u << 10) : 0u));
										} else {
											smmuOk = false;
										}
									}
								}
							}
							if (smmuOk) {
							gWifiStage = 13u; // Bypass SMMU (SID 0x1400/0x1401) + low DRAM 0xD0100000 SBL ready
							// WCN7850 ath12k_pci_sw_reset() pre-BHI sequence (clear warm-boot cookie + global/MHI reset)
							uint32_t curWin = 0xFFFFFFFFu;
							auto chipRd = [&](uint32_t reg) -> uint32_t {
								if (reg < 0x80000u) return rd32(bar0.va, reg);
								const uint32_t win = (reg >> 19) & 0x3Fu;
								if (win != curWin) { wr32(bar0.va, 0x310Cu, 0x40000000u | win); (void)rd32(bar0.va, 0x310Cu); curWin = win; }
								if (reg >= 0x1E0E100u && reg <= 0x1E0EFFCu) return rd32(bar0.va, (reg - 0x1E0E100u) & 0x7FFFFu);
								return rd32(bar0.va, 0x80000u + (reg & 0x7FFFFu));
							};
							auto chipWr = [&](uint32_t reg, uint32_t val) {
								if (reg < 0x80000u) { wr32(bar0.va, reg, val); return; }
								const uint32_t win = (reg >> 19) & 0x3Fu;
								if (win != curWin) { wr32(bar0.va, 0x310Cu, 0x40000000u | win); (void)rd32(bar0.va, 0x310Cu); curWin = win; }
								if (reg >= 0x1E0E100u && reg <= 0x1E0EFFCu) wr32(bar0.va, (reg - 0x1E0E100u) & 0x7FFFFu, val);
								else wr32(bar0.va, 0x80000u + (reg & 0x7FFFFu), val);
							};
							uint32_t v = chipRd(0x1E081B0u);
							for (unsigned i = 0; v != 0x111u && i < 5u; ++i) {
								if (v == 0xFFFFFFFFu) IOSleep(5);
								chipWr(0x1E081B0u, 0x111u);
								v = chipRd(0x1E081B0u);
							}
							chipWr(0x1E40304u, chipRd(0x1E40304u) | 0x10u);
							IOSleep(5);
							chipWr(0x1E08228u, 0xFFFFFFFFu);
							chipWr(0x1F8031Cu, chipRd(0x1F8031Cu) & ~0x4u);
							chipWr(0x360u, 0u); chipWr(0x368u, 0u); chipWr(0x394u, 0u); chipWr(0x39Cu, 0u);
							IOSleep(10);
							chipWr(0x1F80504u, 0u);
							IOSleep(10);
							(void)chipRd(0x1F8060Cu);
							// Save EP BAR0 before PCIE_SOC_GLOBAL_RESET (0x3008)
							const uint32_t savedBarLo = rd32(ecam.va, 0x10u);
							const uint32_t savedBarHi = rd32(ecam.va, 0x14u);
							v = chipRd(0x3008u);
							chipWr(0x3008u, v | 1u); (void)chipRd(0x3008u);
							IOSleep(10);
							chipWr(0x3008u, v & ~1u); (void)chipRd(0x3008u);
							IOSleep(10);
							// Restore EP BAR0, disable ASPM, cap MaxReadReq=128B, and program EP MSI -> sink page
							wr32(ecam.va, 0x10u, savedBarLo);
							wr32(ecam.va, 0x14u, savedBarHi);
							wr32(ecam.va, 0x04u, (rd32(ecam.va, 0x04u) | 2u) & ~4u);
							const uint32_t sinkPa = kSblLowPhys + kSinkOff;
							memset(sblVa + kSinkOff, 0, 4096u);
							uint32_t capPtr = rd32(ecam.va, 0x34u) & 0xFCu;
							for (unsigned ci = 0; ci < 32u && capPtr >= 0x40u && capPtr < 0x100u; ++ci) {
								const uint32_t cw = rd32(ecam.va, capPtr);
								const uint8_t cid = static_cast<uint8_t>(cw & 0xFFu);
								if (cid == 0x10u) {
									// PCIe Cap: disable ASPM + set MaxReadReq = 128 B
									wr32(ecam.va, capPtr + 0x10u, rd32(ecam.va, capPtr + 0x10u) & ~3u);
									wr32(ecam.va, capPtr + 0x08u, rd32(ecam.va, capPtr + 0x08u) & ~(7u << 12));
								} else if (cid == 0x05u) {
									// MSI Cap: 4 vectors (MME=2), MSI Enable=1, addr=sinkPa, data=0
									const bool is64 = ((cw >> 16) & 0x80u) != 0u;
									wr32(ecam.va, capPtr + 0x04u, sinkPa);
									if (is64) {
										wr32(ecam.va, capPtr + 0x08u, 0u);
										wr32(ecam.va, capPtr + 0x0Cu, 0u);
									} else {
										wr32(ecam.va, capPtr + 0x08u, 0u);
									}
									const uint32_t ctrl = (((cw >> 16) & ~0x70u) | 0x20u | 1u);
									wr32(ecam.va, capPtr, (cw & 0xFFFFu) | (ctrl << 16));
								}
								capPtr = (cw >> 8) & 0xFCu;
							}
							wr32(bar0.va, 0x310Cu, 0x40000000u | (curWin == 0xFFFFFFFFu ? 0u : curWin));
							(void)rd32(bar0.va, 0x310Cu);
							// Exact FuxiWifiMhi.cpp:142: MHICTRL reset clears SYSERR left by PCIE_SOC_GLOBAL_RESET (0x3008)
							wr32(bar0.va, 0x38u, 2u);
							__asm__ volatile("dsb sy" ::: "memory");
							IOSleep(10);
							// Wait for MHI BHI/BHIE offsets valid & 200 ms settle (required by WCN7850 PBL)
							uint32_t curBhiOff = bhiOff;
							uint32_t curBhieOff = bhieOff;
							for (unsigned w = 0; w < 200u; ++w) {
								const uint32_t bo = rd32(bar0.va, 0x28u);
								const uint32_t be = rd32(bar0.va, 0x2Cu);
								if (bo >= 0x100u && bo < 0x200000u && (bo & 3u) == 0u &&
								    be >= 0x100u && be < 0x200000u && (be & 3u) == 0u) {
									curBhiOff = bo;
									curBhieOff = be;
									break;
								}
								IOSleep(5);
							}
							IOSleep(200);

							// Build MHI contexts & rings in 0xD0180000 and program MHI MMIO windows BEFORE BHI_IMGTXDB
							// (Without MHICTRLBASE/LIMIT & MHIDATABASE/LIMIT, WCN7850 PBL rejects BHI with 0xEF0E0003.)
							const uint32_t ctxPa = kSblLowPhys + kCtxOff;
							uint8_t *ctxVa = sblVa + kCtxOff;
							auto programMhiContexts = [&]() {
								memset(ctxVa, 0, 32768u);
								constexpr uint32_t kChOff   = 0u;
								constexpr uint32_t kEvOff   = 128u * 44u;          // 0x1600
								constexpr uint32_t kCmdOff  = kEvOff + 2u * 44u;
								constexpr uint32_t kRingOff = (kCmdOff + 44u + 4095u) & ~4095u; // 0x2000
								const uint64_t evBase0  = ctxPa + kRingOff;
								const uint64_t evLen0   = 32u * 16u;
								const uint64_t evBase1  = evBase0 + evLen0;
								const uint64_t evLen1   = 256u * 16u;
								const uint64_t cmdBase  = evBase1 + evLen1;
								const uint64_t cmdLen   = 8u * 16u;
								auto put32 = [&](uint32_t o, uint32_t val) { memcpy(ctxVa + o, &val, 4u); };
								auto put64 = [&](uint32_t o, uint64_t val) { memcpy(ctxVa + o, &val, 8u); };
								// ER0 (vec 1)
								put32(kEvOff + 0x00u, 0u);
								put32(kEvOff + 0x04u, 1u);
								put32(kEvOff + 0x08u, 1u);
								put64(kEvOff + 0x0Cu, evBase0);
								put64(kEvOff + 0x14u, evLen0);
								put64(kEvOff + 0x1Cu, evBase0);
								put64(kEvOff + 0x24u, evBase0 + evLen0 - 16u);
								// ER1 (vec 2, 1 ms intmod)
								put32(kEvOff + 44u + 0x00u, 1u << 16);
								put32(kEvOff + 44u + 0x04u, 1u);
								put32(kEvOff + 44u + 0x08u, 2u);
								put64(kEvOff + 44u + 0x0Cu, evBase1);
								put64(kEvOff + 44u + 0x14u, evLen1);
								put64(kEvOff + 44u + 0x1Cu, evBase1);
								put64(kEvOff + 44u + 0x24u, evBase1 + evLen1 - 16u);
								// Command Ring
								put64(kCmdOff + 0x0Cu, cmdBase);
								put64(kCmdOff + 0x14u, cmdLen);
								put64(kCmdOff + 0x1Cu, cmdBase);
								put64(kCmdOff + 0x24u, cmdBase);
								__asm__ volatile("dsb sy" ::: "memory");

								auto wrBar64 = [&](uint32_t o, uint64_t val) {
									wr32(bar0.va, o, static_cast<uint32_t>(val));
									wr32(bar0.va, o + 4u, static_cast<uint32_t>(val >> 32));
								};
								wrBar64(0x58u, ctxPa + kChOff);   // CCABAP
								wrBar64(0x60u, ctxPa + kEvOff);   // ECABAP
								wrBar64(0x68u, ctxPa + kCmdOff);  // CRCBAP
								wrBar64(0x80u, 0ULL);             // MHICTRLBASE
								wrBar64(0x88u, 0xFFFFFFFFULL);    // MHICTRLLIMIT
								wrBar64(0x98u, 0ULL);             // MHIDATABASE
								wrBar64(0xA0u, 0xFFFFFFFFULL);    // MHIDATALIMIT
								wr32(bar0.va, 0x10u, (rd32(bar0.va, 0x10u) & 0x0000FFFFu) | (2u << 16)); // MHICFG NER=2
								const uint32_t erdb = rd32(bar0.va, 0x20u);
								if (erdb >= 0x100u && (erdb & 7u) == 0u && erdb <= 0x200000u - 16u) {
									wrBar64(erdb + 0u, evBase0 + evLen0 - 16u);
									wrBar64(erdb + 8u, evBase1 + evLen1 - 16u);
								}
							};
							// Drain ER0/ER1 and advance ERDB (matching FuxiWifiMhi.cpp:173-192)
							uint64_t evAcked[2] = { 0ULL, 0ULL };
							auto eventAck = [&]() {
								const uint32_t erdb = rd32(bar0.va, 0x20u);
								if (erdb < 0x100u || (erdb & 7u) != 0u || erdb > 0x200000u - 16u) return;
								constexpr uint32_t kEvBaseOff = 128u * 44u;
								for (unsigned r = 0; r < 2u; ++r) {
									uint8_t *ectx = ctxVa + kEvBaseOff + r * 44u;
									uint64_t base = 0, len = 0, rp = 0;
									memcpy(&base, ectx + 12u, 8u);
									memcpy(&len,  ectx + 20u, 8u);
									memcpy(&rp,   ectx + 28u, 8u);
									if (!len || len > 4096u || (len & 15u) || (rp & 15u) ||
									    rp == evAcked[r] || rp < base || (rp - base) >= len) continue;
									evAcked[r] = rp;
									const uint64_t wp = (rp == base) ? (base + len - 16u) : (rp - 16u);
									memcpy(ectx + 36u, &wp, 8u);
									__asm__ volatile("dsb sy" ::: "memory");
									wr32(bar0.va, erdb + 8u * r, static_cast<uint32_t>(wp));
									wr32(bar0.va, erdb + 8u * r + 4u, static_cast<uint32_t>(wp >> 32));
								}
							};

							programMhiContexts();
							// Enable Bus Master on BOTH RC and EP right before BHI
							wr32(dbi.va,  0x04u, rd32(dbi.va,  0x04u) | 6u);
							wr32(ecam.va, 0x04u, rd32(ecam.va, 0x04u) | 6u);
							__asm__ volatile("dsb sy" ::: "memory");
							const uint32_t mhiStPre = rd32(bar0.va, 0x48u);
							if ((mhiStPre & 4u) || (((mhiStPre >> 8) & 0xFFu) == 0xFFu)) {
								wr32(bar0.va, 0x38u, 2u); // MHI_CTRL_RESET
								for (unsigned r = 0; r < 200u && (rd32(bar0.va, 0x38u) & 2u); ++r) IOSleep(5);
								programMhiContexts();
							}

							// Offer 512 KiB SBL via BHI (do NOT write BHI_STATUS before doorbell)
							wr32(bar0.va, curBhiOff + 0x20u, 0u);          // BHI_INTVEC = 0
							wr32(bar0.va, curBhiOff + 0x0Cu, 0u);          // BHI_IMGADDR_HIGH = 0
							wr32(bar0.va, curBhiOff + 0x08u, kSblLowPhys); // BHI_IMGADDR_LOW = 0xD0100000
							wr32(bar0.va, curBhiOff + 0x10u, kSblBytes);   // BHI_IMGSIZE = 512 KiB
							__asm__ volatile("dsb sy" ::: "memory");
							wr32(bar0.va, curBhiOff + 0x18u, 0x5EEDu);     // BHI_IMGTXDB = seq 0x5EED
							uint32_t st = 0, ee = 0;
							for (unsigned w = 0; w < 600u; ++w) {
								st = rd32(bar0.va, curBhiOff + 0x2Cu);
								ee = rd32(bar0.va, curBhiOff + 0x28u);
								if (st != 0xFFFFFFFFu && ((st >> 30) == 2u || (st >> 30) == 3u)) break;
								IOSleep(5);
							}
							if (st != 0xFFFFFFFFu && (st >> 30) == 2u) {
								// BHI transfer succeeded -> wait for MHI READY (bit 0), reprogram contexts, request M0 -> EE=1 (SBL)
								for (unsigned w = 0; w < 400u; ++w) {
									const uint32_t ms = rd32(bar0.va, 0x48u);
									if (ms != 0xFFFFFFFFu && (rd32(bar0.va, 0x38u) & 2u) == 0u && (ms & 1u) != 0u) break;
									IOSleep(5);
								}
								gWifiMhiSt = rd32(bar0.va, 0x48u);
								programMhiContexts();
								wr32(bar0.va, 0x38u, (rd32(bar0.va, 0x38u) & ~0xFF02u) | (2u << 8)); // MHI_STATE_M0
								for (unsigned w = 0; w < 600u; ++w) {
									eventAck();
									const uint32_t ms = rd32(bar0.va, 0x48u);
									ee = rd32(bar0.va, curBhiOff + 0x28u);
									if (ms != 0xFFFFFFFFu && (((ms >> 8) & 0xFFu) == 2u) && (ee == 1u || ee == 2u)) break;
									IOSleep(5);
								}
								gWifiMhiSt = rd32(bar0.va, 0x48u);
							}
							gWifiBhiSt = st;
							gWifiBhiEe = ee;
							gWifiBhiErr = rd32(bar0.va, bhiOff + 0x30u);
							gWifiBhiDbg1 = rd32(bar0.va, bhiOff + 0x34u);
							gWifiBhiDbg2 = rd32(bar0.va, bhiOff + 0x38u);
							gWifiBhiDbg3 = rd32(bar0.va, bhiOff + 0x3Cu);
							gWifiSmmuGfsr = rd32(smmu.va, 0x48u); // GFSR
							gWifiSmmuGlobal = (rd32(smmu.va, 0x48u) & 0xFFFFu) | ((rd32(smmu.va, 0x54u) & 0xFFFFu) << 16);
							if (ee == 1u) {
								gWifiMhiVer = rd32(bar0.va, 0x08u);
								gWifiStage = 14u; // SBL reached!
								// Stage 2b: Offer full amss.bin via BHIe vector table -> EE=2 (AMSS Mission Mode)
								if (fwSz > kSblBytes && fwSz <= kMaxFwBytes && curBhieOff >= 0x100u && curBhieOff < 0x200000u) {
									struct BhieEntry { uint64_t addr; uint64_t size; };
									BhieEntry *tbl = reinterpret_cast<BhieEntry *>(sblVa + kTableOff);
									uint32_t entries = 0u;
									uint32_t pos = 0u;
									while (pos < fwSz && entries < 256u) {
										const uint32_t chunk = (fwSz - pos > 0x20000u) ? 0x20000u : (fwSz - pos);
										tbl[entries].addr = static_cast<uint64_t>(kSblLowPhys + pos);
										tbl[entries].size = static_cast<uint64_t>(chunk);
										entries++;
										pos += chunk;
									}
									__asm__ volatile("dsb sy" ::: "memory");
									const uint32_t tablePa = kSblLowPhys + kTableOff;
									constexpr uint32_t kBhieSeq = 0x5EEEu;
									wr32(bar0.va, curBhieOff + 0x30u, 0u);              // BHIE_TXVECADDR_HIGH
									wr32(bar0.va, curBhieOff + 0x2Cu, tablePa);         // BHIE_TXVECADDR_LOW
									wr32(bar0.va, curBhieOff + 0x34u, entries * 16u);   // BHIE_TXVECSIZE
									__asm__ volatile("dsb sy" ::: "memory");
									wr32(bar0.va, curBhieOff + 0x3Cu, kBhieSeq);        // BHIE_TXVECDB
									uint32_t txSt = 0u;
									for (unsigned w = 0; w < 2400u; ++w) {
										eventAck();
										txSt = rd32(bar0.va, curBhieOff + 0x44u);       // BHIE_TXVECSTATUS
										if (txSt != 0xFFFFFFFFu && (txSt & 0x3FFFFFFFu) == kBhieSeq &&
										    ((txSt >> 30) == 2u || (txSt >> 30) == 3u)) {
											break;
										}
										IOSleep(5);
									}
									gWifiBhiSt = txSt;
									if (txSt != 0xFFFFFFFFu && (txSt >> 30) == 2u) {
										for (unsigned w = 0; w < 1000u; ++w) {
											eventAck();
											ee = rd32(bar0.va, curBhiOff + 0x28u);
											if (ee == 2u) break;
											IOSleep(5);
										}
										gWifiBhiEe = ee;
										gWifiMhiSt = rd32(bar0.va, 0x48u);
										if (ee == 2u) {
											gWifiStage = 15u; // AMSS Mission Mode reached!
										}
									}
								}
							}
							}
						}
					}
					sblMap->release();
				}
			}
			}
		}
	}
}

}  // namespace

extern "C" int nuwa_wifi_firmware_get(const char *name, const uint8_t **data, size_t *size) {
	if (!name || !data || !size) return -1;
	struct FwCache { char name[32]; uint8_t *buf; size_t len; };
	static FwCache cache[8] = {};
	for (unsigned i = 0; i < 8u; ++i) {
		if (cache[i].buf && strcmp(cache[i].name, name) == 0) {
			*data = cache[i].buf;
			*size = cache[i].len;
			return 0;
		}
	}
	const char *cands[5] = { name, nullptr, nullptr, nullptr, nullptr };
	if (strcmp(name, "board.bin") == 0) {
		cands[1] = "bdwlan.elf";
		cands[2] = "bdwlan.e01";
		cands[3] = "bdwlan.bin";
	}
	uint16_t clus = 0;
	uint32_t sz = 0;
	bool found = false;
	for (unsigned c = 0; c < 4u && cands[c]; ++c) {
		if (gWifiModemFs.findInSubdir("kiwi", cands[c], &clus, &sz) && sz > 0u && sz <= (12u << 20)) {
			found = true;
			break;
		}
	}
	if (!found) return -1;
	uint8_t *buf = static_cast<uint8_t *>(IOMallocData(sz));
	if (!buf) return -1;
	uint32_t rem = sz, off = 0u;
	unsigned guard = 0u;
	while (rem > 0u && clus >= 2u && clus < 0xFFF8u && ++guard < 8192u) {
		const uint32_t baseLba = gWifiModemFs.dataStart + (static_cast<uint32_t>(clus - 2u) * gWifiModemFs.spc);
		for (uint32_t s = 0; s < gWifiModemFs.spc && rem > 0u; ++s) {
			if (!gWifiModemFs.readPartBlock(baseLba + s, gWifiModemFs.secBuf)) {
				IOFreeData(buf, sz);
				return -1;
			}
			const uint32_t take = (rem < 4096u) ? rem : 4096u;
			memcpy(buf + off, gWifiModemFs.secBuf, take);
			off += take;
			rem -= take;
		}
		if (rem > 0u) clus = gWifiModemFs.nextCluster(clus);
	}
	if (rem != 0u) {
		IOFreeData(buf, sz);
		return -1;
	}
	for (unsigned i = 0; i < 8u; ++i) {
		if (!cache[i].buf) {
			strlcpy(cache[i].name, name, sizeof(cache[i].name));
			cache[i].buf = buf;
			cache[i].len = sz;
			break;
		}
	}
	*data = buf;
	*size = sz;
	return 0;
}

extern "C" bool nuwa_wifi_wcn_ready(void) {
	return gWifiRailsOk >= 6u && (gWifiStage == 12u || gWifiStage >= 15u);
}

extern "C" void nuwa_wifi_start(void) {
	if (gStarted) return;
	gStarted = true;
	uint32_t en = 1u;
	(void)PE_parse_boot_argn("nuwa-wifi", &en, sizeof(en));
	if (en == 0u) {
		return;
	}
	if (&nuwa_wifi_publish_mac != nullptr) nuwa_wifi_publish_mac();
	if (&nuwa_wifi_dma_reserve != nullptr) nuwa_wifi_dma_reserve();
	thread_t th = nullptr;
	if (kernel_thread_start(wifiBringupThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_wifi_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	uint32_t nwStart = 0, nwSt = 0, nwScans = 0, nwBss = 0, nwMsi = 0;
	int32_t nwRc = -99, nwErr = 0;
	int32_t prepRc = (&nuwa_wifi_mhi_prep_rc != nullptr) ? nuwa_wifi_mhi_prep_rc() : -99;
	if (&nuwa_wifi_nw_status != nullptr) {
		nuwa_wifi_nw_status(&nwStart, &nwRc, &nwSt, &nwScans, &nwBss, &nwMsi, &nwErr);
	}
	char diag[160] = "";
	if (&nuwa_wifi_nw_diag != nullptr) {
		nuwa_wifi_nw_diag(diag, sizeof(diag));
	}
	snprintf(buf, cap,
	         "WIFI st=%u rails=%u/8 sn7=%u phy=%u ltssm=%02x lnk=%x id=%08x nw=%d/%u/%d/%u/%u/%u/%u/%d %s",
	         static_cast<unsigned>(gWifiStage),
	         static_cast<unsigned>(gWifiRailsOk),
	         static_cast<unsigned>(gWifiSn7Ok),
	         static_cast<unsigned>(gWifiPhyOk),
	         static_cast<unsigned>(gWifiLtssm),
	         static_cast<unsigned>(gWifiLinkSts),
	         static_cast<unsigned>(gWifiVidDid),
	         static_cast<int>(prepRc),
	         static_cast<unsigned>(nwStart),
	         static_cast<int>(nwRc),
	         static_cast<unsigned>(nwSt),
	         static_cast<unsigned>(nwScans),
	         static_cast<unsigned>(nwBss),
	         static_cast<unsigned>(nwMsi),
	         static_cast<int>(nwErr),
	         diag);
}
