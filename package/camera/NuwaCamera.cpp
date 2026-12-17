// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) Front/Rear Camera Stage 1 read-only CCI Sensor Chip ID probe.
// Uses GCC_CAMERA_{AHB,HF_AXI,SF_AXI,XO}_CLK -> CAM_CC_TITAN_TOP_GDSC ->
// PLL-free 19.2 MHz P_BI_TCXO CCI0/CCI1 + MCLK1..4 -> RPMh VRM + GPIO LDOs ->
// 3-word Qualcomm CCI I2C 16-bit register reads for OV32C (front), IMX989 (wide),
// S5KJN1 (tele), and S5KJN1 (ultrawide). Safe read-only bring-up probe.
#include "NuwaCamera.h"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
extern volatile uint32_t native_legacy_swapstat[16];
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
}

namespace {

constexpr uint64_t kGccPhys     = 0x00100000ULL;
constexpr uint64_t kGccSize     = 0x00030000ULL; // covers 0x26004..0x26028
constexpr uint64_t kTlmmPhys    = 0x0F100000ULL;
constexpr uint64_t kTlmmSize    = 0x000E0000ULL; // covers GPIO 0..223 (incl. 208/209)
constexpr uint64_t kCmdDbPhys   = 0x81C60000ULL;
constexpr uint64_t kCmdDbSize   = 0x00020000ULL;
constexpr uint64_t kRscDrv2Phys = 0x17A20000ULL;
constexpr uint64_t kRscDrv2Size = 0x00010000ULL;
constexpr uint64_t kCamCcPhys   = 0x0ADE0000ULL;
constexpr uint64_t kCamCcSize   = 0x00020000ULL;
constexpr uint64_t kCci0Phys    = 0x0AC15000ULL;
constexpr uint64_t kCci1Phys    = 0x0AC16000ULL;
constexpr uint64_t kCciSize     = 0x00001000ULL;

// GCC camera branch clocks (0x00100000 + off)
constexpr uint32_t kGccCamAhb   = 0x26004u;
constexpr uint32_t kGccCamHfAxi = 0x26010u;
constexpr uint32_t kGccCamSfAxi = 0x2601Cu;
constexpr uint32_t kGccCamXo    = 0x26028u;

// CAM_CC offsets (0x0ADE0000 + off)
constexpr uint32_t kCamGdscTitanTop  = 0x14058u;
constexpr uint32_t kCamSlowAhbRcg    = 0x10148u;
constexpr uint32_t kCamCoreAhbCbcr   = 0x1406Cu;
constexpr uint32_t kCamCpasAhbCbcr   = 0x13C90u;
constexpr uint32_t kCamNocAxiRcg     = 0x13DE0u;
constexpr uint32_t kCamNocAxiCbcr    = 0x13F0Cu;
constexpr uint32_t kCamCci0Rcg       = 0x13900u;
constexpr uint32_t kCamCci0Cbcr      = 0x13A2Cu;
constexpr uint32_t kCamCci1Rcg       = 0x13A30u;
constexpr uint32_t kCamCci1Cbcr      = 0x13B5Cu;
constexpr uint32_t kCamMclk1Rcg      = 0x15130u;
constexpr uint32_t kCamMclk1Cbcr     = 0x1525Cu;
constexpr uint32_t kCamMclk2Rcg      = 0x15260u;
constexpr uint32_t kCamMclk2Cbcr     = 0x1538Cu;
constexpr uint32_t kCamMclk3Rcg      = 0x15390u;
constexpr uint32_t kCamMclk3Cbcr     = 0x154BCu;
constexpr uint32_t kCamMclk4Rcg      = 0x154C0u;
constexpr uint32_t kCamMclk4Cbcr     = 0x155ECu;

struct Region {
	OSSharedPtr<IOMemoryMap> keep;
	uintptr_t va = 0;
};

static volatile uint32_t gCamStage = 0; // 0=idle, 1=gcc, 2=gdsc, 3=cci_hw, 4=probed
static volatile uint32_t gCamCci0Ver = 0;
static volatile uint32_t gCamCci1Ver = 0;
static volatile uint32_t gCamFrontId = 0;
static volatile uint32_t gCamWideId  = 0;
static volatile uint32_t gCamTeleId  = 0;
static volatile uint32_t gCamUltraId = 0;
static volatile uint32_t gCamRailsOk = 0;
static volatile uint32_t gCamFrontPin = 0;
static volatile uint32_t gCamLastIrq = 0;
static volatile uint32_t gCamErrMask = 0;
static bool gCamStarted = false;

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

bool rpmhSetVrm(uintptr_t rsc, uint32_t resAddr, uint32_t mv, uint32_t mode, uint32_t en) {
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
	const uint32_t nCmds = (mode != 0u) ? 3u : 2u;
	const uint32_t addrs[3] = { resAddr, (mode != 0u) ? (resAddr + 8u) : (resAddr + 4u), resAddr + 4u };
	const uint32_t datas[3] = { mv, (mode != 0u) ? mode : en, en };
	for (unsigned i = 0; i < nCmds; ++i) {
		wr32(t, 0x34u + i * 24u, msgId);
		wr32(t, 0x38u + i * 24u, addrs[i]);
		wr32(t, 0x3Cu + i * 24u, datas[i]);
	}
	const uint32_t mask = (nCmds == 3u) ? 7u : 3u;
	wr32(t, 0x20u, mask);
	wr32(t, 0x2Cu, mask);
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
                   uint32_t drv, bool oe, bool outHigh, bool forceAppsEgpio) {
	const uint32_t off = gpio * 0x1000u;
	const uint32_t cur = rd32(tlmm, off);
	if (oe) {
		wr32(tlmm, off + 4u, outHigh ? (1u << 1) : 0u);
	}
	uint32_t cfg = (pull & 3u) | ((func & 0xFu) << 2) | ((drv & 7u) << 6) | (oe ? (1u << 9) : 0u);
	// SM8550: preserve/set EGPIO_ENABLE (bit 12) when EGPIO_PRESENT (bit 11) or forceAppsEgpio
	if (forceAppsEgpio || (cur & (1u << 11))) {
		cfg |= (1u << 12);
	}
	wr32(tlmm, off, cfg);
}

bool enableCbcr(uintptr_t base, uint32_t off, bool pollOff) {
	wr32(base, off, rd32(base, off) | 1u);
	if (!pollOff) { IODelay(20); return true; }
	for (unsigned i = 0; i < 2000u; ++i) {
		if ((rd32(base, off) & (1u << 31)) == 0u) return true;
		IODelay(10);
	}
	return false;
}

void setRcgXo(uintptr_t camcc, uint32_t rcgOff) {
	// P_BI_TCXO = SRC_SEL 0, HID_DIV 1 (19.2 MHz); force ROOT_EN (bit 1) + UPDATE (bit 0)
	wr32(camcc, rcgOff + 4u, 0u);
	wr32(camcc, rcgOff, rd32(camcc, rcgOff) | 3u);
	for (unsigned i = 0; i < 1000u && (rd32(camcc, rcgOff) & 1u) != 0u; ++i) IODelay(5);
}

bool cciResetAndInit(uintptr_t cci) {
	wr32(cci, 0x0C04u, 0xFFFFFFFFu); // Unmask ALL IRQ_MASK_0 bits (incl. NACK/ARB_LOST/RD_DONE)
	wr32(cci, 0x0C08u, 0xFFFFFFFFu);
	wr32(cci, 0x0C00u, 1u);
	wr32(cci, 0x0004u, 0x03F73F7Fu); // CCI_RESET_CMD (0x0004)
	bool ok = false;
	for (unsigned i = 0; i < 2000u; ++i) {
		if (rd32(cci, 0x0C0Cu) & (1u << 24)) { ok = true; break; }
		IODelay(10);
	}
	wr32(cci, 0x0C08u, 0xFFFFFFFFu);
	wr32(cci, 0x0C00u, 1u);
	// Mainline Linux drivers/i2c/busses/i2c-qcom-cci.c: CCI_I2C_Mm_SCL_CTL = 0x100 + 0x100*m
	for (uint32_t m = 0; m < 2u; ++m) {
		const uint32_t mb = 0x0100u + m * 0x100u;
		wr32(cci, mb + 0x00u, 0x00C900AEu); // SCL_CTL
		wr32(cci, mb + 0x04u, 0x00CC00E7u); // SDA_CTL_0
		wr32(cci, mb + 0x08u, 0x001600A2u); // SDA_CTL_1
		wr32(cci, mb + 0x0Cu, 0x000000E3u); // SDA_CTL_2
		wr32(cci, mb + 0x10u, 0x00000063u); // MISC_CTL
	}
	return ok;
}

bool cciReadReg16(uintptr_t cci, uint32_t master, uint8_t addr7, uint16_t reg, uint16_t *outVal) {
	const uint32_t rdDone = (master == 0u) ? (1u << 0)  : (1u << 12);
	const uint32_t errBit = 0xFE000000u; // All CCI M0/M1 error/NACK/ARB_LOST bits (25..31)
	// Mainline Linux i2c-qcom-cci.c: Q0 EXEC_WORD_CNT=0x300, CUR_WORD_CNT=0x304, LOAD_DATA=0x310;
	// READ_DATA=0x118 + m*0x100; QUEUE_START=0x0008.
	const uint32_t qCnt   = 0x0300u + master * 0x200u;
	const uint32_t qCur   = 0x0304u + master * 0x200u;
	const uint32_t qLoad  = 0x0310u + master * 0x200u;
	const uint32_t rdReg  = 0x0118u + master * 0x100u;
	wr32(cci, 0x0C08u, 0xFFFFFFFFu);
	wr32(cci, 0x0C00u, 1u);

	// Mainline Linux drivers/i2c/busses/i2c-qcom-cci.c command opcodes:
	// SET_PARAM=1 (sid=addr7<<4), REPORT=8, WRITE=9, READ=10.
	const uint32_t w0 = 1u | (static_cast<uint32_t>(addr7 & 0x7Fu) << 4);
	const uint32_t w1 = 9u | (2u << 4) | (static_cast<uint32_t>(reg >> 8) << 8) | (static_cast<uint32_t>(reg & 0xFFu) << 16);
	const uint32_t w2 = 10u | (2u << 4); // 2-byte CCI_I2C_READ
	wr32(cci, qLoad, w0);
	wr32(cci, qLoad, w1);
	wr32(cci, qLoad, w2);
	wr32(cci, qCnt, 3u);
	wr32(cci, 0x0008u, (master == 0u) ? (1u << 0) : (1u << 2));

	for (unsigned i = 0; i < 4000u; ++i) {
		const uint32_t st = rd32(cci, 0x0C0Cu);
		if (st & errBit) {
			gCamLastIrq = st;
			(void)cciResetAndInit(cci);
			return false;
		}
		if (st & rdDone) {
			const uint32_t raw = rd32(cci, rdReg);
			wr32(cci, 0x0C08u, rdDone);
			wr32(cci, 0x0C00u, 1u);
			*outVal = static_cast<uint16_t>(((raw & 0xFFu) << 8) | ((raw >> 8) & 0xFFu));
			return true;
		}
		IODelay(10);
	}
	gCamLastIrq = 0x80000000u | (rd32(cci, qCur) & 0xFFFFu);
	(void)cciResetAndInit(cci);
	return false;
}

bool cciScanReg16(uintptr_t cci, uint32_t master, uint16_t reg, uint8_t *outAddr, uint16_t *outId) {
	// Fast 7-bit I2C scan over common camera sensor addresses (0x08..0x77)
	static constexpr uint8_t kCommon[] = {
		0x10u, 0x1Au, 0x20u, 0x2Du, 0x30u, 0x34u, 0x36u, 0x3Cu, 0x3Du, 0x56u, 0x6Cu, 0x6Eu
	};
	uint16_t v = 0;
	for (unsigned i = 0; i < sizeof(kCommon); ++i) {
		if (cciReadReg16(cci, master, kCommon[i], reg, &v) && v != 0u && v != 0xFFFFu) {
			if (outAddr) *outAddr = kCommon[i];
			if (outId) *outId = v;
			return true;
		}
	}
	return false;
}

void cameraProbeThread(void *, wait_result_t) {
	// Wait until lock screen is settled (flips >= 15) + ADSP LUN4 done + 8s settle so
	// camera probe never overlaps cold boot, ADSP, Speaker, or Wi-Fi bring-up.
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 15u) {
		IOSleep(500);
	}
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned w = 0; w < 200u && !nuwa_adsp_lun4_done(); ++w) {
			IOSleep(200);
		}
	}
	IOSleep(8000);

	Region gcc, tlmm, cmddb, rsc, camcc, cci0, cci1;
	if (!mapRegion(kGccPhys, kGccSize, gcc) ||
	    !mapRegion(kTlmmPhys, kTlmmSize, tlmm) ||
	    !mapRegion(kCmdDbPhys, kCmdDbSize, cmddb) ||
	    !mapRegion(kRscDrv2Phys, kRscDrv2Size, rsc) ||
	    !mapRegion(kCamCcPhys, kCamCcSize, camcc) ||
	    !mapRegion(kCci0Phys, kCciSize, cci0) ||
	    !mapRegion(kCci1Phys, kCciSize, cci1)) {
		gCamErrMask |= 1u;
		return;
	}

	// 1. Enable GCC camera AHB (BRANCH_HALT_DELAY/HWCG) + XO + AXI clocks BEFORE touching CAM_CC
	(void)enableCbcr(gcc.va, kGccCamAhb, false);
	if (!enableCbcr(gcc.va, kGccCamXo, true)) {
		gCamCci0Ver = rd32(gcc.va, kGccCamAhb);
		gCamCci1Ver = rd32(gcc.va, kGccCamXo);
		gCamErrMask |= 2u;
		return;
	}
	(void)enableCbcr(gcc.va, kGccCamHfAxi, false);
	(void)enableCbcr(gcc.va, kGccCamSfAxi, false);
	gCamStage = 1u;

	// 2. Enable CAM_CC TITAN_TOP GDSC & core/CPAS/CCI clocks on 19.2 MHz P_BI_TCXO
	wr32(camcc.va, kCamGdscTitanTop, rd32(camcc.va, kCamGdscTitanTop) & ~1u);
	bool gdscOk = false;
	for (unsigned i = 0; i < 2000u; ++i) {
		if (rd32(camcc.va, kCamGdscTitanTop) & (1u << 31)) { gdscOk = true; break; }
		IODelay(10);
	}
	if (!gdscOk) { gCamErrMask |= 4u; return; }
	setRcgXo(camcc.va, kCamSlowAhbRcg);
	setRcgXo(camcc.va, kCamNocAxiRcg);
	setRcgXo(camcc.va, kCamCci0Rcg);
	setRcgXo(camcc.va, kCamCci1Rcg);
	(void)enableCbcr(camcc.va, kCamCoreAhbCbcr, false);
	(void)enableCbcr(camcc.va, kCamCpasAhbCbcr, true);
	(void)enableCbcr(camcc.va, kCamNocAxiCbcr, true);
	if (!enableCbcr(camcc.va, kCamCci0Cbcr, true) || !enableCbcr(camcc.va, kCamCci1Cbcr, true)) {
		gCamErrMask |= 8u;
		return;
	}
	gCamStage = 2u;

	// 3. Verify CCI0 & CCI1 HW versions and reset both controllers
	gCamCci0Ver = rd32(cci0.va, 0x0000u);
	gCamCci1Ver = rd32(cci1.va, 0x0000u);
	if (!cciResetAndInit(cci0.va)) gCamErrMask |= 0x10u;
	if (!cciResetAndInit(cci1.va)) gCamErrMask |= 0x20u;
	gCamStage = 3u;

	// Configure CCI I2C pins (func=1, pull-up=3, drv=0 2mA, oe=0)
	tlmmConfigPin(tlmm.va, 110u, 1u, 3u, 0u, false, false, false); // CCI0 M0 SDA (Tele)
	tlmmConfigPin(tlmm.va, 111u, 1u, 3u, 0u, false, false, false); // CCI0 M0 SCL
	tlmmConfigPin(tlmm.va, 112u, 1u, 3u, 0u, false, false, false); // CCI0 M1 SDA (Wide)
	tlmmConfigPin(tlmm.va, 113u, 1u, 3u, 0u, false, false, false); // CCI0 M1 SCL
	tlmmConfigPin(tlmm.va, 114u, 1u, 3u, 0u, false, false, false); // CCI1 M0 SDA (Ultra)
	tlmmConfigPin(tlmm.va, 115u, 1u, 3u, 0u, false, false, false); // CCI1 M0 SCL

	const volatile uint8_t *cdb = reinterpret_cast<const volatile uint8_t *>(cmddb.va);
	auto railOn = [&](const char *name, uint32_t mv, uint32_t mode) -> bool {
		uint32_t addr = 0;
		if (cmdDbFind(cdb, name, addr) && rpmhSetVrm(rsc.va, addr, mv, mode, 1u)) {
			gCamRailsOk = gCamRailsOk + 1u;
			return true;
		}
		return false;
	};

	// Enable shared cam_vio (L5M 1.8V, no qcom,supported-modes -> mode=0) + BOB2 (3.104V)
	(void)railOn("ldom5", 1800u, 0u);
	if (!railOn("bobb2", 3104u, 0u)) (void)railOn("bob2", 3104u, 0u);
	IOSleep(5);

	// 4a. Probe Front OV32C (CCI1 M1, MCLK4 gpio104, reset gpio120 EGPIO, L3M 2800mV -> L5M 1800mV -> L1M 1104mV)
	// Power rails FIRST, then configure gpio208/209 (aon_cci, EGPIO bit12=1) after cam_vio (L5M) is up.
	tlmmConfigPin(tlmm.va, 120u, 0u, 0u, 0u, true, false, true);
	const bool rL3 = railOn("ldom3", 2800u, 0u);
	IOSleep(2);
	const bool rL5 = railOn("ldom5", 1800u, 0u);
	IOSleep(2);
	const bool rL1 = railOn("ldom1", 1104u, 4u);
	IOSleep(2);
	tlmmConfigPin(tlmm.va, 208u, 1u, 3u, 0u, false, false, true);  // CCI1 M1 SDA (Front, AON EGPIO)
	tlmmConfigPin(tlmm.va, 209u, 1u, 3u, 0u, false, false, true);  // CCI1 M1 SCL (Front, AON EGPIO)
	IOSleep(2);
	const uint32_t cfg208 = rd32(tlmm.va, 208u * 0x1000u) & 0x1FFFu;
	const uint32_t in208  = rd32(tlmm.va, 208u * 0x1000u + 4u) & 1u;
	const uint32_t in209  = rd32(tlmm.va, 209u * 0x1000u + 4u) & 1u;
	const uint32_t rMask  = (rL3 ? 1u : 0u) | (rL5 ? 2u : 0u) | (rL1 ? 4u : 0u);
	__atomic_store_n(&gCamFrontPin, (rMask << 20) | (in209 << 17) | (in208 << 16) | cfg208, __ATOMIC_RELEASE);
	tlmmConfigPin(tlmm.va, 104u, 2u, 0u, 1u, false, false, false); // func=2: cam_aon_mclk4 (pinctrl-sm8550.c)
	setRcgXo(camcc.va, kCamMclk4Rcg);
	(void)enableCbcr(camcc.va, kCamMclk4Cbcr, true);
	IOSleep(5);
	tlmmConfigPin(tlmm.va, 120u, 0u, 0u, 0u, true, true, true);
	IOSleep(15);
	gCamLastIrq = 0u;
	uint16_t id = 0;
	uint8_t hitAddr = 0;
	if (cciScanReg16(cci1.va, 1u, 0x300Au, &hitAddr, &id) ||
	    cciScanReg16(cci1.va, 1u, 0x0000u, &hitAddr, &id)) {
		gCamFrontId = (static_cast<uint32_t>(hitAddr) << 16) | id;
	} else {
		// Probe OV32C alternate 7-bit addrs (0x21/0x22) and co-located qcom,eeprom1 (0x50..0x57) to isolate bus vs sensor
		static constexpr uint8_t kFrontExtra[] = { 0x21u, 0x22u, 0x50u, 0x51u, 0x52u, 0x53u, 0x54u, 0x55u, 0x56u, 0x57u };
		for (unsigned i = 0; i < sizeof(kFrontExtra); ++i) {
			const uint16_t reg = (kFrontExtra[i] < 0x50u) ? 0x300Au : 0x0000u;
			if (cciReadReg16(cci1.va, 1u, kFrontExtra[i], reg, &id)) {
				gCamFrontId = (static_cast<uint32_t>(kFrontExtra[i]) << 16) | id;
				break;
			}
		}
		if (gCamFrontId == 0u) {
			// Record CCI1 M1 outcome before rear probes overwrite gCamLastIrq:
			// bit 8 = timeout (0x80000000), bit 9 = NACK/err (0xFE000000)
			if (gCamLastIrq & 0x80000000u) gCamErrMask |= 0x100u;
			if (gCamLastIrq & 0x7E000000u) gCamErrMask |= 0x200u;
		}
	}
	tlmmConfigPin(tlmm.va, 120u, 0u, 0u, 0u, true, false, true);

	// 4b. Probe Rear Wide IMX989 (CCI0 M1, MCLK2 gpio102, reset gpio118, L2M 1056mV + L14B + gpio69 + gpio66)
	tlmmConfigPin(tlmm.va, 118u, 0u, 0u, 0u, true, false, false);
	railOn("ldom2", 1056u, 4u);
	railOn("ldob14", 3104u, 4u);
	tlmmConfigPin(tlmm.va, 69u, 0u, 0u, 0u, true, true, false);
	tlmmConfigPin(tlmm.va, 66u, 0u, 0u, 0u, true, true, false);
	tlmmConfigPin(tlmm.va, 102u, 1u, 0u, 0u, false, false, false);
	setRcgXo(camcc.va, kCamMclk2Rcg);
	(void)enableCbcr(camcc.va, kCamMclk2Cbcr, true);
	IOSleep(5);
	tlmmConfigPin(tlmm.va, 118u, 0u, 0u, 0u, true, true, false);
	IOSleep(10);
	id = 0; hitAddr = 0;
	if (cciScanReg16(cci0.va, 1u, 0x0016u, &hitAddr, &id) ||
	    cciScanReg16(cci0.va, 1u, 0x0000u, &hitAddr, &id)) {
		gCamWideId = (static_cast<uint32_t>(hitAddr) << 16) | id;
	}
	tlmmConfigPin(tlmm.va, 118u, 0u, 0u, 0u, true, false, false);
	tlmmConfigPin(tlmm.va, 69u, 0u, 0u, 0u, true, false, false);
	tlmmConfigPin(tlmm.va, 66u, 0u, 0u, 0u, true, false, false);

	// 4c. Probe Rear Tele S5KJN1 (CCI0 M0, MCLK3 gpio103, reset gpio119, L2C 1056mV + gpio57)
	tlmmConfigPin(tlmm.va, 119u, 0u, 0u, 0u, true, false, false);
	railOn("ldoc2", 1056u, 4u);
	tlmmConfigPin(tlmm.va, 57u, 0u, 0u, 0u, true, true, false);
	tlmmConfigPin(tlmm.va, 103u, 1u, 0u, 1u, false, false, false);
	setRcgXo(camcc.va, kCamMclk3Rcg);
	(void)enableCbcr(camcc.va, kCamMclk3Cbcr, true);
	IOSleep(5);
	tlmmConfigPin(tlmm.va, 119u, 0u, 0u, 0u, true, true, false);
	IOSleep(10);
	id = 0;
	if (cciReadReg16(cci0.va, 0u, 0x2Du, 0x0000u, &id) || cciReadReg16(cci0.va, 0u, 0x56u, 0x0000u, &id) ||
	    cciReadReg16(cci0.va, 0u, 0x10u, 0x0000u, &id)) {
		gCamTeleId = id;
	}
	tlmmConfigPin(tlmm.va, 119u, 0u, 0u, 0u, true, false, false);
	tlmmConfigPin(tlmm.va, 57u, 0u, 0u, 0u, true, false, false);

	// 4d. Probe Rear Ultrawide S5KJN1 (CCI1 M0, MCLK1 gpio101, reset gpio117, L1C 1056mV + gpio91)
	tlmmConfigPin(tlmm.va, 117u, 0u, 0u, 0u, true, false, false);
	railOn("ldoc1", 1056u, 4u);
	tlmmConfigPin(tlmm.va, 91u, 0u, 0u, 0u, true, true, false);
	tlmmConfigPin(tlmm.va, 101u, 1u, 0u, 1u, false, false, false);
	setRcgXo(camcc.va, kCamMclk1Rcg);
	(void)enableCbcr(camcc.va, kCamMclk1Cbcr, true);
	IOSleep(5);
	tlmmConfigPin(tlmm.va, 117u, 0u, 0u, 0u, true, true, false);
	IOSleep(10);
	id = 0; hitAddr = 0;
	if (cciScanReg16(cci1.va, 0u, 0x0000u, &hitAddr, &id) ||
	    cciScanReg16(cci1.va, 0u, 0x0016u, &hitAddr, &id)) {
		gCamUltraId = (static_cast<uint32_t>(hitAddr) << 16) | id;
	}
	tlmmConfigPin(tlmm.va, 117u, 0u, 0u, 0u, true, false, false);
	tlmmConfigPin(tlmm.va, 91u, 0u, 0u, 0u, true, false, false);

	gCamStage = 4u;
}

}  // namespace

extern "C" void nuwa_camera_start(void) {
	if (gCamStarted) return;
	gCamStarted = true;
	uint32_t en = 1u;
	(void)PE_parse_boot_argn("nuwa-cam", &en, sizeof(en));
	if (en == 0u) return;
	thread_t th = nullptr;
	if (kernel_thread_start(cameraProbeThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_camera_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap,
	         "CAM  st=%u cci=%08x/%08x r=%u fp=%x irq=%08x front=%04x wide=%04x tele=%04x ultra=%04x err=%x",
	         static_cast<unsigned>(gCamStage),
	         static_cast<unsigned>(gCamCci0Ver),
	         static_cast<unsigned>(gCamCci1Ver),
	         static_cast<unsigned>(gCamRailsOk),
	         static_cast<unsigned>(__atomic_load_n(&gCamFrontPin, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(gCamLastIrq),
	         static_cast<unsigned>(gCamFrontId),
	         static_cast<unsigned>(gCamWideId),
	         static_cast<unsigned>(gCamTeleId),
	         static_cast<unsigned>(gCamUltraId),
	         static_cast<unsigned>(gCamErrMask));
}
