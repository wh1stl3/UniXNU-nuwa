// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dual Cirrus Logic CS35L41 smart speaker amplifier Stage 1 bring-up for nuwa (SM8550).
// Performs polled-FIFO GENI I2C init on QUPv3_2 SE0 (0x00880000), TLMM reset release
// (GPIO 182/183), DEVID/REVID probe (0x40 & 0x42), soft reset + OTP_BOOT_DONE check,
// and stereo TDM/boost/thermal baseline configuration (kept muted until ADSP TDM is live).
#include "NuwaSpeaker.h"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "../common/NuwaRpmhVrm.h"

extern "C" {
extern volatile uint32_t native_legacy_swapstat[16];
bool nuwa_adsp_lun4_done(void) __attribute__((weak_import));
}

namespace {

// ---- SM8550 Hardware Addresses (from nuwa live.dts & gcc-sm8550.c) ----
constexpr uint64_t kGccBasePhys        = 0x00100000ULL;
constexpr uint64_t kGccSize            = 0x00060000ULL;
constexpr uint32_t kGccVote2Reg        = 0x52010u; // GCC_APCS_CLOCK_BRANCH_ENA_VOTE_2
// wrap2: core_2x(0), core(1), m_ahb(2), s_ahb(3), s0(4)
constexpr uint32_t kGccVoteWrap2S0Mask = 0x1Fu;

constexpr uint64_t kTlmmBasePhys       = 0x0F100000ULL;
constexpr uint64_t kTlmmSize           = 0x00100000ULL; // covers GPIO 0..255 (stride 0x1000)
constexpr uint32_t kTlmmGpioStride     = 0x1000u;
constexpr uint32_t kTlmmGpioCfgOff     = 0x0u;
constexpr uint32_t kTlmmGpioInOutOff   = 0x4u;

constexpr uint32_t kGpioI2cSda         = 0u;   // qup2_se0_l0 (func 1)
constexpr uint32_t kGpioI2cScl         = 1u;   // qup2_se0_l1 (func 1)
constexpr uint32_t kGpioResetRight     = 183u; // cs35l41@40 ("B")
constexpr uint32_t kGpioResetLeft      = 182u; // cs35l41@42 ("T")

constexpr uint64_t kQup2Se0BasePhys    = 0x00880000ULL;
constexpr uint64_t kQup2Se0Size        = 0x00004000ULL;

// ---- QUPv3 GENI I2C Register Offsets ----
constexpr uint32_t kGeniSeStatus         = 0x040u;
constexpr uint32_t kGeniSerMClkCfg       = 0x048u;
constexpr uint32_t kGeniFwRevisionRo     = 0x068u;
constexpr uint32_t kGeniSeDmaModeEn      = 0x258u;
constexpr uint32_t kGeniSeTxPackCfg0     = 0x260u;
constexpr uint32_t kGeniSeTxPackCfg1     = 0x264u;
constexpr uint32_t kGeniSeTxTransLen     = 0x26Cu;
constexpr uint32_t kGeniSeRxTransLen     = 0x270u;
constexpr uint32_t kGeniSclCounters      = 0x278u;
constexpr uint32_t kGeniSeRxPackCfg0     = 0x284u;
constexpr uint32_t kGeniSeRxPackCfg1     = 0x288u;
constexpr uint32_t kGeniSeMCmd0          = 0x600u;
constexpr uint32_t kGeniSeMCmdCtrl       = 0x604u;
constexpr uint32_t kGeniSeMIrqStatus     = 0x610u;
constexpr uint32_t kGeniSeMIrqEn         = 0x614u;
constexpr uint32_t kGeniSeMIrqClear      = 0x618u;
constexpr uint32_t kGeniSeTxFifo         = 0x700u;
constexpr uint32_t kGeniSeRxFifo         = 0x780u;
constexpr uint32_t kGeniSeRxFifoStatus   = 0x804u;
constexpr uint32_t kGeniSeTxWatermark    = 0x80Cu;
constexpr uint32_t kGeniSeRxWatermark    = 0x810u;
constexpr uint32_t kGeniSeIrqEn          = 0xE1Cu;

constexpr uint32_t kGeniStatusMActive    = (1u << 0);
constexpr uint32_t kGeniMOpcShift        = 27u;
constexpr uint32_t kGeniI2cOpWrite       = 1u;
constexpr uint32_t kGeniI2cOpRead        = 2u;
constexpr uint32_t kGeniI2cSlvAddrShift  = 9u;
constexpr uint32_t kGeniI2cStopStretch   = (1u << 2);
constexpr uint32_t kGeniMCmdCancel       = (1u << 2);
constexpr uint32_t kGeniMCmdAbort        = (1u << 1);
constexpr uint32_t kGeniMCmdDone         = (1u << 0);
constexpr uint32_t kGeniMCmdCancelDone   = (1u << 4);
constexpr uint32_t kGeniMCmdAbortDone    = (1u << 5);
constexpr uint32_t kGeniMGpIrqNack       = (1u << 10);
constexpr uint32_t kGeniMErrMask         = (1u << 1) | (1u << 2) | (1u << 3) |
                                           (1u << 10) | (1u << 12) | (1u << 13) |
                                           (1u << 24) | (1u << 25) | (1u << 28) | (1u << 29);
constexpr uint32_t kGeniPack8BitCfg0     = 0x0007F8FEu;
constexpr uint32_t kGeniPack8BitCfg1     = 0x000FFEFEu;
constexpr uint32_t kGeniRxFifoWcMask     = 0x01FFFFFFu;

// ---- CS35L41 Registers (32-bit Big-Endian on I2C wire) ----
constexpr uint8_t  kAmpAddrRight         = 0x40u;
constexpr uint8_t  kAmpAddrLeft          = 0x42u;
constexpr uint32_t kCsRegDevId           = 0x00000000u;
constexpr uint32_t kCsRegRevId           = 0x00000004u;
constexpr uint32_t kCsRegOtpId           = 0x00000008u; // Factory OTP map ID (0x01/0x08 -> map 1)
constexpr uint32_t kCsRegSftReset        = 0x00000020u;
constexpr uint32_t kCsRegTestKey         = 0x00000040u;
constexpr uint32_t kCsRegPwrCtrl1        = 0x00002014u;
constexpr uint32_t kCsRegPwrCtrl2        = 0x00002018u;
constexpr uint32_t kCsRegTrimOsc         = 0x00002030u; // bit 7: TRIM_OSC_TRIM_DONE (pdx203/Cs35l41Otp.h)
constexpr uint32_t kCsRegPupPatch        = 0x00002084u;
constexpr uint32_t kCsRegGpioPadCtrl     = 0x0000242Cu;
constexpr uint32_t kCsRegPwrmgtSts       = 0x00002908u;
constexpr uint32_t kCsRegPllClkCtrl      = 0x00002C04u;
constexpr uint32_t kCsRegDspClkCtrl      = 0x00002C08u;
constexpr uint32_t kCsRegGlobalClkCtrl   = 0x00002C0Cu;
constexpr uint32_t kCsRegTstFsMon0       = 0x00002D10u;
constexpr uint32_t kCsRegBstVctrl1       = 0x00003800u;
constexpr uint32_t kCsRegBstPeakCur      = 0x00003808u;
constexpr uint32_t kCsRegBstCoeff        = 0x00003810u;
constexpr uint32_t kCsRegBstSlope        = 0x00003814u;
constexpr uint32_t kCsRegBstDcmCtrl      = 0x0000381Cu;
constexpr uint32_t kCsRegAspEnables1     = 0x00004800u;
constexpr uint32_t kCsRegAspCtrl1        = 0x00004804u;
constexpr uint32_t kCsRegAspCtrl2        = 0x00004808u;
constexpr uint32_t kCsRegAspCtrl3        = 0x0000480Cu;
constexpr uint32_t kCsRegAspFrameCtrl1   = 0x00004810u;
constexpr uint32_t kCsRegAspFrameCtrl5   = 0x00004820u;
constexpr uint32_t kCsRegAspDataCtrl1    = 0x00004830u;
constexpr uint32_t kCsRegAspDataCtrl5    = 0x00004840u;
constexpr uint32_t kCsRegDacPcm1Src      = 0x00004C00u;
constexpr uint32_t kCsRegAmpDigVolCtrl   = 0x00006000u;
constexpr uint32_t kCsRegAmpGainCtrl     = 0x00006C04u;
constexpr uint32_t kCsRegIrq1Status1     = 0x00010010u;
constexpr uint32_t kCsRegIrq1Status3     = 0x00010018u;
constexpr uint32_t kCsRegIrq1Status4     = 0x0001001Cu;
constexpr uint32_t kCsRegIrq1Mask1       = 0x00010110u;

constexpr uint32_t kCsChipIdMask         = 0x00FFFFFFu;
constexpr uint32_t kCsChipIdExpected     = 0x00035A40u;
constexpr uint32_t kCsSftResetVal        = 0x5A000000u;
constexpr uint32_t kCsOtpBootDoneBit     = (1u << 1);
constexpr uint32_t kCsVolMuteRaw         = (0x400u << 3);
constexpr uint32_t kCsVolNeg12DbRaw      = ((static_cast<uint32_t>(-96) & 0x7FFu) << 3); // -12.0 dB (0x3D00)

struct Region {
	OSSharedPtr<IOMemoryMap> keep;
	uintptr_t va = 0;
};

struct AmpState {
	uint8_t  addr7;
	uint8_t  rxSlot;
	uint32_t devId;
	uint32_t revId;
	uint32_t otpOk;
	uint32_t otpId;
	uint32_t otpTrimDone;
	uint32_t cfgOk;
	int32_t  rc;
};

// State machine:
// 0=idle, 1=mapped, 2=i2c_ready, 3=probed_ok, 4=err_map, 5=err_proto, 6=err_probe
static volatile uint32_t gSpkStage = 0;
static volatile uint32_t gSpkFwRev = 0;
static volatile uint32_t gSpkLastIrq = 0;
static volatile uint32_t gSpkIos = 0;
static volatile uint32_t gSpkSeSts = 0;
static volatile uint32_t gSpkHw0 = 0;
static volatile uint32_t gSpkOrigG0 = 0;
static volatile uint32_t gSpkCbcr = 0;
static volatile uint32_t gSpkPin = 0;
static volatile uint32_t gSpkFunc = 0;
static volatile uint32_t gSpkAckCount = 0;
static volatile uint32_t gSpkFirstAck = 0;
static AmpState gAmps[2] = {
	{ kAmpAddrRight, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0 },
	{ kAmpAddrLeft,  0u, 0u, 0u, 0u, 0u, 0u, 0u, 0 },
};
static Region gSePersist;
static volatile uint32_t gSpkActive = 0;
static volatile uint32_t gSpkPwrOnCnt = 0;
static volatile uint32_t gSpkPwrOffCnt = 0;
static volatile uint32_t gSpkActiveIrq[2] = { 0u, 0u };
static volatile uint32_t gSpkMidDiag[2] = { 0u, 0u };
static bool gStarted = false;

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

void tlmmConfigPin(uintptr_t tlmm, uint32_t gpio, uint32_t func, uint32_t pull,
                   uint32_t drive, bool output, bool level) {
	const uint32_t off = gpio * kTlmmGpioStride;
	if (output) {
		wr32(tlmm, off + kTlmmGpioInOutOff, level ? (1u << 1) : 0u);
	}
	uint32_t cfg = (pull & 0x3u) | ((func & 0xFu) << 2) | ((drive & 0x7u) << 6) |
	               (output ? (1u << 9) : 0u);
	// On SM8550, bit 11 is EGPIO_PRESENT (RO) and bit 12 is EGPIO_ENABLE (RW: 1 = APSS TLMM owns pin,
	// 0 = LPASS/island owns pin). GPIO 182/183 have bit 11 set and must set bit 12 to release CS35L41 reset.
	if (rd32(tlmm, off + kTlmmGpioCfgOff) & (1u << 11)) {
		cfg |= (1u << 12);
	}
	wr32(tlmm, off + kTlmmGpioCfgOff, cfg);
}

int geniRecover(uintptr_t se) {
	wr32(se, kGeniSeMCmdCtrl, kGeniMCmdCancel);
	for (unsigned i = 0; i < 1000u; ++i) {
		if (rd32(se, kGeniSeMIrqStatus) & kGeniMCmdCancelDone) break;
		IODelay(10);
	}
	if (rd32(se, kGeniSeStatus) & kGeniStatusMActive) {
		wr32(se, kGeniSeMCmdCtrl, kGeniMCmdAbort);
		for (unsigned i = 0; i < 1000u; ++i) {
			if (rd32(se, kGeniSeMIrqStatus) & kGeniMCmdAbortDone) break;
			IODelay(10);
		}
	}
	wr32(se, kGeniSeMIrqClear, 0xFFFFFFFFu);
	return (rd32(se, kGeniSeStatus) & kGeniStatusMActive) ? -110 : 0;
}

int geniInitI2c(uintptr_t se) {
	uint32_t fw = rd32(se, kGeniFwRevisionRo);
	gSpkFwRev = fw;
	if (fw == 0u || fw == 0xFFFFFFFFu || ((fw >> 8) & 0xFFu) != 3u) {
		return -71;
	}
	if (rd32(se, kGeniSeStatus) & kGeniStatusMActive) {
		int rc = geniRecover(se);
		if (rc != 0) return rc;
	}
	wr32(se, kGeniSeDmaModeEn, 0u);
	wr32(se, kGeniSeTxPackCfg0, kGeniPack8BitCfg0);
	wr32(se, kGeniSeTxPackCfg1, kGeniPack8BitCfg1);
	wr32(se, kGeniSeRxPackCfg0, kGeniPack8BitCfg0);
	wr32(se, kGeniSeRxPackCfg1, kGeniPack8BitCfg1);
	wr32(se, kGeniSeTxWatermark, 0u);
	wr32(se, kGeniSeRxWatermark, 0u);
	wr32(se, kGeniSeMIrqEn, kGeniMCmdDone | kGeniMErrMask);
	wr32(se, kGeniSeIrqEn, 0u);
	wr32(se, kGeniSeMIrqClear, 0xFFFFFFFFu);

	// Select DFS entry 0 (19.2 MHz XO) if DFS is enabled, then use conservative clk_div=31
	// so SCL stays safely under 150 kHz even if GCC_QUPV3_WRAP2_S0_CLK_SRC runs at 75..120 MHz.
	wr32(se, 0x07Cu, 0u);
	wr32(se, kGeniSerMClkCfg, (31u << 4) | 1u);
	wr32(se, kGeniSclCounters, (10u << 20) | (11u << 10) | 26u);
	return 0;
}

int geniWaitDone(uintptr_t se) {
	uint32_t irq = 0u;
	for (unsigned i = 0; i < 5000u; ++i) {
		irq = rd32(se, kGeniSeMIrqStatus);
		if (irq & (kGeniMCmdDone | kGeniMErrMask)) break;
		IODelay(10);
	}
	gSpkLastIrq = irq;
	wr32(se, kGeniSeMIrqClear, irq ? irq : 0xFFFFFFFFu);
	if (!(irq & (kGeniMCmdDone | kGeniMErrMask))) {
		(void)geniRecover(se);
		return -110;
	}
	if (irq & kGeniMGpIrqNack) {
		if (rd32(se, kGeniSeStatus) & kGeniStatusMActive) (void)geniRecover(se);
		return -6;
	}
	if (irq & kGeniMErrMask) {
		if (rd32(se, kGeniSeStatus) & kGeniStatusMActive) (void)geniRecover(se);
		return -5;
	}
	return 0;
}

int geniI2cWrite(uintptr_t se, uint8_t addr7, const uint8_t *buf, size_t len, bool stopStretch) {
	wr32(se, kGeniSeMIrqClear, 0xFFFFFFFFu);
	wr32(se, kGeniSeTxTransLen, static_cast<uint32_t>(len));
	uint32_t params = (static_cast<uint32_t>(addr7 & 0x7Fu) << kGeniI2cSlvAddrShift);
	if (stopStretch) params |= kGeniI2cStopStretch;
	wr32(se, kGeniSeMCmd0, (kGeniI2cOpWrite << kGeniMOpcShift) | params);
	for (size_t i = 0; i < len; i += 4u) {
		uint32_t word = 0u;
		for (size_t b = 0; b < 4u && (i + b) < len; ++b) {
			word |= static_cast<uint32_t>(buf[i + b]) << (b * 8u);
		}
		wr32(se, kGeniSeTxFifo, word);
	}
	return geniWaitDone(se);
}

int geniI2cRead(uintptr_t se, uint8_t addr7, uint8_t *buf, size_t len) {
	wr32(se, kGeniSeMIrqClear, 0xFFFFFFFFu);
	wr32(se, kGeniSeRxTransLen, static_cast<uint32_t>(len));
	uint32_t params = (static_cast<uint32_t>(addr7 & 0x7Fu) << kGeniI2cSlvAddrShift);
	wr32(se, kGeniSeMCmd0, (kGeniI2cOpRead << kGeniMOpcShift) | params);
	int rc = geniWaitDone(se);
	if (rc != 0) return rc;
	size_t got = 0u;
	size_t words = (len + 3u) / 4u;
	for (size_t w = 0; w < words; ++w) {
		if ((rd32(se, kGeniSeRxFifoStatus) & kGeniRxFifoWcMask) == 0u) break;
		uint32_t word = rd32(se, kGeniSeRxFifo);
		for (size_t b = 0; b < 4u && got < len; ++b) {
			buf[got++] = static_cast<uint8_t>((word >> (b * 8u)) & 0xFFu);
		}
	}
	return (got == len) ? 0 : -5;
}

void putBe32(uint8_t *dst, uint32_t v) {
	dst[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
	dst[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
	dst[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
	dst[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t getBe32(const uint8_t *src) {
	return (static_cast<uint32_t>(src[0]) << 24) |
	       (static_cast<uint32_t>(src[1]) << 16) |
	       (static_cast<uint32_t>(src[2]) << 8) |
	       static_cast<uint32_t>(src[3]);
}

int csRead32(uintptr_t se, uint8_t addr7, uint32_t reg, uint32_t &out) {
	uint8_t abuf[4], vbuf[4];
	putBe32(abuf, reg);
	int rc = geniI2cWrite(se, addr7, abuf, 4u, true);
	if (rc != 0) return rc;
	rc = geniI2cRead(se, addr7, vbuf, 4u);
	if (rc != 0) return rc;
	out = getBe32(vbuf);
	return 0;
}

int csWrite32(uintptr_t se, uint8_t addr7, uint32_t reg, uint32_t val) {
	uint8_t pkt[8];
	putBe32(&pkt[0], reg);
	putBe32(&pkt[4], val);
	return geniI2cWrite(se, addr7, pkt, 8u, false);
}

int csUpdateBits(uintptr_t se, uint8_t addr7, uint32_t reg, uint32_t mask, uint32_t val) {
	uint32_t cur = 0u;
	int rc = csRead32(se, addr7, reg, cur);
	if (rc != 0) return rc;
	uint32_t next = (cur & ~mask) | (val & mask);
	if (next == cur) return 0;
	return csWrite32(se, addr7, reg, next);
}

int probeAndConfigAmp(uintptr_t se, AmpState &a) {
	uint32_t devid = 0u, revid = 0u;
	int rc = csRead32(se, a.addr7, kCsRegDevId, devid);
	if (rc != 0) { a.rc = rc; return rc; }
	a.devId = devid;
	if ((devid & kCsChipIdMask) != kCsChipIdExpected) {
		a.rc = -19;
		return -19;
	}
	rc = csRead32(se, a.addr7, kCsRegRevId, revid);
	if (rc != 0) { a.rc = rc; return rc; }
	a.revId = revid;

	// Soft reset and wait for OTP_BOOT_DONE.
	rc = csWrite32(se, a.addr7, kCsRegSftReset, kCsSftResetVal);
	if (rc != 0) { a.rc = rc; return rc; }
	IOSleep(3);
	bool otpOk = false;
	for (unsigned i = 0; i < 20u; ++i) {
		uint32_t sts4 = 0u;
		if (csRead32(se, a.addr7, kCsRegIrq1Status4, sts4) == 0 && (sts4 & kCsOtpBootDoneBit)) {
			otpOk = true;
			break;
		}
		IOSleep(1);
	}
	if (!otpOk) { a.rc = -110; return -110; }
	a.otpOk = 1u;

	// Exact CS35L41 Rev B2 errata patch & DSP core hold-off (Linux cs35l41_lib.c / FuxiCs35l41.c:25-37)
	rc = csWrite32(se, a.addr7, kCsRegTestKey, 0x55u);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegTestKey, 0xAAu);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x00004100u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x00004310u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x00004400u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegBstDcmCtrl, 0x00000051u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x02BC20E0u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x02BC2020u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegPwrCtrl2, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegAmpGainCtrl, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x00004C28u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x00004C2Cu, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, 0x02BC1000u, 0u);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegTestKey, 0xCCu);
	if (rc == 0) rc = csWrite32(se, a.addr7, kCsRegTestKey, 0x33u);

	// Boost converter (nuwa live.dts: 1000 nH / 15 uF / 4000 mA -> K1=K2=0x24, slope=0x75, peak=0x40)
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegBstCoeff,   0xFFFFu, (0x24u << 8) | 0x24u);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegBstSlope,   0xFF03u, 0x75u << 8);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegBstPeakCur, 0x7Fu,   0x40u);
	// Keep boost converter (BST_EN bits [5:4]) OFF while idle; enabled on-demand in StartIO.
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPwrCtrl2,   0x30u,   0u);
	// Factory OTP calibration readback check (OTPID + TRIM_OSC_TRIM_DONE, ref pdx203/Cs35l41Otp.h)
	if (rc == 0) {
		uint32_t otpId = 0u, trimOsc = 0u;
		if (csRead32(se, a.addr7, kCsRegOtpId, otpId) == 0) a.otpId = otpId & 0xFFu;
		if (csRead32(se, a.addr7, kCsRegTrimOsc, trimOsc) == 0) a.otpTrimDone = (trimOsc >> 7) & 1u;
	}
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegGpioPadCtrl, 0x07000000u, 4u << 24);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAspCtrl3,   0x3u, 0x3u);
	for (uint32_t m = 0u; m < 4u && rc == 0; ++m) {
		rc = csWrite32(se, a.addr7, kCsRegIrq1Mask1 + m * 4u, 0xFFFFFFFFu);
	}

	// Stereo 16-bit I2S slave @ 48 kHz (BCLK = 1.536 MHz, slot 0 left / slot 1 right), kept off until playback.
	// Exact Linux cs35l41_set_sysclk / FuxiCs35l41.c:52-67 sequence.
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegGlobalClkCtrl, 0x1Fu, 0x03u); // GLOBAL_FS = 48 kHz
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x800u, 0x800u);  // PLL_FORCE_EN = 1
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x7E0u, 0x1Bu << 5); // 1.536 MHz
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x010u, 0x000u);  // PLL_REFCLK_EN = 0
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x007u, 0x000u);  // PLL_REFCLK_SEL = SCLK
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x800u, 0x000u);  // PLL_FORCE_EN = 0
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPllClkCtrl, 0x010u, 0x010u);  // PLL_REFCLK_EN = 1
	if (rc == 0) rc = csWrite32   (se, a.addr7, kCsRegTstFsMon0,  52u | (84u << 12));
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAspCtrl2,   0xFF000755u, (16u << 24) | (2u << 8));
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAspDataCtrl5, 0x3Fu, 16u);    // SP_RX_WL = 16
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAspFrameCtrl5, 0x3Fu, a.rxSlot);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegDacPcm1Src, 0x7Fu, 0x08u);    // ASPRX1
	// Safe headroom without Halo DSP excursion/thermal limiter:
	// Bottom B@0x40 = 11.5 dB (11u), Top earpiece T@0x42 = 9.5 dB (9u), + AMP_GAIN_ZC (bit 10).
	const uint32_t gainCode = (a.addr7 == 0x42u) ? 9u : 11u;
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAmpGainCtrl, 0x7E0u, (1u << 10) | (gainCode << 5));
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegAmpDigVolCtrl, (0x7FFu << 3), kCsVolMuteRaw);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPwrCtrl1, 1u, 0u);
	if (rc == 0) rc = csUpdateBits(se, a.addr7, kCsRegPwrCtrl2, 1u, 0u);
	if (rc == 0) {
		(void)csWrite32(se, a.addr7, kCsRegIrq1Status1, 0xFFFFFFFFu);
		(void)csWrite32(se, a.addr7, kCsRegIrq1Status3, 0xFFFFFFFFu);
	}

	a.rc = rc;
	if (rc == 0) a.cfgOk = 1u;
	return rc;
}

void speakerBringupThread(void *, wait_result_t) {
	// Wait until early lock-screen frames appear (dispFlips >= 3) and NuwaAdsp has finished booting
	// (+ 500ms settle) so claiming LPASS EGPIO 182/183 & QUPv3_2 SE0 never interferes with ADSP boot,
	// while bringing Dual CS35L41 amps online before the first lock-screen charging chime plays.
	while (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) < 3u) {
		IOSleep(250);
	}
	if (&nuwa_adsp_lun4_done != nullptr) {
		for (unsigned w = 0; w < 200u && !nuwa_adsp_lun4_done(); ++w) {
			IOSleep(200);
		}
	}
	IOSleep(500);

	Region gcc, tlmm;
	if (!mapRegion(kGccBasePhys, kGccSize, gcc) ||
	    !mapRegion(kTlmmBasePhys, kTlmmSize, tlmm) ||
	    !mapRegion(kQup2Se0BasePhys, kQup2Se0Size, gSePersist)) {
		gSpkStage = 4;
		return;
	}
	Region &se = gSePersist;
	gSpkStage = 1;

	// Vote QUPv3_2 SE0 clocks ON (read-modify-write only wrap2 SE0 bits).
	uint32_t vote = rd32(gcc.va, kGccVote2Reg);
	wr32(gcc.va, kGccVote2Reg, vote | kGccVoteWrap2S0Mask);
	IODelay(200);
	gSpkCbcr = rd32(gcc.va, 0x1E004u);

	// 1. Vote all candidate always-on 1.8V peripheral LDOs (HPM mode=7 per sm8550-xiaomi-nuwa.dts)
	// ON FIRST so CS35L41 VA/VDD_IO & I2C pull-ups are powered before probing gpio0/1.
	{
		Region cmddb, rsc;
		if (mapRegion(nuwa_rpmh::kCmdDbPhys, nuwa_rpmh::kCmdDbSize, cmddb) &&
		    mapRegion(nuwa_rpmh::kRscDrv2Phys, nuwa_rpmh::kRscDrv2Size, rsc)) {
			const auto *cdb = reinterpret_cast<const volatile uint8_t *>(cmddb.va);
			/* Only vote fixed 1.8V rails (never touch ldom6=touch AVDD 3.2V or variable ldob8). */
			static const char *const kRails[] = { "ldob15", "ldob10", "ldob12" };
			for (size_t i = 0; i < sizeof(kRails) / sizeof(kRails[0]); ++i) {
				uint32_t addr = 0;
				if (nuwa_rpmh::cmdDbFind(cdb, kRails[i], addr)) {
					(void)nuwa_rpmh::enableVrm(rsc.va, addr, 1800u, 7u);
				}
			}
			IOSleep(5);
		}
	}

	// 2. Ensure gpio56/57 (qup2_se0_l0/l1_mira) are not muxed to Mirror A, then configure
	// gpio0/1 and pulse hardware reset on both CS35L41 amps (GPIO 182 & 183, active-high).
	if (((rd32(tlmm.va, 56u * kTlmmGpioStride + kTlmmGpioCfgOff) >> 2) & 0xFu) != 0u) {
		tlmmConfigPin(tlmm.va, 56u, 0u, 1u, 0u, false, false);
	}
	if (((rd32(tlmm.va, 57u * kTlmmGpioStride + kTlmmGpioCfgOff) >> 2) & 0xFu) != 0u) {
		tlmmConfigPin(tlmm.va, 57u, 0u, 1u, 0u, false, false);
	}
	gSpkOrigG0 = rd32(tlmm.va, kGpioI2cSda * kTlmmGpioStride + kTlmmGpioCfgOff);

	// Hardware reset pulse on both CS35L41 amps (GPIO 182 & 183, 16mA drive per dtbo_44.dts).
	tlmmConfigPin(tlmm.va, kGpioResetRight, 0u, 0u, 7u, true, false);
	tlmmConfigPin(tlmm.va, kGpioResetLeft,  0u, 0u, 7u, true, false);
	IOSleep(5);
	tlmmConfigPin(tlmm.va, kGpioResetRight, 0u, 0u, 7u, true, true);
	tlmmConfigPin(tlmm.va, kGpioResetLeft,  0u, 0u, 7u, true, true);
	IOSleep(10);

	int rc = geniInitI2c(se.va);
	if (rc != 0) {
		gSpkStage = 5;
		return;
	}
	// Clear SE_GENI_DFS_IF_CFG (0x080) bit 0 if set so manual M_CLK_CFG takes effect.
	if (rd32(se.va, 0x080u) & 1u) {
		wr32(se.va, 0x080u, 0u);
		wr32(se.va, kGeniSerMClkCfg, (31u << 4) | 1u);
	}
	gSpkStage = 2;
	gSpkHw0 = rd32(se.va, 0xE24u);

	// Use gpio0/1 func=2 (qup2_se0_l0/l1_mirb per pinctrl-sm8550.c; confirmed ios=7).
	gSpkFunc = 2u;
	tlmmConfigPin(tlmm.va, kGpioI2cSda, 2u, 3u, 0u, false, false);
	tlmmConfigPin(tlmm.va, kGpioI2cScl, 2u, 3u, 0u, false, false);
	IODelay(100);
	gSpkIos = rd32(se.va, 0x908u);
	// Record raw GPIO183 CFG (upper 16b) and IN_OUT (lower 4b) + SDA/SCL for reset diagnostics.
	const uint32_t r183Cfg = rd32(tlmm.va, kGpioResetRight * kTlmmGpioStride + kTlmmGpioCfgOff);
	const uint32_t r183Io  = rd32(tlmm.va, kGpioResetRight * kTlmmGpioStride + kTlmmGpioInOutOff);
	gSpkPin = ((r183Cfg & 0xFFFFu) << 8) | ((r183Io & 0xFu) << 4) |
	          (rd32(tlmm.va, kGpioI2cSda * kTlmmGpioStride + kTlmmGpioInOutOff) & 1u) |
	          ((rd32(tlmm.va, kGpioI2cScl * kTlmmGpioStride + kTlmmGpioInOutOff) & 1u) << 1);
	int rc0 = probeAndConfigAmp(se.va, gAmps[0]);
	int rc1 = probeAndConfigAmp(se.va, gAmps[1]);
	if (rc0 != 0 || rc1 != 0) {
		uint32_t acks = 0, first = 0;
		uint8_t dummy = 0;
		for (uint8_t addr = 0x08u; addr <= 0x77u; ++addr) {
			if (geniI2cRead(se.va, addr, &dummy, 1u) == 0) {
				if (acks == 0u) first = addr;
				++acks;
			}
		}
		gSpkAckCount = acks;
		gSpkFirstAck = first;
	}
	gSpkSeSts = rd32(se.va, kGeniSeStatus);
	gSpkStage = (rc0 == 0 && rc1 == 0) ? 3u : 6u;
}

}  // namespace

extern "C" void nuwa_speaker_start(void) {
	if (gStarted) return;
	gStarted = true;
	thread_t th = nullptr;
	if (kernel_thread_start(speakerBringupThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" bool nuwa_speaker_ready(void) {
	return __atomic_load_n(&gSpkStage, __ATOMIC_ACQUIRE) == 3u && gSePersist.va != 0u;
}

extern "C" int nuwa_speaker_set_active(bool enable, uint32_t *outIrq0, uint32_t *outIrq1) {
	if (!nuwa_speaker_ready()) return -19;
	const uintptr_t se = gSePersist.va;
	int rc = 0;
	if (enable) {
		for (unsigned i = 0; i < 2u; ++i) {
			const uint8_t a = gAmps[i].addr7;
			int r = csUpdateBits(se, a, kCsRegAspEnables1, 1u << 16, 1u << 16); // ASP_RX1_EN = 1
			if (r == 0) r = csWrite32(se, a, kCsRegTestKey, 0x55u);
			if (r == 0) r = csWrite32(se, a, kCsRegTestKey, 0xAAu);
			if (r == 0) r = csWrite32(se, a, kCsRegPupPatch, 0x002F1AA0u);      // cs35l41_pup_patch
			if (r == 0) r = csWrite32(se, a, kCsRegTestKey, 0xCCu);
			if (r == 0) r = csWrite32(se, a, kCsRegTestKey, 0x33u);
			// -6.0 dB digital headroom (-48 * 0.125 dB, 11-bit two's complement << 3)
			constexpr uint32_t kCsVolNeg6DbRaw = (static_cast<uint32_t>(-48) & 0x7FFu) << 3;
			if (r == 0) r = csUpdateBits(se, a, kCsRegAmpDigVolCtrl, (0x7FFu << 3), kCsVolNeg6DbRaw);
			if (r == 0) r = csUpdateBits(se, a, kCsRegPwrCtrl2, 0x30u, 2u << 4); // BST_EN = 2 on-demand
			if (r == 0) r = csUpdateBits(se, a, kCsRegPwrCtrl1, 0x01u, 0x01u);  // GLOBAL_EN = 1
			if (r != 0 && rc == 0) rc = r;
		}
		IOSleep(5);
		for (unsigned i = 0; i < 2u; ++i) {
			const uint8_t a = gAmps[i].addr7;
			uint32_t st1 = 0u, st3 = 0u;
			(void)csRead32(se, a, kCsRegIrq1Status1, st1);
			(void)csRead32(se, a, kCsRegIrq1Status3, st3);
			(void)csWrite32(se, a, kCsRegIrq1Status1, 0x01000000u); // ack PUP_DONE
			int r = csUpdateBits(se, a, kCsRegPwrCtrl2, 0x01u, 0x01u); // AMP_EN = 1 AFTER GLOBAL_EN!
			if (r != 0 && rc == 0) rc = r;
			__atomic_store_n(&gSpkActiveIrq[i], (st1 & 0xFFFF0000u) | (st3 & 0xFFFFu), __ATOMIC_RELEASE);
		}
		__atomic_store_n(&gSpkActive, 1u, __ATOMIC_RELEASE);
		__atomic_fetch_add(&gSpkPwrOnCnt, 1u, __ATOMIC_RELAXED);
	} else {
		for (unsigned i = 0; i < 2u; ++i) {
			const uint8_t a = gAmps[i].addr7;
			uint32_t st1 = 0u, st3 = 0u, pms = 0u;
			(void)csRead32(se, a, kCsRegIrq1Status1, st1);
			(void)csRead32(se, a, kCsRegIrq1Status3, st3);
			(void)csRead32(se, a, kCsRegPwrmgtSts,   pms);
			if (i == 0u) __atomic_store_n(&gSpkActiveIrq[0], st1, __ATOMIC_RELEASE);
			if (i == 0u) __atomic_store_n(&gSpkActiveIrq[1], (pms << 16) | (st3 & 0xFFFFu), __ATOMIC_RELEASE);
			int r = csUpdateBits(se, a, kCsRegAmpDigVolCtrl, (0x7FFu << 3), kCsVolMuteRaw);
			if (r == 0) r = csUpdateBits(se, a, kCsRegPwrCtrl2, 0x01u, 0x00u); // AMP_EN = 0 first (anti-pop)
			if (r == 0) r = csUpdateBits(se, a, kCsRegPwrCtrl1, 0x01u, 0x00u); // GLOBAL_EN = 0
			if (r != 0 && rc == 0) rc = r;
		}
		IOSleep(5);
		for (unsigned i = 0; i < 2u; ++i) {
			const uint8_t a = gAmps[i].addr7;
			(void)csWrite32(se, a, kCsRegIrq1Status1, 0x00800000u); // ack PDN_DONE
			(void)csUpdateBits(se, a, kCsRegPwrCtrl2, 0x30u, 0x00u); // BST_EN = 0 after PDN_DONE (anti-pop + zero idle leak)
			(void)csWrite32(se, a, kCsRegTestKey, 0x55u);
			(void)csWrite32(se, a, kCsRegTestKey, 0xAAu);
			(void)csWrite32(se, a, kCsRegPupPatch, 0x002F1AA3u);    // cs35l41_pdn_patch
			(void)csWrite32(se, a, kCsRegTestKey, 0xCCu);
			(void)csWrite32(se, a, kCsRegTestKey, 0x33u);
			(void)csUpdateBits(se, a, kCsRegAspEnables1, 1u << 16, 0u);
		}
		__atomic_store_n(&gSpkActive, 0u, __ATOMIC_RELEASE);
		__atomic_fetch_add(&gSpkPwrOffCnt, 1u, __ATOMIC_RELAXED);
	}
	if (outIrq0) *outIrq0 = __atomic_load_n(&gSpkActiveIrq[0], __ATOMIC_RELAXED);
	if (outIrq1) *outIrq1 = __atomic_load_n(&gSpkActiveIrq[1], __ATOMIC_RELAXED);
	return rc;
}

extern "C" void nuwa_speaker_poll_diag(void) {
	if (!nuwa_speaker_ready()) return;
	const uintptr_t se = gSePersist.va;
	for (unsigned i = 0; i < 2u; ++i) {
		const uint8_t a = gAmps[i].addr7;
		uint32_t st1 = 0u, st3 = 0u, pms = 0u;
		(void)csRead32(se, a, kCsRegIrq1Status1, st1);
		(void)csRead32(se, a, kCsRegIrq1Status3, st3);
		(void)csRead32(se, a, kCsRegPwrmgtSts,   pms);
		const uint32_t packed = (st1 & 0xFF000000u) | ((pms & 0xFFu) << 16) | (st3 & 0xFFFFu);
		__atomic_store_n(&gSpkMidDiag[i], packed, __ATOMIC_RELEASE);
	}
}

extern "C" void nuwa_speaker_status_row(char *buf, size_t cap) {
	if (!buf || cap == 0u) return;
	snprintf(buf, cap,
	         "SPK st=%u fw=%x id0=%08x/%02x id1=%08x/%02x rc=%d/%d act=%u pwr=%u/%u otp=%02x/%u:%02x/%u irq=%x/%x mid=%x/%x pin=%x",
	         static_cast<unsigned>(gSpkStage),
	         static_cast<unsigned>(gSpkFwRev),
	         static_cast<unsigned>(gAmps[0].devId),
	         static_cast<unsigned>(gAmps[0].revId & 0xFFu),
	         static_cast<unsigned>(gAmps[1].devId),
	         static_cast<unsigned>(gAmps[1].revId & 0xFFu),
	         static_cast<int>(gAmps[0].rc),
	         static_cast<int>(gAmps[1].rc),
	         static_cast<unsigned>(__atomic_load_n(&gSpkActive, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gSpkPwrOnCnt, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gSpkPwrOffCnt, __ATOMIC_RELAXED)),
	         static_cast<unsigned>(gAmps[0].otpId),
	         static_cast<unsigned>(gAmps[0].otpTrimDone),
	         static_cast<unsigned>(gAmps[1].otpId),
	         static_cast<unsigned>(gAmps[1].otpTrimDone),
	         static_cast<unsigned>(__atomic_load_n(&gSpkActiveIrq[0], __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gSpkActiveIrq[1], __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gSpkMidDiag[0], __ATOMIC_RELAXED)),
	         static_cast<unsigned>(__atomic_load_n(&gSpkMidDiag[1], __ATOMIC_RELAXED)),
	         static_cast<unsigned>(gSpkPin));
}
