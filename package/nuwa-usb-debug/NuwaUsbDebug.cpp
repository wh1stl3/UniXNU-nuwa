/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 (nuwa) USB 2.0 High-Speed DWC3 CDC-ACM Debug & Automated Reboot-to-Fastboot Driver.
 *
 * Hardware facts verified from nuwa live.dts & BootResetCore.h / SmmuBypass.h:
 *   GCC USB30_PRIM : 0x00139000 (GDSCR +0x004 bit31 PWR_ON, MASTER_CBCR +0x018 bit31 CLK_OFF,
 *                                CFG_NOC_AXI_CBCR +0x088 bit31 CLK_OFF)
 *   DWC3           : 0x0a600000 (size 0xe000, HS-only gadget, UEFI leaves eUSB2 PHY + PM8550B repeater on)
 *   apps-smmu      : 0x15000000 (Stream ID 0x40, shared top bypass bank via SmmuBypass.h)
 *   SPMI v7 SDAM   : core=0x0c400000, cnfg=0x0c42d000, obs=0x0c440000, chnls=0x0c500000 (PPID 0x071, cell 0x48 = 2)
 *   PSCI Reset     : smc #0 with x0=0x84000009 (SYSTEM_RESET)
 *
 * Host interface:
 *   USB CDC-ACM (VID 0x1209, PID 0x316D, binds natively to Windows usbser.sys COMx / Linux ttyACMx).
 *   - Bulk IN  (EP 0x81): live kernel console + BootProgress snapshot + command replies.
 *   - Bulk OUT (EP 0x01): ASCII commands: "ping\n", "status\n", "reboot\n", "reboot-fastboot\n".
 *   - EP0 Vendor Control: bmRequestType=0x40, bRequest=0xFB, wValue=2 -> reboot-fastboot; wValue=1 -> reboot.
 */
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "../nuwa-touch/BootResetCore.h"
#include "../nuwa-touch/SmmuBypass.h"

extern "C" {
void nuwa_usb_debug_install(void);
void nuwa_usb_log_putc(char c);
void nuwa_usb_log_write(const char *s, size_t n);
int boot_log_export_put(uint32_t generation, uint32_t total, uint32_t offset,
                        const void *data, uint32_t size);
void boot_log_tick(unsigned now);

extern char boot_progress_banner_text[49][120] __attribute__((weak_import));
extern volatile unsigned boot_progress_banner_rows __attribute__((weak_import));
extern char boot_process_rows[10][120] __attribute__((weak_import));
extern char native_cpufreq_row[120] __attribute__((weak_import));
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t native_legacy_direct[14];
extern volatile uint32_t native_legacy_surfaces[14] __attribute__((weak_import));
extern volatile uint32_t nuwa_adsp_ipcc_id __attribute__((weak_import));
extern volatile uint32_t nuwa_adsp_qmp_st __attribute__((weak_import));
extern volatile uint32_t native_adreno_fence_wait[8] __attribute__((weak_import));
extern volatile uint32_t native_adreno_cp_aperture[4] __attribute__((weak_import));
extern volatile uint32_t nuwa_rtc_raw __attribute__((weak_import));
extern volatile int32_t nuwa_rtc_status __attribute__((weak_import));
void clock_set_calendar_microtime(clock_sec_t secs, clock_usec_t microsecs);
extern volatile uint32_t native_ufs_dpu_state;
extern volatile uint32_t nuwa_dsp_vy;
extern volatile int nuwa_wallpaper_stage __attribute__((weak_import));
extern volatile int nuwa_wallpaper_status __attribute__((weak_import));
extern volatile int nuwa_audio_stage __attribute__((weak_import));
extern volatile int nuwa_audio_status __attribute__((weak_import));
extern volatile uint32_t nuwa_dsp_offer_geom[3] __attribute__((weak_import));
void nuwa_adsp_status_row(char *buf, size_t cap) __attribute__((weak_import));
void nuwa_adsp_get_glink_ring(uint32_t out[4]) __attribute__((weak_import));
void nuwa_speaker_status_row(char *buf, size_t cap) __attribute__((weak_import));
void nuwa_wifi_status_row(char *buf, size_t cap) __attribute__((weak_import));
extern volatile uint32_t nuwa_therm_cpu_cap_pct __attribute__((weak_import));
extern volatile uint32_t nuwa_therm_gpu_max_lvl __attribute__((weak_import));
extern void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc);
extern void nuwa_backlight_force(uint32_t level);

char nuwa_usb_debug_row[96] = "";
}

namespace {

/* Physical bases on SM8550 (nuwa). */
constexpr uint64_t kGccUsbBase   = 0x00139000ULL;
constexpr uint64_t kDwc3Base     = 0x0a600000ULL;
constexpr size_t   kDwc3Size     = 0xe000u;
constexpr uint64_t kQscratchBase = 0x0a6f8000ULL;
constexpr size_t   kQscratchSize = 0x1000u;
constexpr uint32_t kQscratchHsPhyCtrl = 0x810u; /* 0x0a6f8810: UTMI_OTG_VBUS_VALID=bit20, SW_SESSVLD_SEL=bit28 */
constexpr uint64_t kAppsSmmuBase = 0x15000000ULL;
constexpr size_t   kAppsSmmuSize = 0xd0000u;
constexpr uint16_t kUsbSmmuSid   = 0x0040u;

constexpr uint64_t kSpmiCoreBase  = 0x0c400000ULL;
constexpr uint64_t kSpmiCnfgBase  = 0x0c42d000ULL;
constexpr uint64_t kSpmiObsBase   = 0x0c440000ULL;
constexpr uint64_t kSpmiChnlsBase = 0x0c500000ULL;

/* DWC3 register offsets (verified against uefi-nuwa Dwc3.h). */
constexpr uint32_t kGctl        = 0xc110u;
constexpr uint32_t kGsnpsid     = 0xc120u;
constexpr uint32_t kGusb2PhyCfg = 0xc200u;
constexpr uint32_t kGevntAdrLo  = 0xc400u;
constexpr uint32_t kGevntAdrHi  = 0xc404u;
constexpr uint32_t kGevntSiz    = 0xc408u;
constexpr uint32_t kGevntCount  = 0xc40cu;
constexpr uint32_t kDcfg        = 0xc700u;
constexpr uint32_t kDctl        = 0xc704u;
constexpr uint32_t kDevten      = 0xc708u;
constexpr uint32_t kDsts        = 0xc70cu;
constexpr uint32_t kDalepena    = 0xc720u;

static inline uint32_t depBase(unsigned pep) { return 0xc800u + pep * 0x10u; }
constexpr uint32_t kDepCmdPar2 = 0x00u;
constexpr uint32_t kDepCmdPar1 = 0x04u;
constexpr uint32_t kDepCmdPar0 = 0x08u;
constexpr uint32_t kDepCmd     = 0x0cu;

/* DEPCMD opcodes. */
constexpr uint32_t kCmdSetEpCfg       = 1u;
constexpr uint32_t kCmdSetXferCfg     = 2u;
constexpr uint32_t kCmdSetStall       = 4u;
constexpr uint32_t kCmdClearStall     = 5u;
constexpr uint32_t kCmdStartTransfer  = 6u;
constexpr uint32_t kCmdEndTransfer    = 8u;
constexpr uint32_t kCmdStartNewCfg    = 9u;
constexpr uint32_t kCmdAct            = (1u << 10);

/* TRB control fields. */
constexpr uint32_t kTrbHwo            = (1u << 0);
constexpr uint32_t kTrbLst            = (1u << 1);
constexpr uint32_t kTrbIoc            = (1u << 11);
constexpr uint32_t kTrbCtlNormal      = (1u << 4);
constexpr uint32_t kTrbCtlSetup       = (2u << 4);
constexpr uint32_t kTrbCtlStatus2     = (3u << 4);
constexpr uint32_t kTrbCtlStatus3     = (4u << 4);
constexpr uint32_t kTrbCtlCtrlData    = (5u << 4);

struct Dwc3Trb {
	uint32_t bpl;
	uint32_t bph;
	uint32_t size;
	uint32_t ctrl;
};

struct UsbSetupPkt {
	uint8_t  bmRequestType;
	uint8_t  bRequest;
	uint16_t wValue;
	uint16_t wIndex;
	uint16_t wLength;
} __attribute__((packed));

/* DMA layout inside one contiguous 64 KiB buffer. */
constexpr size_t kDmaBufBytes   = 65536u;
constexpr size_t kEvtRingOff    = 0x0000u;
constexpr size_t kEvtRingBytes  = 4096u;
constexpr size_t kSetupBufOff   = 0x1000u;
constexpr size_t kEp0DataOff    = 0x1100u;
constexpr size_t kEp0DataMax    = 1024u;
constexpr size_t kEp0OutTrbOff  = 0x1800u;
constexpr size_t kEp0InTrbOff   = 0x1840u;
constexpr size_t kBulkInTrbOff  = 0x1880u;
constexpr size_t kBulkOutTrbOff = 0x18c0u;
constexpr size_t kBulkInBufOff  = 0x2000u;
constexpr size_t kBulkInMax     = 4096u;
constexpr size_t kBulkOutBufOff = 0x4000u;
constexpr size_t kBulkOutMax    = 512u;

/* USB Descriptors: CDC-ACM (VID 0x1209, PID 0x316D). */
static const uint8_t kDevDesc[18] = {
	18, 0x01, 0x00, 0x02,       /* bLength, DEVICE, USB 2.00 */
	0x02, 0x00, 0x00, 64,       /* Class=CDC, Sub=0, Proto=0, MaxPkt0=64 */
	0x09, 0x12, 0x6d, 0x31,     /* VID=0x1209, PID=0x316D */
	0x00, 0x01,                 /* bcdDevice 1.00 */
	1, 2, 3, 1                  /* iMfg, iProd, iSerial, bNumConfigurations */
};

static const uint8_t kDevQualDesc[10] = {
	10, 0x06, 0x00, 0x02, 0x02, 0x00, 0x00, 64, 1, 0
};

static const uint8_t kCfgDesc[67] = {
	/* Configuration Descriptor (9) */
	9, 0x02, 67, 0, 2, 1, 0, 0xc0, 50,
	/* Interface 0: CDC Control (9) */
	9, 0x04, 0, 0, 1, 0x02, 0x02, 0x00, 0,
	/* CDC Header Functional (5) */
	5, 0x24, 0x00, 0x10, 0x01,
	/* CDC Call Management Functional (5) */
	5, 0x24, 0x01, 0x00, 1,
	/* CDC ACM Functional (4) */
	4, 0x24, 0x02, 0x02,
	/* CDC Union Functional (5) */
	5, 0x24, 0x06, 0, 1,
	/* Endpoint 0x82: Interrupt IN (7) */
	7, 0x05, 0x82, 0x03, 16, 0, 10,
	/* Interface 1: CDC Data (9) */
	9, 0x04, 1, 0, 2, 0x0a, 0x00, 0x00, 0,
	/* Endpoint 0x81: Bulk IN, 512 B (7) */
	7, 0x05, 0x81, 0x02, 0x00, 0x02, 0,
	/* Endpoint 0x01: Bulk OUT, 512 B (7) */
	7, 0x05, 0x01, 0x02, 0x00, 0x02, 0,
};

/* Lockless 64 KiB TX log ring buffer. */
constexpr uint32_t kLogRingSize = 65536u;
constexpr uint32_t kLogRingMask = kLogRingSize - 1u;
static char gLogRing[kLogRingSize];
static volatile uint32_t gLogWr = 0;
static volatile uint32_t gLogRd = 0;

/* Driver state. */
static IODeviceMemory *gDwc3Mem = nullptr;
static IOMemoryMap *gDwc3Map = nullptr;
static volatile uint8_t *gDwc3 = nullptr;
static IOBufferMemoryDescriptor *gDmaDesc = nullptr;
static uint8_t *gDmaVa = nullptr;
static uint64_t gDmaPa = 0;

enum Ep0State : uint8_t {
	kEp0Setup = 0,
	kEp0DataIn,
	kEp0DataOut,
	kEp0WaitStatus2In,
	kEp0WaitStatus3In,
	kEp0WaitStatus3Out,
	kEp0StatusIn,
	kEp0StatusOut,
};

static uint32_t gEvtOff = 0;
static uint8_t  gConfigVal = 0;
static uint8_t  gLineCoding[7] = {0x00, 0xc2, 0x01, 0x00, 0x00, 0x00, 0x08}; /* 115200 8N1 */
static bool     gDtr = false;
static bool     gEp0Configured = false;
static bool     gEp0OutArmed = false;
static Ep0State gEp0State = kEp0Setup;
static bool     gEp0DataOut = false;
static uint8_t  gEp0PendingReq = 0;
static bool     gBulkInBusy = false;
static bool     gBulkOutArmed = false;
static uint32_t gBulkInRsc = 0;
static uint32_t gBulkOutRsc = 0;
static uint32_t gEp0OutRsc = 0;
static uint32_t gEp0InRsc = 0;
static volatile uint32_t gTxBytes = 0;
static volatile uint32_t gRxBytes = 0;
static volatile uint32_t gEvtTotal = 0;
static volatile uint32_t gDispFpsX10 = 0;
static volatile uint32_t gDirFpsX10 = 0;
static volatile uint32_t gPeakFpsX10 = 0;
static volatile uint32_t gPeakDirFpsX10 = 0;
static volatile uint32_t gAvgFpsX10 = 0;
static volatile uint32_t gLow1FpsX10 = 0;
static IOMemoryMap *gMdpMap = nullptr;
static volatile uint32_t *gMdpVa = nullptr;
static IOMemoryMap *gTsensMap[3] = { nullptr, nullptr, nullptr };
static volatile uint32_t *gTsensVa[3] = { nullptr, nullptr, nullptr };
static volatile uint32_t gRebootAction = 0; /* 1=normal, 2=fastboot */
static bool     gStarted = false;
static char     gCmdLine[128] = "";
static size_t   gCmdLen = 0;

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

static inline void dmaClean(const void *addr, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(addr) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static inline void dmaInv(void *addr, size_t len) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~63ULL;
	uintptr_t end = (reinterpret_cast<uintptr_t>(addr) + len + 63ULL) & ~63ULL;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static void logRingPush(const char *s, size_t n) {
	for (size_t i = 0; i < n; ++i) {
		uint32_t w = __atomic_load_n(&gLogWr, __ATOMIC_RELAXED);
		for (;;) {
			const uint32_t r = __atomic_load_n(&gLogRd, __ATOMIC_ACQUIRE);
			if ((w - r) >= kLogRingSize - 1u) {
				/* Drop newest when full so only logRingPop writes gLogRd. */
				return;
			}
			if (__atomic_compare_exchange_n(&gLogWr, &w, w + 1u, true,
			                                __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
				gLogRing[w & kLogRingMask] = s[i];
				break;
			}
		}
	}
}

static size_t logRingPop(char *dst, size_t maxBytes) {
	uint32_t r = __atomic_load_n(&gLogRd, __ATOMIC_RELAXED);
	const uint32_t w = __atomic_load_n(&gLogWr, __ATOMIC_ACQUIRE);
	size_t n = 0;
	while (n < maxBytes && r != w) {
		dst[n++] = gLogRing[r & kLogRingMask];
		++r;
	}
	if (n) {
		__atomic_store_n(&gLogRd, r, __ATOMIC_RELEASE);
	}
	return n;
}

static bool depCmd(unsigned pep, uint32_t cmd, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *outCmd = nullptr) {
	const uint32_t base = depBase(pep);
	wr32(gDwc3, base + kDepCmdPar2, p2);
	wr32(gDwc3, base + kDepCmdPar1, p1);
	wr32(gDwc3, base + kDepCmdPar0, p0);
	wr32(gDwc3, base + kDepCmd, cmd | kCmdAct);
	for (unsigned i = 0; i < 2000u; ++i) {
		const uint32_t v = rd32(gDwc3, base + kDepCmd);
		if ((v & kCmdAct) == 0u) {
			if (outCmd) *outCmd = v;
			return ((v >> 12) & 0xfu) == 0u;
		}
		IODelay(5);
	}
	return false;
}

static void stopEp0() {
	if (gEp0OutRsc) {
		(void)depCmd(0u, kCmdEndTransfer | (1u << 11) | (gEp0OutRsc << 16), 0u, 0u, 0u);
		gEp0OutRsc = 0u;
	}
	if (gEp0InRsc) {
		(void)depCmd(1u, kCmdEndTransfer | (1u << 11) | (gEp0InRsc << 16), 0u, 0u, 0u);
		gEp0InRsc = 0u;
	}
	gEp0OutArmed = false;
	gEp0State = kEp0Setup;
}

static void queueEp0Setup() {
	if (gEp0OutArmed) return;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0OutTrbOff);
	const uint64_t bufPa = gDmaPa + kSetupBufOff;
	const uint64_t trbPa = gDmaPa + kEp0OutTrbOff;
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = 8u;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlSetup;
	dmaClean(trb, sizeof(*trb));
	dmaInv(gDmaVa + kSetupBufOff, 64u);
	gEp0State = kEp0Setup;
	uint32_t out = 0u;
	if (depCmd(0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gEp0OutRsc = (out >> 16) & 0x7fu;
		gEp0OutArmed = true;
	}
}

static void queueEp0Data(bool dirIn, size_t len) {
	const size_t trbOff = dirIn ? kEp0InTrbOff : kEp0OutTrbOff;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + trbOff);
	const uint64_t bufPa = gDmaPa + kEp0DataOff;
	const uint64_t trbPa = gDmaPa + trbOff;
	/* DWC3 requires EP0 OUT DATA TRB length to be a non-zero multiple of MaxPacketSize0 (64 B). */
	const size_t trbLen = dirIn ? len : (((len + 63u) & ~63u) ? ((len + 63u) & ~63u) : 64u);
	if (dirIn) {
		dmaClean(gDmaVa + kEp0DataOff, len);
	} else {
		dmaInv(gDmaVa + kEp0DataOff, trbLen);
	}
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = static_cast<uint32_t>(trbLen);
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlCtrlData;
	dmaClean(trb, sizeof(*trb));
	gEp0State = dirIn ? kEp0DataIn : kEp0DataOut;
	uint32_t out = 0u;
	if (depCmd(dirIn ? 1u : 0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		if (dirIn) gEp0InRsc = (out >> 16) & 0x7fu;
		else       gEp0OutRsc = (out >> 16) & 0x7fu;
	}
}

static void queueEp0Status(bool dirIn, bool threeStage) {
	const size_t trbOff = dirIn ? kEp0InTrbOff : kEp0OutTrbOff;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + trbOff);
	const uint64_t trbPa = gDmaPa + trbOff;
	trb->bpl  = 0u;
	trb->bph  = 0u;
	trb->size = 0u;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | (threeStage ? kTrbCtlStatus3 : kTrbCtlStatus2);
	dmaClean(trb, sizeof(*trb));
	gEp0State = dirIn ? kEp0StatusIn : kEp0StatusOut;
	uint32_t out = 0u;
	if (depCmd(dirIn ? 1u : 0u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		if (dirIn) gEp0InRsc = (out >> 16) & 0x7fu;
		else       gEp0OutRsc = (out >> 16) & 0x7fu;
	}
}

static void expectEp0Status(bool dirIn, bool threeStage) {
	if (!threeStage) {
		gEp0State = kEp0WaitStatus2In;
	} else {
		gEp0State = dirIn ? kEp0WaitStatus3In : kEp0WaitStatus3Out;
	}
}

static void stallEp0() {
	(void)depCmd(0u, kCmdSetStall, 0u, 0u, 0u);
	gEp0OutArmed = false;
	queueEp0Setup();
}

static void armBulkOut() {
	if (!gConfigVal || gBulkOutArmed) return;
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkOutTrbOff);
	const uint64_t bufPa = gDmaPa + kBulkOutBufOff;
	const uint64_t trbPa = gDmaPa + kBulkOutTrbOff;
	dmaInv(gDmaVa + kBulkOutBufOff, kBulkOutMax);
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = kBulkOutMax;
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlNormal;
	dmaClean(trb, sizeof(*trb));
	uint32_t out = 0;
	if (depCmd(2u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gBulkOutRsc = (out >> 16) & 0x7fu;
		gBulkOutArmed = true;
	}
}

static void kickBulkIn() {
	if (!gConfigVal || gBulkInBusy) return;
	const size_t n = logRingPop(reinterpret_cast<char *>(gDmaVa + kBulkInBufOff), kBulkInMax);
	if (n == 0u) return;
	dmaClean(gDmaVa + kBulkInBufOff, n);
	Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkInTrbOff);
	const uint64_t bufPa = gDmaPa + kBulkInBufOff;
	const uint64_t trbPa = gDmaPa + kBulkInTrbOff;
	trb->bpl  = static_cast<uint32_t>(bufPa & 0xffffffffu);
	trb->bph  = static_cast<uint32_t>(bufPa >> 32);
	trb->size = static_cast<uint32_t>(n);
	trb->ctrl = kTrbHwo | kTrbLst | kTrbIoc | kTrbCtlNormal;
	dmaClean(trb, sizeof(*trb));
	uint32_t out = 0;
	if (depCmd(3u, kCmdStartTransfer, static_cast<uint32_t>(trbPa >> 32),
	           static_cast<uint32_t>(trbPa & 0xffffffffu), 0u, &out)) {
		gBulkInRsc = (out >> 16) & 0x7fu;
		gBulkInBusy = true;
		gTxBytes = gTxBytes + static_cast<uint32_t>(n);
	}
}

static void configureEp0(bool modify) {
	const uint32_t action = modify ? (2u << 30) : 0u; /* 2 = DEPCFG_ACTION_MODIFY */
	if (!modify) {
		/* StartNewCfg on EP0 (XferRscIdx = 0). */
		(void)depCmd(0u, kCmdStartNewCfg, 0u, 0u, 0u);
	}
	/* Phys EP 0 = Control OUT, maxpkt 64, burst 0, intr 0. */
	(void)depCmd(0u, kCmdSetEpCfg, action | (64u << 3), (0u << 25) | (1u << 8) | (1u << 9) | (1u << 10), 0u);
	if (!modify) (void)depCmd(0u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 1 = Control IN, maxpkt 64, FIFO 0, intr 0. */
	(void)depCmd(1u, kCmdSetEpCfg, action | (64u << 3) | (0u << 17), (1u << 25) | (1u << 8) | (1u << 9) | (1u << 10), 0u);
	if (!modify) (void)depCmd(1u, kCmdSetXferCfg, 1u, 0u, 0u);
	wr32(gDwc3, kDalepena, 0x3u);
	gEp0Configured = true;
}

static void configureDataEps() {
	/* StartNewCfg on EP0 with XferRscIdx = 2 (preserve EP0 OUT/IN). */
	(void)depCmd(0u, kCmdStartNewCfg | (2u << 16), 0u, 0u, 0u);
	/* Phys EP 2 = EP 1 OUT (Bulk, maxpkt 512). */
	(void)depCmd(2u, kCmdSetEpCfg, (2u << 1) | (512u << 3),
	             (2u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(2u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 3 = EP 1 IN (Bulk, maxpkt 512, TX FIFO 1). */
	(void)depCmd(3u, kCmdSetEpCfg, (2u << 1) | (512u << 3) | (1u << 17),
	             (3u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(3u, kCmdSetXferCfg, 1u, 0u, 0u);
	/* Phys EP 5 = EP 2 IN (Interrupt, maxpkt 16, TX FIFO 2). */
	(void)depCmd(5u, kCmdSetEpCfg, (3u << 1) | (16u << 3) | (2u << 17),
	             (5u << 25) | (1u << 8) | (1u << 9), 0u);
	(void)depCmd(5u, kCmdSetXferCfg, 1u, 0u, 0u);
	wr32(gDwc3, kDalepena, 0x3u | (1u << 2) | (1u << 3) | (1u << 5));
	gBulkInBusy = false;
	gBulkOutArmed = false;
	armBulkOut();
}

static void dumpStatusToUsb() {
	const char *hdr = "=== NUWA STATUS ===\r\n";
	logRingPush(hdr, strlen(hdr));
	unsigned bannerCnt = 0;
	if (&boot_progress_banner_rows != nullptr && &boot_progress_banner_text != nullptr) {
		bannerCnt = __atomic_load_n(&boot_progress_banner_rows, __ATOMIC_ACQUIRE);
		if (bannerCnt > 49u) bannerCnt = 49u;
		for (uint32_t i = 0; i < bannerCnt; ++i) {
			const char *row = boot_progress_banner_text[i];
			if (row[0]) {
				logRingPush(row, strnlen(row, 119u));
				logRingPush("\r\n", 2u);
			}
		}
	}
	if (bannerCnt == 0u && &boot_process_rows != nullptr) {
		for (uint32_t i = 0; i < 10u; ++i) {
			const char *row = boot_process_rows[i];
			if (row[0]) {
				logRingPush("PROCE ", 6u);
				logRingPush(row, strnlen(row, 119u));
				logRingPush("\r\n", 2u);
			}
		}
	}
	if (&native_cpufreq_row != nullptr && native_cpufreq_row[0]) {
		logRingPush("CPU ", 4u);
		logRingPush(native_cpufreq_row, strnlen(native_cpufreq_row, 119u));
		logRingPush("\r\n", 2u);
	}
	{
		uint32_t blReq = 0, blWr = 0;
		int32_t hzRc = -1;
		nuwa_backlight_get_stats(&blReq, &blWr, &hzRc);
		const uint32_t fps10 = __atomic_load_n(&gDispFpsX10, __ATOMIC_RELAXED);
		const uint32_t dfps10 = __atomic_load_n(&gDirFpsX10, __ATOMIC_RELAXED);
		const uint32_t pk10 = __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED);
		const uint32_t dpk10 = __atomic_load_n(&gPeakDirFpsX10, __ATOMIC_RELAXED);
		const uint32_t avg10 = __atomic_load_n(&gAvgFpsX10, __ATOMIC_RELAXED);
		const uint32_t low10 = __atomic_load_n(&gLow1FpsX10, __ATOMIC_RELAXED);
		char disp[256];
		snprintf(disp, sizeof(disp),
		         "DISP fps=%u.%u dir_fps=%u.%u pk=%u.%u/%u.%u avg=%u.%u low1=%u.%u flips=%u lat=%u ret=%u dir=%u cpy=%u d2=%u d7=%u w8=%u vy=%u dpu=%08x bl=%u/%u hz120=%d\r\n",
		         fps10 / 10u, fps10 % 10u, dfps10 / 10u, dfps10 % 10u,
		         pk10 / 10u, pk10 % 10u, dpk10 / 10u, dpk10 % 10u,
		         avg10 / 10u, avg10 % 10u, low10 / 10u, low10 % 10u,
		         native_legacy_swapstat[9], native_legacy_swapstat[10], native_legacy_swapstat[11],
		         native_legacy_direct[0], native_legacy_swapstat[7],
		         native_legacy_direct[2], native_legacy_direct[7], native_legacy_direct[13],
		         __atomic_load_n(&nuwa_dsp_vy, __ATOMIC_RELAXED),
		         native_ufs_dpu_state, blReq, blWr, hzRc);
		logRingPush(disp, strlen(disp));
		if ((native_ufs_dpu_state >> 31) && !gMdpVa) {
			if (IODeviceMemory *m = IODeviceMemory::withRange(0x0ae01000ULL, 0x8000ULL)) {
				gMdpMap = m->map(kIOMapAnywhere | kIOMapInhibitCache);
				m->release();
				if (gMdpMap) gMdpVa = reinterpret_cast<volatile uint32_t *>(gMdpMap->getVirtualAddress());
			}
		}
		if (gMdpVa) {
			char geom[256];
			snprintf(geom, sizeof(geom),
			         "DPU  v0=%08x/%08x/%08x v1=%08x/%08x/%08x off=%ux%u/%u wp=%d/%d au=%d/%d map=%u/%u lat_us=%u iova=%08x str=%x slen=%u sfmt=%08x/%u\r\n",
			         gMdpVa[0x4000 / 4], gMdpVa[0x4004 / 4], gMdpVa[0x400c / 4],
			         gMdpVa[0x6000 / 4], gMdpVa[0x6004 / 4], gMdpVa[0x600c / 4],
			         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[0], __ATOMIC_RELAXED) : 0u),
			         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[1], __ATOMIC_RELAXED) : 0u),
			         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[2], __ATOMIC_RELAXED) : 0u),
			         (&nuwa_wallpaper_stage != nullptr ? __atomic_load_n(&nuwa_wallpaper_stage, __ATOMIC_RELAXED) : 0),
			         (&nuwa_wallpaper_status != nullptr ? __atomic_load_n(&nuwa_wallpaper_status, __ATOMIC_RELAXED) : -1),
			         (&nuwa_audio_stage != nullptr ? __atomic_load_n(&nuwa_audio_stage, __ATOMIC_RELAXED) : 0),
			         (&nuwa_audio_status != nullptr ? __atomic_load_n(&nuwa_audio_status, __ATOMIC_RELAXED) : -1),
			         static_cast<unsigned>(native_legacy_direct[1]),
			         static_cast<unsigned>(native_legacy_direct[6]),
			         static_cast<unsigned>(native_legacy_direct[11]),
			         gMdpVa[0x4014 / 4], gMdpVa[0x4024 / 4],
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[2]) : 0u),
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[0]) : 0u),
			         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[1]) : 0u));
			logRingPush(geom, strlen(geom));
		}
		if (&native_adreno_fence_wait[0] != nullptr) {
			char frow[160];
			snprintf(frow, sizeof(frow),
			         "FENCE b=%u,%u,%u,%u,%u,%u,%u,%u cp_ap=%x/%x/%x/%x rtc=%u/%d\r\n",
			         static_cast<unsigned>(native_adreno_fence_wait[0]),
			         static_cast<unsigned>(native_adreno_fence_wait[1]),
			         static_cast<unsigned>(native_adreno_fence_wait[2]),
			         static_cast<unsigned>(native_adreno_fence_wait[3]),
			         static_cast<unsigned>(native_adreno_fence_wait[4]),
			         static_cast<unsigned>(native_adreno_fence_wait[5]),
			         static_cast<unsigned>(native_adreno_fence_wait[6]),
			         static_cast<unsigned>(native_adreno_fence_wait[7]),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[0]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[1]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[2]) : 0u),
			         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[3]) : 0u),
			         (&nuwa_rtc_raw != nullptr ? __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED) : 0u),
			         (&nuwa_rtc_status != nullptr ? __atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) : -9));
			logRingPush(frow, strlen(frow));
		}
		if (&nuwa_adsp_status_row != nullptr) {
			char arow[200];
			arow[0] = '\0';
			nuwa_adsp_status_row(arow, sizeof(arow));
			if (arow[0]) {
				if (&nuwa_adsp_get_glink_ring != nullptr) {
					uint32_t gr[4] = {0u, 0u, 0u, 0u};
					nuwa_adsp_get_glink_ring(gr);
					const size_t len = strlen(arow);
					if (len < sizeof(arow) - 1u) {
						snprintf(arow + len, sizeof(arow) - len, " ring=%u/%u/%u/%u ipcc=%x qmpst=%x",
						         gr[0], gr[1], gr[2], gr[3],
						         (&nuwa_adsp_ipcc_id != nullptr ? __atomic_load_n(&nuwa_adsp_ipcc_id, __ATOMIC_RELAXED) : 0u),
						         (&nuwa_adsp_qmp_st != nullptr ? __atomic_load_n(&nuwa_adsp_qmp_st, __ATOMIC_RELAXED) : 0u));
					}
				}
				logRingPush(arow, strlen(arow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_speaker_status_row != nullptr) {
			char srow[160];
			srow[0] = '\0';
			nuwa_speaker_status_row(srow, sizeof(srow));
			if (srow[0]) {
				logRingPush(srow, strlen(srow));
				logRingPush("\r\n", 2);
			}
		}
		if (&nuwa_wifi_status_row != nullptr) {
			char wrow[160];
			wrow[0] = '\0';
			nuwa_wifi_status_row(wrow, sizeof(wrow));
			if (wrow[0]) {
				logRingPush(wrow, strlen(wrow));
				logRingPush("\r\n", 2);
			}
		}
		{
			static constexpr uint64_t kTsensBase[3] = { 0x0c271000ULL, 0x0c272000ULL, 0x0c273000ULL };
			for (unsigned idx = 0; idx < 3u; ++idx) {
				if (!gTsensVa[idx]) {
					if (IODeviceMemory *m = IODeviceMemory::withRange(kTsensBase[idx], 0x1000u)) {
						gTsensMap[idx] = m->map(kIOMapAnywhere | kIOMapInhibitCache);
						m->release();
						if (gTsensMap[idx]) {
							gTsensVa[idx] = reinterpret_cast<volatile uint32_t *>(gTsensMap[idx]->getVirtualAddress());
						}
					}
				}
			}
			auto readMaxDeciC = [](volatile uint32_t *va, unsigned lo, unsigned hi) -> int32_t {
				if (!va) return -999;
				int32_t mx = -999;
				for (unsigned n = lo; n <= hi; ++n) {
					uint32_t v = va[(0x0a0u + 4u * n) / 4u];
					if (v & (1u << 21)) {
						int32_t t = static_cast<int32_t>(v & 0xfffu);
						if (t & 0x800) t |= ~0xfff;
						if (t > mx) mx = t;
					}
				}
				return mx;
			};
			int32_t cpuBig = readMaxDeciC(gTsensVa[0], 1u, 15u);
			int32_t cpuLit = readMaxDeciC(gTsensVa[1], 1u, 3u);
			int32_t cpuMax = (cpuBig > cpuLit) ? cpuBig : cpuLit;
			int32_t ddrT   = readMaxDeciC(gTsensVa[1], 9u, 9u);
			int32_t gpuMax = readMaxDeciC(gTsensVa[2], 1u, 8u);
			char trow[128];
			const unsigned cCap = (&nuwa_therm_cpu_cap_pct != nullptr)
			    ? __atomic_load_n(&nuwa_therm_cpu_cap_pct, __ATOMIC_RELAXED) : 100u;
			const unsigned gCap = (&nuwa_therm_gpu_max_lvl != nullptr)
			    ? __atomic_load_n(&nuwa_therm_gpu_max_lvl, __ATOMIC_RELAXED) : 8u;
			snprintf(trow, sizeof(trow),
			         "THERM cpu=%d.%dC gpu=%d.%dC ddr=%d.%dC cap=%u%%/L%u\r\n",
			         cpuMax / 10, (cpuMax >= 0 ? cpuMax : -cpuMax) % 10,
			         gpuMax / 10, (gpuMax >= 0 ? gpuMax : -gpuMax) % 10,
			         ddrT / 10, (ddrT >= 0 ? ddrT : -ddrT) % 10,
			         cCap, gCap);
			logRingPush(trow, strlen(trow));
		}
	}
	const char *ftr = "=== END STATUS ===\r\n";
	logRingPush(ftr, strlen(ftr));
}

static void handleBulkCmd(const char *cmd) {
	if (strcmp(cmd, "ping") == 0) {
		const char *r = "pong nuwa-usb-debug\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "help") == 0) {
		const char *r = "cmds: ping|status|dpu|fps|fps-reset|gpu|wifi|adsp|spk|rtc|rtc-set <unix>|bl <0..2047>|reboot|fastboot\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "status") == 0) {
		dumpStatusToUsb();
	} else if (strcmp(cmd, "dpu") == 0) {
		char row[256];
		snprintf(row, sizeof(row),
		         "DPU  off=%ux%u/%u wp=%d/%d au=%d/%d map=%u/%u lat_us=%u str=%x slen=%u sfmt=%08x/%u\r\n",
		         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[0], __ATOMIC_RELAXED) : 0u),
		         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[1], __ATOMIC_RELAXED) : 0u),
		         (&nuwa_dsp_offer_geom[0] != nullptr ? __atomic_load_n(&nuwa_dsp_offer_geom[2], __ATOMIC_RELAXED) : 0u),
		         (&nuwa_wallpaper_stage != nullptr ? __atomic_load_n(&nuwa_wallpaper_stage, __ATOMIC_RELAXED) : 0),
		         (&nuwa_wallpaper_status != nullptr ? __atomic_load_n(&nuwa_wallpaper_status, __ATOMIC_RELAXED) : -1),
		         (&nuwa_audio_stage != nullptr ? __atomic_load_n(&nuwa_audio_stage, __ATOMIC_RELAXED) : 0),
		         (&nuwa_audio_status != nullptr ? __atomic_load_n(&nuwa_audio_status, __ATOMIC_RELAXED) : -1),
		         static_cast<unsigned>(native_legacy_direct[1]),
		         static_cast<unsigned>(native_legacy_direct[6]),
		         static_cast<unsigned>(native_legacy_direct[11]),
		         (gMdpVa ? gMdpVa[0x4024 / 4] : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[2]) : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[0]) : 0u),
		         (&native_legacy_surfaces[0] != nullptr ? static_cast<unsigned>(native_legacy_surfaces[1]) : 0u));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "fps") == 0) {
		const uint32_t f10 = __atomic_load_n(&gDispFpsX10, __ATOMIC_RELAXED);
		const uint32_t pk10 = __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED);
		const uint32_t avg10 = __atomic_load_n(&gAvgFpsX10, __ATOMIC_RELAXED);
		const uint32_t low10 = __atomic_load_n(&gLow1FpsX10, __ATOMIC_RELAXED);
		char row[160];
		snprintf(row, sizeof(row), "FPS cur=%u.%u pk=%u.%u avg=%u.%u low1=%u.%u flips=%u w8=%u\r\n",
		         f10 / 10u, f10 % 10u, pk10 / 10u, pk10 % 10u,
		         avg10 / 10u, avg10 % 10u, low10 / 10u, low10 % 10u,
		         __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED),
		         static_cast<unsigned>(native_legacy_direct[8]));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "fps-reset") == 0) {
		__atomic_store_n(&gPeakFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gPeakDirFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gAvgFpsX10, 0u, __ATOMIC_RELAXED);
		__atomic_store_n(&gLow1FpsX10, 0u, __ATOMIC_RELAXED);
		const char *r = "OK fps-reset\r\n";
		logRingPush(r, strlen(r));
	} else if (strcmp(cmd, "gpu") == 0) {
		char row[160];
		snprintf(row, sizeof(row), "GPU cp_ap=%x/%x/%x/%x b=%u,%u,%u,%u\r\n",
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[0]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[1]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[2]) : 0u),
		         (&native_adreno_cp_aperture[0] != nullptr ? static_cast<unsigned>(native_adreno_cp_aperture[3]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[0]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[1]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[2]) : 0u),
		         (&native_adreno_fence_wait[0] != nullptr ? static_cast<unsigned>(native_adreno_fence_wait[3]) : 0u));
		logRingPush(row, strlen(row));
	} else if (strcmp(cmd, "wifi") == 0) {
		char wrow[160] = {};
		if (&nuwa_wifi_status_row != nullptr) nuwa_wifi_status_row(wrow, sizeof(wrow));
		logRingPush(wrow[0] ? wrow : "WIFI unavailable", wrow[0] ? strlen(wrow) : 16u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "adsp") == 0) {
		char arow[200] = {};
		if (&nuwa_adsp_status_row != nullptr) nuwa_adsp_status_row(arow, sizeof(arow));
		logRingPush(arow[0] ? arow : "ADSP unavailable", arow[0] ? strlen(arow) : 16u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "spk") == 0) {
		char srow[160] = {};
		if (&nuwa_speaker_status_row != nullptr) nuwa_speaker_status_row(srow, sizeof(srow));
		logRingPush(srow[0] ? srow : "SPK unavailable", srow[0] ? strlen(srow) : 15u);
		logRingPush("\r\n", 2);
	} else if (strcmp(cmd, "rtc") == 0) {
		clock_sec_t curSec = 0;
		clock_usec_t curUsec = 0;
		clock_get_calendar_microtime(&curSec, &curUsec);
		char row[128];
		snprintf(row, sizeof(row), "RTC wall=%llu raw=%u st=%d\r\n",
		         static_cast<unsigned long long>(curSec),
		         (&nuwa_rtc_raw != nullptr ? __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED) : 0u),
		         (&nuwa_rtc_status != nullptr ? __atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) : -9));
		logRingPush(row, strlen(row));
	} else if (strncmp(cmd, "rtc-set ", 8) == 0) {
		uint64_t secs = 0;
		for (const char *p = cmd + 8; *p >= '0' && *p <= '9'; ++p) {
			secs = secs * 10ULL + static_cast<uint64_t>(*p - '0');
		}
		if (secs > 1577836800ULL && secs < 4102444800ULL) {
			clock_set_calendar_microtime(static_cast<clock_sec_t>(secs), 0);
			char row[64];
			snprintf(row, sizeof(row), "OK rtc-set=%llu\r\n", static_cast<unsigned long long>(secs));
			logRingPush(row, strlen(row));
		} else {
			const char *r = "ERR rtc-set range (1577836801..4102444799)\r\n";
			logRingPush(r, strlen(r));
		}
	} else if (strcmp(cmd, "reboot-fastboot") == 0 || strcmp(cmd, "fastboot") == 0) {
		const char *r = "OK reboot-fastboot\r\n";
		logRingPush(r, strlen(r));
		__atomic_store_n(&gRebootAction, 2u, __ATOMIC_RELEASE);
	} else if (strcmp(cmd, "reboot") == 0) {
		const char *r = "OK reboot\r\n";
		logRingPush(r, strlen(r));
		__atomic_store_n(&gRebootAction, 1u, __ATOMIC_RELEASE);
	} else if (strncmp(cmd, "bl ", 3) == 0) {
		unsigned lvl = 0;
		for (const char *p = cmd + 3; *p >= '0' && *p <= '9'; ++p) {
			lvl = lvl * 10u + static_cast<unsigned>(*p - '0');
			if (lvl > 2047u) {
				lvl = 2047u;
				break;
			}
		}
		nuwa_backlight_force(lvl);
		char r[64];
		snprintf(r, sizeof(r), "OK bl=%u\r\n", lvl);
		logRingPush(r, strlen(r));
	} else if (cmd[0]) {
		const char *r = "ERR unknown cmd (type 'help')\r\n";
		logRingPush(r, strlen(r));
	}
}

static void handleStringDesc(uint8_t idx, uint16_t wLength) {
	uint8_t *dst = gDmaVa + kEp0DataOff;
	size_t len = 0;
	if (idx == 0u) {
		dst[0] = 4; dst[1] = 3; dst[2] = 0x09; dst[3] = 0x04;
		len = 4;
	} else {
		const char *s = (idx == 1u) ? "UniXNU" :
		                (idx == 2u) ? "nuwa USB Debug" : "NUWA-SM8550";
		const size_t sl = strlen(s);
		len = 2u + sl * 2u;
		dst[0] = static_cast<uint8_t>(len);
		dst[1] = 3u;
		for (size_t i = 0; i < sl; ++i) {
			dst[2u + i * 2u] = static_cast<uint8_t>(s[i]);
			dst[3u + i * 2u] = 0u;
		}
	}
	if (len > wLength) len = wLength;
	queueEp0Data(true, len);
}

static void handleSetup(const UsbSetupPkt &s) {
	gEp0DataOut = false;
	gEp0PendingReq = s.bRequest;

	/* Vendor Control: bmRequestType=0x40, bRequest=0xFB -> reboot (wValue=1) / reboot-fastboot (wValue=2). */
	if (s.bmRequestType == 0x40u && s.bRequest == 0xfbu) {
		if (s.wValue == 2u || s.wValue == 1u) {
			__atomic_store_n(&gRebootAction, s.wValue, __ATOMIC_RELEASE);
			expectEp0Status(true, false);
			return;
		}
		stallEp0();
		return;
	}

	/* CDC Class Requests. */
	if ((s.bmRequestType & 0x60u) == 0x20u) {
		if (s.bRequest == 0x20u && s.wLength == 7u) { /* SET_LINE_CODING */
			gEp0DataOut = true;
			queueEp0Data(false, 7u);
			return;
		}
		if (s.bRequest == 0x21u) { /* GET_LINE_CODING */
			size_t n = s.wLength < 7u ? s.wLength : 7u;
			memcpy(gDmaVa + kEp0DataOff, gLineCoding, n);
			queueEp0Data(true, n);
			return;
		}
		if (s.bRequest == 0x22u) { /* SET_CONTROL_LINE_STATE */
			gDtr = (s.wValue & 1u) != 0u;
			expectEp0Status(true, false);
			return;
		}
		expectEp0Status(true, false);
		return;
	}

	/* Standard Requests. */
	if ((s.bmRequestType & 0x60u) == 0x00u) {
		switch (s.bRequest) {
		case 0x00u: { /* GET_STATUS */
			gDmaVa[kEp0DataOff] = 0x01u; /* self-powered */
			gDmaVa[kEp0DataOff + 1] = 0x00u;
			queueEp0Data(true, s.wLength < 2u ? s.wLength : 2u);
			return;
		}
		case 0x01u: /* CLEAR_FEATURE */
			expectEp0Status(true, false);
			return;
		case 0x05u: { /* SET_ADDRESS */
			uint32_t dcfg = rd32(gDwc3, kDcfg);
			dcfg = (dcfg & ~(0x7fu << 3)) | ((static_cast<uint32_t>(s.wValue) & 0x7fu) << 3);
			wr32(gDwc3, kDcfg, dcfg);
			expectEp0Status(true, false);
			return;
		}
		case 0x06u: { /* GET_DESCRIPTOR */
			const uint8_t type = static_cast<uint8_t>(s.wValue >> 8);
			const uint8_t idx  = static_cast<uint8_t>(s.wValue & 0xffu);
			if (type == 1u) {
				size_t n = s.wLength < sizeof(kDevDesc) ? s.wLength : sizeof(kDevDesc);
				memcpy(gDmaVa + kEp0DataOff, kDevDesc, n);
				queueEp0Data(true, n);
				return;
			}
			if (type == 2u) {
				size_t n = s.wLength < sizeof(kCfgDesc) ? s.wLength : sizeof(kCfgDesc);
				memcpy(gDmaVa + kEp0DataOff, kCfgDesc, n);
				queueEp0Data(true, n);
				return;
			}
			if (type == 3u) {
				handleStringDesc(idx, s.wLength);
				return;
			}
			if (type == 6u) {
				size_t n = s.wLength < sizeof(kDevQualDesc) ? s.wLength : sizeof(kDevQualDesc);
				memcpy(gDmaVa + kEp0DataOff, kDevQualDesc, n);
				queueEp0Data(true, n);
				return;
			}
			stallEp0();
			return;
		}
		case 0x08u: { /* GET_CONFIGURATION */
			gDmaVa[kEp0DataOff] = gConfigVal;
			queueEp0Data(true, 1u);
			return;
		}
		case 0x09u: { /* SET_CONFIGURATION */
			gConfigVal = static_cast<uint8_t>(s.wValue & 0xffu);
			if (gConfigVal) {
				configureDataEps();
			}
			expectEp0Status(true, false);
			return;
		}
		default:
			break;
		}
	}
	stallEp0();
}

static void processEvents() {
	uint32_t cnt = rd32(gDwc3, kGevntCount) & 0xfffcu;
	if (cnt == 0u) return;
	dmaInv(gDmaVa + kEvtRingOff, kEvtRingBytes);
	const uint32_t nEv = cnt / 4u;
	gEvtTotal = gEvtTotal + nEv;
	for (uint32_t i = 0; i < nEv; ++i) {
		const uint32_t ev = *reinterpret_cast<const uint32_t *>(gDmaVa + kEvtRingOff + gEvtOff);
		gEvtOff = (gEvtOff + 4u) & (kEvtRingBytes - 1u);

		if (ev & 1u) {
			/* Device-specific event. */
			const uint32_t etype = (ev >> 8) & 0xfu;
			if (etype == 1u) { /* USBRST */
				if (gBulkOutArmed && gBulkOutRsc) {
					(void)depCmd(2u, kCmdEndTransfer | (1u << 11) | (gBulkOutRsc << 16), 0u, 0u, 0u);
				}
				if (gBulkInBusy && gBulkInRsc) {
					(void)depCmd(3u, kCmdEndTransfer | (1u << 11) | (gBulkInRsc << 16), 0u, 0u, 0u);
				}
				gConfigVal = 0u;
				gDtr = false;
				gBulkInBusy = false;
				gBulkOutArmed = false;
				gBulkInRsc = 0u;
				gBulkOutRsc = 0u;
				stopEp0();
				uint32_t dcfg = rd32(gDwc3, kDcfg);
				wr32(gDwc3, kDcfg, dcfg & ~(0x7fu << 3));
				wr32(gDwc3, kDalepena, 0x3u);
			} else if (etype == 2u) { /* CONNECTDONE */
				configureEp0(gEp0Configured);
				queueEp0Setup();
			} else if (etype == 0u) { /* DISCONNEVT */
				if (gBulkOutArmed && gBulkOutRsc) {
					(void)depCmd(2u, kCmdEndTransfer | (1u << 11) | (gBulkOutRsc << 16), 0u, 0u, 0u);
				}
				if (gBulkInBusy && gBulkInRsc) {
					(void)depCmd(3u, kCmdEndTransfer | (1u << 11) | (gBulkInRsc << 16), 0u, 0u, 0u);
				}
				gConfigVal = 0u;
				gDtr = false;
				gBulkInBusy = false;
				gBulkOutArmed = false;
				gBulkInRsc = 0u;
				gBulkOutRsc = 0u;
				stopEp0();
			}
		} else {
			/* Endpoint-specific event. */
			const uint32_t pep   = (ev >> 1) & 0x1fu;
			const uint32_t etype = (ev >> 6) & 0xfu;
			if (etype == 3u && (pep == 0u || pep == 1u)) { /* XFERNOTREADY on EP0 */
				const uint32_t st = (ev >> 12) & 3u;
				if (st == 2u) { /* DEPEVT_STATUS_CONTROL_STATUS */
					if (gEp0State == kEp0WaitStatus2In) {
						queueEp0Status(true, false);
					} else if (gEp0State == kEp0WaitStatus3In) {
						queueEp0Status(true, true);
					} else if (gEp0State == kEp0WaitStatus3Out) {
						queueEp0Status(false, true);
					}
				}
			} else if (etype == 1u) { /* XFERCOMPLETE */
				if (pep == 0u) {
					gEp0OutRsc = 0u;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0OutTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t ctl = trb->ctrl & (0x3fu << 4);
					if (ctl == kTrbCtlSetup) {
						gEp0OutArmed = false;
						dmaInv(gDmaVa + kSetupBufOff, 64u);
						UsbSetupPkt s;
						memcpy(&s, gDmaVa + kSetupBufOff, sizeof(s));
						handleSetup(s);
					} else if (ctl == kTrbCtlCtrlData) {
						if (gEp0DataOut && gEp0PendingReq == 0x20u) {
							dmaInv(gDmaVa + kEp0DataOff, 7u);
							memcpy(gLineCoding, gDmaVa + kEp0DataOff, 7u);
						}
						expectEp0Status(true, true);
					} else {
						queueEp0Setup();
					}
				} else if (pep == 1u) {
					gEp0InRsc = 0u;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kEp0InTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t ctl = trb->ctrl & (0x3fu << 4);
					if (ctl == kTrbCtlCtrlData) {
						expectEp0Status(false, true);
					} else {
						queueEp0Setup();
					}
				} else if (pep == 3u) { /* Bulk IN complete */
					gBulkInBusy = false;
				} else if (pep == 2u) { /* Bulk OUT complete */
					gBulkOutArmed = false;
					Dwc3Trb *trb = reinterpret_cast<Dwc3Trb *>(gDmaVa + kBulkOutTrbOff);
					dmaInv(trb, sizeof(*trb));
					const uint32_t rem = trb->size & 0x00ffffffu;
					const uint32_t got = (rem <= kBulkOutMax) ? (kBulkOutMax - rem) : 0u;
					if (got > 0u) {
						dmaInv(gDmaVa + kBulkOutBufOff, got);
						gRxBytes = gRxBytes + got;
						const char *rx = reinterpret_cast<const char *>(gDmaVa + kBulkOutBufOff);
						for (uint32_t k = 0; k < got; ++k) {
							const char c = rx[k];
							if (c == '\r' || c == '\n') {
								gCmdLine[gCmdLen] = '\0';
								if (gCmdLen > 0u) handleBulkCmd(gCmdLine);
								gCmdLen = 0u;
							} else if (gCmdLen + 1u < sizeof(gCmdLine)) {
								gCmdLine[gCmdLen++] = c;
							}
						}
					}
					armBulkOut();
				}
			}
		}
	}
	wr32(gDwc3, kGevntCount, cnt);
}

static void executeReboot(uint32_t action) {
	if (action == 2u) {
		/* Write SPMI v7 SDAM SID 0, 0x7148 = bootloader (2) using BootResetCore.h. */
		int findRc = -1, setRc = -1;
		int apid = -1, owner = -1;
		uint8_t before = 0, after = 0;
		IODeviceMemory *mCore = IODeviceMemory::withRange(kSpmiCoreBase, 0x3000u);
		IODeviceMemory *mCnfg = IODeviceMemory::withRange(kSpmiCnfgBase, 0x4000u);
		IODeviceMemory *mObs  = IODeviceMemory::withRange(kSpmiObsBase, 0x80000u);
		IODeviceMemory *mChn  = IODeviceMemory::withRange(kSpmiChnlsBase, 0x400000u);
		IOMemoryMap *pCore = mCore ? mCore->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pCnfg = mCnfg ? mCnfg->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		IOMemoryMap *pObs  = mObs  ? mObs->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
		IOMemoryMap *pChn  = mChn  ? mChn->map(kIOMapAnywhere | kIOMapInhibitCache)  : nullptr;
		if (pCore && pCnfg && pObs && pChn) {
			struct br_arbiter arb = {
				reinterpret_cast<volatile uint32_t *>(pCore->getVirtualAddress()),
				reinterpret_cast<volatile uint32_t *>(pCnfg->getVirtualAddress()),
				0u
			};
			struct br_found found = {};
			findRc = br_find(&arb, &found);
			apid = found.apid;
			owner = found.owner;
			if (findRc == 0 && found.apid >= 0) {
				setRc = br_set_bootloader(
				    reinterpret_cast<volatile uint32_t *>(pObs->getVirtualAddress()),
				    reinterpret_cast<volatile uint32_t *>(pChn->getVirtualAddress()),
				    &arb, found.apid, &before, &after);
			}
		}
		if (pChn) pChn->release(); if (mChn) mChn->release();
		if (pObs) pObs->release(); if (mObs) mObs->release();
		if (pCnfg) pCnfg->release(); if (mCnfg) mCnfg->release();
		if (pCore) pCore->release(); if (mCore) mCore->release();

		char msg[128];
		snprintf(msg, sizeof(msg),
		         "SDAM find=%d apid=%d own=%d set=%d b=%02x a=%02x -> PSCI_RESET2\r\n",
		         findRc, apid, owner, setRc, before, after);
		logRingPush(msg, strlen(msg));
	}

	/* Drain any pending reply/SDAM telemetry (~60ms) before dropping USB. */
	for (unsigned i = 0; i < 30u; ++i) {
		processEvents();
		kickBulkIn();
		IOSleep(2);
	}

	/* Quiesce DWC3 before rebooting so host sees clean USB disconnect. */
	if (gDwc3) {
		wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
		IOSleep(5);
	}

	/* On SM8550, PSCI_1_1_FN64_SYSTEM_RESET2 (0xc4000012, reset_type=0 SYSTEM_WARM_RESET)
	 * preserves PMIC SDAM 0x7148 and reboots into fastboot instead of offline charger mode. */
	if (action == 2u) {
		register uint64_t x0 __asm__("x0") = 0xc4000012ULL;
		register uint64_t x1 __asm__("x1") = 0; /* SYSTEM_WARM_RESET */
		register uint64_t x2 __asm__("x2") = 0;
		register uint64_t x3 __asm__("x3") = 0;
		__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
		                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
		                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
	}

	/* Fallback / normal reboot: PSCI SYSTEM_RESET (0x84000009). */
	register uint64_t x0 __asm__("x0") = 0x84000009ULL;
	register uint64_t x1 __asm__("x1") = 0;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;
	__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
	                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
	                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
}

extern "C" vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

/* Pre-mapped SPMI v7 pointers for zero-allocation panic-to-fastboot (36 KiB total). */
static volatile uint32_t *gPanicSpmiCore = nullptr;
static volatile uint32_t *gPanicSpmiCnfg = nullptr;
static volatile uint32_t *gPanicSpmiObs  = nullptr;
static volatile uint32_t *gPanicSpmiChn  = nullptr;
static int gPanicSpmiApid = -1;

static void premapPanicSpmi(void) {
	if (gPanicSpmiApid >= 0) return;
	vm_offset_t vaCore = ml_io_map(kSpmiCoreBase, 0x3000u);
	vm_offset_t vaCnfg = ml_io_map(kSpmiCnfgBase, 0x4000u);
	if (!vaCore || !vaCnfg) return;
	struct br_arbiter arb = {
		reinterpret_cast<volatile uint32_t *>(vaCore),
		reinterpret_cast<volatile uint32_t *>(vaCnfg),
		0u
	};
	struct br_found found = {};
	if (br_find(&arb, &found) != 0 || found.apid < 0) return;
	const uint64_t obsOff  = static_cast<uint64_t>(found.apid) * 0x20ULL;
	const uint64_t obsBase = (kSpmiObsBase + obsOff) & ~0xFFFULL;
	const uint64_t chnOff  = static_cast<uint64_t>(found.apid) * 0x1000ULL;
	vm_offset_t vaObsPage  = ml_io_map(obsBase, 0x1000u);
	vm_offset_t vaChnPage  = ml_io_map(kSpmiChnlsBase + chnOff, 0x1000u);
	if (!vaObsPage || !vaChnPage) return;
	gPanicSpmiCore = reinterpret_cast<volatile uint32_t *>(vaCore);
	gPanicSpmiCnfg = reinterpret_cast<volatile uint32_t *>(vaCnfg);
	gPanicSpmiObs  = reinterpret_cast<volatile uint32_t *>(vaObsPage + ((kSpmiObsBase + obsOff) & 0xFFFULL) - obsOff);
	gPanicSpmiChn  = reinterpret_cast<volatile uint32_t *>(vaChnPage - chnOff);
	__atomic_store_n(&gPanicSpmiApid, found.apid, __ATOMIC_RELEASE);
}

/* Early-panic recovery hook called from osfmk/kern/debug.c (default ON, opt-out via
 * nuwa-panic-fastboot=0). Busy-waits 3s on cntpct_el0 so the panic screen is readable,
 * uses pre-mapped SPMI pages (or falls back to minimal 36 KiB ml_io_map for pre-IOKit
 * panics) to write PMIC SDAM 0x7148, and issues PSCI_1_1_FN64_SYSTEM_RESET2. */
extern "C" void nuwa_panic_reboot_fastboot(void) {
	static volatile uint32_t gInPanicFastboot = 0;
	if (__atomic_exchange_n(&gInPanicFastboot, 1u, __ATOMIC_ACQ_REL) != 0u) {
		return;
	}
	uint64_t freq = 0, t0 = 0, now = 0;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
	__asm__ volatile("mrs %0, cntpct_el0" : "=r"(t0));
	if (freq == 0) freq = 19200000ULL;
	const uint64_t waitTicks = freq * 3ULL;
	do {
		__asm__ volatile("mrs %0, cntpct_el0" : "=r"(now));
	} while ((now - t0) < waitTicks);

	int apid = __atomic_load_n(&gPanicSpmiApid, __ATOMIC_ACQUIRE);
	if (apid >= 0 && gPanicSpmiCore && gPanicSpmiCnfg && gPanicSpmiObs && gPanicSpmiChn) {
		struct br_arbiter arb = { gPanicSpmiCore, gPanicSpmiCnfg, 0u };
		uint8_t before = 0, after = 0;
		(void)br_set_bootloader(gPanicSpmiObs, gPanicSpmiChn, &arb, apid, &before, &after);
	} else {
		vm_offset_t vaCore = ml_io_map(kSpmiCoreBase, 0x3000u);
		vm_offset_t vaCnfg = ml_io_map(kSpmiCnfgBase, 0x4000u);
		if (vaCore && vaCnfg) {
			struct br_arbiter arb = {
				reinterpret_cast<volatile uint32_t *>(vaCore),
				reinterpret_cast<volatile uint32_t *>(vaCnfg),
				0u
			};
			struct br_found found = {};
			if (br_find(&arb, &found) == 0 && found.apid >= 0) {
				const uint64_t obsOff  = static_cast<uint64_t>(found.apid) * 0x20ULL;
				const uint64_t obsBase = (kSpmiObsBase + obsOff) & ~0xFFFULL;
				const uint64_t chnOff  = static_cast<uint64_t>(found.apid) * 0x1000ULL;
				vm_offset_t vaObsPage  = ml_io_map(obsBase, 0x1000u);
				vm_offset_t vaChnPage  = ml_io_map(kSpmiChnlsBase + chnOff, 0x1000u);
				if (vaObsPage && vaChnPage) {
					volatile uint32_t *obsPtr = reinterpret_cast<volatile uint32_t *>(
					    vaObsPage + ((kSpmiObsBase + obsOff) & 0xFFFULL) - obsOff);
					volatile uint32_t *chnPtr = reinterpret_cast<volatile uint32_t *>(
					    vaChnPage - chnOff);
					uint8_t before = 0, after = 0;
					(void)br_set_bootloader(obsPtr, chnPtr, &arb, found.apid, &before, &after);
				}
			}
		}
	}
	register uint64_t x0 __asm__("x0") = 0xc4000012ULL; /* PSCI_1_1_FN64_SYSTEM_RESET2 */
	register uint64_t x1 __asm__("x1") = 0;             /* SYSTEM_WARM_RESET */
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;
	__asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
	                 "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10",
	                 "x11", "x12", "x13", "x14", "x15", "x16", "x17");
}

static uint32_t smmuRd(void *ctx, unsigned off) {
	return rd32(reinterpret_cast<volatile uint8_t *>(ctx), off);
}

static void smmuWr(void *ctx, unsigned off, uint32_t val) {
	wr32(reinterpret_cast<volatile uint8_t *>(ctx), off, val);
}

static void usbDebugThread(void *, wait_result_t) {
	uint32_t tick = 0;
	uint64_t fpsWinStartNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &fpsWinStartNs);
	uint32_t fpsWinFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
	uint32_t fpsWinDir = native_legacy_direct[0];
	constexpr uint32_t kFpsHistCap = 64u;
	uint32_t fpsHist[kFpsHistCap] = {};
	uint32_t fpsHistWr = 0;
	uint32_t fpsHistCnt = 0;
	uint32_t uncfgTicks = 0;
	uint32_t reenumCount = 0;
	for (;;) {
		const uint32_t act = __atomic_load_n(&gRebootAction, __ATOMIC_ACQUIRE);
		if (act != 0u) {
			executeReboot(act);
			__atomic_store_n(&gRebootAction, 0u, __ATOMIC_RELEASE);
		}
		processEvents();
		if (gConfigVal) {
			uncfgTicks = 0;
			armBulkOut();
			kickBulkIn();
		} else if (gDwc3 && reenumCount < 3u && ++uncfgTicks >= 500u) {
			/* Soft-reconnect once every ~10s (up to 3x) if host missed initial RunStop. */
			uncfgTicks = 0;
			++reenumCount;
			wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
			for (unsigned i = 0; i < 50u; ++i) {
				if (rd32(gDwc3, kDsts) & (1u << 22)) break;
				IOSleep(1);
			}
			stopEp0();
			IOSleep(100);
			queueEp0Setup();
			wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) | (1u << 31));
		}
		if ((++tick & 0x3fu) == 0u) {
			uint64_t nowNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
			if (nowNs >= fpsWinStartNs + 1000000000ULL) {
				const uint64_t dtNs = nowNs - fpsWinStartNs;
				const uint32_t curFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
				const uint32_t curDir = __atomic_load_n(&native_legacy_direct[0], __ATOMIC_RELAXED);
				const uint32_t dFlips = curFlips - fpsWinFlips;
				const uint32_t dDir = curDir - fpsWinDir;
				const uint32_t curFps10 = static_cast<uint32_t>((uint64_t(dFlips) * 10000000000ULL) / dtNs);
				const uint32_t curDir10 = static_cast<uint32_t>((uint64_t(dDir) * 10000000000ULL) / dtNs);
				__atomic_store_n(&gDispFpsX10, curFps10, __ATOMIC_RELAXED);
				__atomic_store_n(&gDirFpsX10, curDir10, __ATOMIC_RELAXED);
				if (curFps10 > __atomic_load_n(&gPeakFpsX10, __ATOMIC_RELAXED))
					__atomic_store_n(&gPeakFpsX10, curFps10, __ATOMIC_RELAXED);
				if (curDir10 > __atomic_load_n(&gPeakDirFpsX10, __ATOMIC_RELAXED))
					__atomic_store_n(&gPeakDirFpsX10, curDir10, __ATOMIC_RELAXED);
				if (dFlips >= 5u) {
					fpsHist[fpsHistWr] = curFps10;
					fpsHistWr = (fpsHistWr + 1u) % kFpsHistCap;
					if (fpsHistCnt < kFpsHistCap) ++fpsHistCnt;
					uint64_t sum = 0;
					uint32_t minFps10 = curFps10;
					for (uint32_t i = 0; i < fpsHistCnt; ++i) {
						const uint32_t v = fpsHist[i];
						sum += v;
						if (v < minFps10) minFps10 = v;
					}
					__atomic_store_n(&gAvgFpsX10, static_cast<uint32_t>(sum / fpsHistCnt), __ATOMIC_RELAXED);
					__atomic_store_n(&gLow1FpsX10, minFps10, __ATOMIC_RELAXED);
				}
				fpsWinStartNs = nowNs;
				fpsWinFlips = curFlips;
				fpsWinDir = curDir;
			}
			const uint32_t dsts = gDwc3 ? rd32(gDwc3, kDsts) : 0u;
			snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row),
			         "USB cfg=%u dtr=%u ev=%u tx=%u rx=%u ds=%x",
			         gConfigVal, gDtr ? 1u : 0u, gEvtTotal, gTxBytes, gRxBytes, dsts & 0xffffffu);
		}
		IOSleep((gConfigVal && gDtr) ? 4 : 20);
	}
}

}  // namespace

extern "C" void nuwa_usb_log_putc(char c) {
	logRingPush(&c, 1u);
}

extern "C" void nuwa_usb_log_write(const char *s, size_t n) {
	if (s && n) logRingPush(s, n);
}

extern "C" int boot_log_export_put(uint32_t, uint32_t, uint32_t,
                                   const void *data, uint32_t size) {
	if (data && size) {
		logRingPush(reinterpret_cast<const char *>(data), size);
	}
	return 0;
}

extern "C" void boot_log_tick(unsigned now) {
	/* Stream a compact heartbeat + live status snapshot every 5s when host has DTR open. */
	static unsigned lastSent = 0;
	if (!gConfigVal || !gDtr) return;
	if (now >= lastSent + 5u) {
		lastSent = now;
		dumpStatusToUsb();
	}
}

extern "C" void nuwa_usb_debug_install(void) {
	if (gStarted) return;
	gStarted = true;

	unsigned en = 1u;
	(void)PE_parse_boot_argn("nuwa-usb", &en, sizeof(en));
	if (!en) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB off");
		return;
	}

	/* 1. Verify GCC USB30_PRIM GDSC & clocks are ON before touching DWC3 MMIO. */
	uint32_t gdsc = 0, mCbcr = 0x80000000u, aCbcr = 0x80000000u;
	if (IODeviceMemory *m = IODeviceMemory::withRange(kGccUsbBase, 0x1000u)) {
		if (IOMemoryMap *mp = m->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(mp->getVirtualAddress());
			if (b && mp->getLength() >= 0x1000u) {
				gdsc  = rd32(b, 0x004u);
				mCbcr = rd32(b, 0x018u);
				aCbcr = rd32(b, 0x088u);
			}
			mp->release();
		}
		m->release();
	}
	if (((gdsc & 0x80000000u) == 0u) || ((mCbcr & 0x80000000u) != 0u) || ((aCbcr & 0x80000000u) != 0u)) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row),
		         "USB gated g=%x m=%x a=%x", gdsc >> 24, mCbcr >> 24, aCbcr >> 24);
		return;
	}

	/* 2. Map DWC3 and verify GSNPSID. */
	gDwc3Mem = IODeviceMemory::withRange(kDwc3Base, kDwc3Size);
	gDwc3Map = gDwc3Mem ? gDwc3Mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (!gDwc3Map || !gDwc3Map->getVirtualAddress() || gDwc3Map->getLength() < kDwc3Size) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dwc3 map fail");
		return;
	}
	gDwc3 = reinterpret_cast<volatile uint8_t *>(gDwc3Map->getVirtualAddress());
	const uint32_t snpsid = rd32(gDwc3, kGsnpsid);
	const uint32_t hi = snpsid & 0xffff0000u;
	if (hi != 0x55330000u && hi != 0x33310000u && hi != 0x33320000u) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB bad id=%08x", snpsid);
		return;
	}

	/* 3. Quiesce UEFI DWC3 cleanly before touching apps-smmu or DMA. */
	wr32(gDwc3, kDevten, 0u);
	wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) & ~(1u << 31));
	for (unsigned i = 0; i < 50u; ++i) {
		if (rd32(gDwc3, kDsts) & (1u << 22)) break;
		IOSleep(1);
	}
	wr32(gDwc3, kDctl, (1u << 30)); /* CSftRst */
	for (unsigned i = 0; i < 50u; ++i) {
		if ((rd32(gDwc3, kDctl) & (1u << 30)) == 0u) break;
		IOSleep(1);
	}

	/* 4. Allocate 64 KiB 36-bit page-aligned physically contiguous DMA buffer
	 * (matches apps-smmu iova-width=36 & NuwaTouchProbe; nuwa RAM sits above 4 GiB). */
	gDmaDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous,
	    kDmaBufBytes, 0x0000000FFFFFF000ULL);
	if (!gDmaDesc || gDmaDesc->prepare() != kIOReturnSuccess) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dma alloc fail");
		return;
	}
	gDmaVa = reinterpret_cast<uint8_t *>(gDmaDesc->getBytesNoCopy());
	IOByteCount segLen = 0;
	gDmaPa = gDmaDesc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
	if (!gDmaVa || !gDmaPa || segLen < kDmaBufBytes) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB dma seg fail");
		return;
	}
	memset(gDmaVa, 0, kDmaBufBytes);
	dmaClean(gDmaVa, kDmaBufBytes);

	/* 5. Configure apps-smmu SID 0x40 shared bypass via bounded SmmuBypass.h.
	 * UEFI fastboot often leaves an exact (mask==0) SMR entry for SID 0x40 pointing
	 * at UEFI's own context bank. Because DWC3 is already quiesced (RunStop=0 + CSftRst),
	 * we can safely repoint that exact SID 0x40 slot to the shared bypass bank. */
	const char *smmuErr = "smmu map";
	if (IODeviceMemory *sm = IODeviceMemory::withRange(kAppsSmmuBase, kAppsSmmuSize)) {
		if (IOMemoryMap *smp = sm->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			if (smp->getVirtualAddress() && smp->getLength() >= kAppsSmmuSize) {
				struct smmu_io sio = {
					reinterpret_cast<void *>(smp->getVirtualAddress()),
					smmuRd,
					smmuWr
				};
				struct smmu_plan plan = smmu_plan_bypass(&sio, kUsbSmmuSid, gDmaPa, kDmaBufBytes);
				if (plan.error && strcmp(plan.error, "conflicting stream mapping") == 0 &&
				    plan.slot < 128u) {
					const uint32_t idr0 = smmuRd(sio.ctx, 0x20u);
					const uint32_t idr1 = smmuRd(sio.ctx, 0x24u);
					unsigned count = idr0 & 0xffu;
					if (count > 128u) count = 128u;
					const unsigned banks = idr1 & 0xffu;
					const unsigned pages = 1u << (((idr1 >> 28) & 7u) + 1u);
					unsigned exactMatches = 0u, otherMatches = 0u;
					for (unsigned i = 0; i < count; ++i) {
						const uint32_t smr = smmuRd(sio.ctx, 0x800u + 4u * i);
						if ((smr & 0x80000000u) == 0u) continue;
						const uint32_t mask = (smr >> 16) & 0x7fffu;
						if (((smr ^ kUsbSmmuSid) & 0x7fffu & ~mask) == 0u) {
							if (mask == 0u && i == plan.slot) ++exactMatches;
							else ++otherMatches;
						}
					}
					if (exactMatches == 1u && otherMatches == 0u && banks >= 2u &&
					    (pages + banks) * 4096u <= kAppsSmmuSize) {
						const unsigned bank = banks - 1u;
						const unsigned cb = (pages + bank) * 4096u;
						const uint32_t sctlr = smmuRd(sio.ctx, cb);
						const uint32_t cbar  = smmuRd(sio.ctx, 0x1000u + 4u * bank);
						const uint32_t cba2r = smmuRd(sio.ctx, 0x1800u + 4u * bank);
						if ((sctlr & 1u) == 0u) {
							if (!(sctlr == 0u && cbar == 0x10000u && cba2r == 1u)) {
								smmuWr(sio.ctx, cb, 0u);
								smmuWr(sio.ctx, 0x1800u + 4u * bank, 1u);
								smmuWr(sio.ctx, 0x1000u + 4u * bank, 0x10000u);
							}
							if (smmuRd(sio.ctx, cb) == 0u &&
							    smmuRd(sio.ctx, 0x1800u + 4u * bank) == 1u &&
							    smmuRd(sio.ctx, 0x1000u + 4u * bank) == 0x10000u) {
								smmuWr(sio.ctx, 0x800u + 4u * plan.slot, 0u);
								smmuWr(sio.ctx, 0xc00u + 4u * plan.slot, bank);
								smmuWr(sio.ctx, 0x800u + 4u * plan.slot, 0x80000000u | kUsbSmmuSid);
								if (smmuRd(sio.ctx, 0x800u + 4u * plan.slot) == (0x80000000u | kUsbSmmuSid) &&
								    smmuRd(sio.ctx, 0xc00u + 4u * plan.slot) == bank) {
									smmuErr = nullptr;
								} else {
									smmuErr = "SMMU repoint readback";
								}
							} else {
								smmuErr = "SMMU repoint bank readback";
							}
						} else {
							smmuErr = "SMMU top bank active";
						}
					} else {
						smmuErr = plan.error;
					}
				} else {
					smmuErr = smmu_configure_bypass(&sio, &plan, kUsbSmmuSid);
				}
			}
			smp->release();
		}
		sm->release();
	}
	if (smmuErr) {
		snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB smmu: %.60s", smmuErr);
		return;
	}

	/* 6. Assert Qualcomm QSCRATCH VBUS override (UTMI_OTG_VBUS_VALID | SW_SESSVLD_SEL)
	 * so DWC3 pulls D+ up reliably in peripheral mode without external extcon/PMIC VBUS IRQ. */
	if (IODeviceMemory *qm = IODeviceMemory::withRange(kQscratchBase, kQscratchSize)) {
		if (IOMemoryMap *qmp = qm->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *qb = reinterpret_cast<volatile uint8_t *>(qmp->getVirtualAddress());
			if (qb && qmp->getLength() >= kQscratchSize) {
				uint32_t hpc = rd32(qb, kQscratchHsPhyCtrl);
				hpc |= (1u << 20) | (1u << 28);
				wr32(qb, kQscratchHsPhyCtrl, hpc);
			}
			qmp->release();
		}
		qm->release();
	}

	/* 7. Initialize DWC3 High-Speed Device Mode (preserving UEFI eUSB2 PHY & PM8550B repeater). */
	uint32_t gctl = rd32(gDwc3, kGctl);
	gctl = (gctl & ~(3u << 12)) | (2u << 12) | 1u; /* PRTCAPDIR=Device, DSBLCLKGTNG=1 */
	wr32(gDwc3, kGctl, gctl);

	uint32_t phy2 = rd32(gDwc3, kGusb2PhyCfg);
	phy2 &= ~((1u << 6) | (1u << 8)); /* clear SUSPHY, ENBLSLPM per nuwa DT */
	wr32(gDwc3, kGusb2PhyCfg, phy2);

	/* High-Speed (DEVSPD = 0), addr = 0, NUMP = 4. */
	uint32_t dcfg = rd32(gDwc3, kDcfg);
	dcfg &= ~(0x7u | (0x7fu << 3) | (0x1fu << 17));
	dcfg |= (4u << 17);
	wr32(gDwc3, kDcfg, dcfg);

	/* Program Event Buffer 0 with INTMASK (bit 31) set so polled mode never fires unhandled GIC SPI 0x85. */
	gEvtOff = 0u;
	wr32(gDwc3, kGevntAdrLo, static_cast<uint32_t>((gDmaPa + kEvtRingOff) & 0xffffffffu));
	wr32(gDwc3, kGevntAdrHi, static_cast<uint32_t>((gDmaPa + kEvtRingOff) >> 32));
	wr32(gDwc3, kGevntSiz, kEvtRingBytes | (1u << 31));
	wr32(gDwc3, kGevntCount, 0u);

	gEp0Configured = false;
	gEp0OutArmed = false;
	configureEp0(false);
	queueEp0Setup();

	/* Enable Reset, ConnectDone, Disconnect events (polled). */
	wr32(gDwc3, kDevten, (1u << 0) | (1u << 1) | (1u << 2));
	wr32(gDwc3, kDctl, rd32(gDwc3, kDctl) | (1u << 31)); /* RunStop = 1 */

	premapPanicSpmi();
	const char *hello = "\r\n[nuwa-usb-debug] DWC3 HS CDC-ACM ready (cmds: ping|status|reboot|reboot-fastboot)\r\n";
	logRingPush(hello, strlen(hello));
	snprintf(nuwa_usb_debug_row, sizeof(nuwa_usb_debug_row), "USB id=%x up", snpsid & 0xffffu);

	thread_t th = nullptr;
	if (kernel_thread_start(usbDebugThread, nullptr, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	}
}
