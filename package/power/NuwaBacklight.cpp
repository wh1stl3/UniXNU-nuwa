// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 MIPI DSI0 AMOLED panel brightness for nuwa (Xiaomi 13 Pro, Samsung m2_38_0c_0a_dsc_cmd),
// adapted from UniXNU fuxi AppleARMBacklight.cpp (DSI0 TPG command-DMA FIFO DCS 0x51).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <stdint.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern volatile uint32_t native_legacy_swapstat[16];
void nuwa_backlight_static_init(void) __asm__("__GLOBAL__sub_I_NuwaBacklight.cpp");
void nuwa_backlight_install(void);
void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc);
void nuwa_backlight_force(uint32_t level);
}

namespace {

constexpr uint64_t kDsi0Base = 0x0ae94000ULL;
constexpr uint64_t kDsi0Size = 0x1000ULL;
constexpr uint32_t kDsiCtrl = 0x04u;
constexpr uint32_t kDsiStatus = 0x08u;
constexpr uint32_t kDsiDmaCtrl = 0x3cu;
constexpr uint32_t kDsiDmaLen = 0x4cu;
constexpr uint32_t kDsiDmaTrigger = 0x90u;
constexpr uint32_t kDsiIntCtrl = 0x110u;
constexpr uint32_t kDsiTpgCtrl = 0x15cu;
constexpr uint32_t kDsiTpgFifo = 0x17cu;
constexpr uint32_t kDsiTpgFifoReset = 0x1ecu;
constexpr uint32_t kDsiDmaSchedule = 0x390u;
constexpr uint32_t kDsiIntStatusBits = 0x55115501u;
constexpr uint32_t kDsiIntError = 1u << 24;
constexpr uint32_t kDsiIntDmaDone = 1u << 0;

constexpr uint32_t kMaxLevel = 2047u;   // mi,mdss-dsi-fac-bl-max-level = 0x7ff
constexpr uint32_t kMinLevel = 48u;     // indoor-visible minimum DBV above AOD LBM (0x14)
constexpr uint32_t kBootDimLevel = 320u;  // pre-UI (!uiReady) low-power boot DBV (320/1024 scale)
constexpr uint32_t kBootMinLevel = 320u;  // pre-UI boot floor until UI flips > 3
constexpr uint32_t kInitLevel = 1024u;  // 50% initial level
constexpr uint32_t kBootDimUi = 860u;   // uiToDbv(860) ~= 318 DBV for smooth fade on restore/takeover
constexpr uint32_t kStepMs = 16u;

// 17-point convex perceptual OLED LUT (~u^2.0): Samsung E6 DBV is linear in luminance while
// human perception is logarithmic; bottom 25% spans 48..136 DBV for silky low-end control,
// 50% = 448 DBV (comfortable indoor), 75% = 1104 DBV, 100% = 2047 DBV.
uint32_t uiToDbv(uint32_t ui) {
	static constexpr uint16_t kLut[17] = {
		48, 56, 72, 98, 136, 188, 256, 342,
		448, 576, 728, 904, 1104, 1324, 1558, 1802, 2047
	};
	if (ui >= kMaxLevel) return kMaxLevel;
	const uint32_t idx = ui >> 7;
	const uint32_t frac = ui & 127u;
	const uint32_t a = kLut[idx];
	const uint32_t b = kLut[idx + 1u];
	return a + (((b - a) * frac) >> 7);
}

IOMemoryMap *gDsiMap = nullptr;
volatile uint32_t *gDsiVa = nullptr;
volatile uint64_t gRequest = 0;
volatile uint32_t gLastReq = kInitLevel;
volatile uint32_t gLastWr = kInitLevel;
volatile int32_t gHz120Rc = -1;
bool gDsiHalt = false;
bool gMetaRegistered = false;

static inline uint32_t rd(uint32_t reg) {
	uint32_t v = gDsiVa[reg / 4u];
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wr(uint32_t reg, uint32_t value) {
	__asm__ volatile("dsb sy" ::: "memory");
	gDsiVa[reg / 4u] = value;
	__asm__ volatile("dsb sy" ::: "memory");
}

static int dsiSendWords(const uint32_t *words, unsigned count) {
	if (!gDsiVa || !words || count == 0u || count > 8u) return 7;
	if ((rd(kDsiCtrl) & 5u) != 5u) return 1;      // controller enabled + command mode
	if (rd(kDsiStatus) & 2u) return 2;            // command DMA busy
	if (rd(kDsiTpgCtrl)) return 3;                // TPG FIFO busy
	if (rd(kDsiIntCtrl) & kDsiIntError) return 4; // pending DSI error

	const uint32_t dma = rd(kDsiDmaCtrl);
	const uint32_t schedule = rd(kDsiDmaSchedule);
	const uint32_t length = rd(kDsiDmaLen);

	wr(kDsiIntCtrl, (rd(kDsiIntCtrl) & ~kDsiIntStatusBits) | kDsiIntDmaDone);
	wr(kDsiTpgCtrl, 0x30006u);
	for (unsigned i = 0; i < count; ++i) {
		wr(kDsiTpgFifo, words[i]);
	}
	wr(kDsiDmaCtrl, (dma & 0x2bffffffu) | 0x10000000u);
	wr(kDsiDmaSchedule, schedule & ~2u);
	wr(kDsiDmaLen, count * 4u);
	wr(kDsiDmaTrigger, 1u);

	int rc = 6;
	uint32_t status = 0;
	for (unsigned n = 0; n < 5000u; ++n) {
		status = rd(kDsiIntCtrl);
		if (status & kDsiIntError) { rc = 5; break; }
		if (status & kDsiIntDmaDone) { rc = 0; break; }
		IODelay(10);
	}

	wr(kDsiIntCtrl, (status & ~kDsiIntStatusBits) | kDsiIntDmaDone);
	wr(kDsiTpgCtrl, 0u);
	wr(kDsiTpgFifoReset, 1u);
	wr(kDsiTpgFifoReset, 0u);
	wr(kDsiDmaCtrl, dma);
	wr(kDsiDmaSchedule, schedule);
	wr(kDsiDmaLen, length);
	return rc;
}

static int dsiSendDcs(uint8_t dt, const uint8_t *bytes, unsigned len) {
	if (!bytes || len == 0u || len > 16u) return 7;
	uint32_t w[5] = {};
	if (dt == 0x15u && len == 2u) {
		w[0] = (0x80u << 24) | (0x15u << 16) | (static_cast<uint32_t>(bytes[1]) << 8) | bytes[0];
		return dsiSendWords(w, 1u);
	}
	w[0] = (0xc0u << 24) | (static_cast<uint32_t>(dt) << 16) | (len & 0xffffu);
	const unsigned pWords = (len + 3u) / 4u;
	for (unsigned i = 0; i < pWords; ++i) {
		uint32_t v = 0u;
		for (unsigned b = 0; b < 4u; ++b) {
			const unsigned idx = i * 4u + b;
			const uint32_t byteVal = (idx < len) ? bytes[idx] : 0xffu;
			v |= (byteVal << (b * 8u));
		}
		w[1u + i] = v;
	}
	return dsiSendWords(w, 1u + pWords);
}

// DCS 0x51 (set_display_brightness), 12-bit big-endian (qcom,mdss-dsi-bl-inverted-dbv)
static int dsiSetBrightness(uint32_t level) {
	const uint8_t cmd[3] = {
		0x51u,
		static_cast<uint8_t>((level >> 8) & 0xffu),
		static_cast<uint8_t>(level & 0xffu),
	};
	return dsiSendDcs(0x39u, cmd, 3u);
}

// Exact 32-packet timing@wqhd_120hz_index_01 DCS sequence from nuwa live.dts (L34826).
static int dsiSwitch120Hz() {
	struct DcsPkt { uint8_t dt; uint8_t len; uint8_t data[15]; };
	static const DcsPkt kSeq[32] = {
		{0x39,  5, {0x2a,0x00,0x00,0x05,0x9f}},
		{0x39,  5, {0x2b,0x00,0x00,0x0c,0x7f}},
		{0x39,  3, {0xf0,0x5a,0x5a}},
		{0x39,  2, {0xc3,0x0c}},
		{0x39,  3, {0xf0,0xa5,0xa5}},
		{0x39,  3, {0xf0,0x5a,0x5a}},
		{0x15,  2, {0xb9,0x41}},
		{0x39,  4, {0xb0,0x00,0x06,0xb9}},
		{0x39,  7, {0xb9,0x0c,0x9e,0x0c,0x9e,0x00,0x1d}},
		{0x39,  2, {0xf7,0x0f}},
		{0x39,  3, {0xf0,0xa5,0xa5}},
		{0x39,  3, {0xf0,0x5a,0x5a}},
		{0x39,  4, {0xb0,0x00,0x08,0xcb}},
		{0x39,  2, {0xcb,0x12}},
		{0x39,  3, {0xbd,0x21,0x02}},
		{0x39,  4, {0xb0,0x00,0x10,0xbd}},
		{0x39,  2, {0xbd,0x00}},
		{0x39,  4, {0xb0,0x00,0x21,0xbd}},
		{0x39, 15, {0xbd,0x01,0x00,0x02,0x00,0x03,0x00,0x04,0x00,0x05,0x00,0x07,0x00,0x0b,0x00}},
		{0x39,  4, {0xb0,0x00,0x61,0xbd}},
		{0x39, 10, {0xbd,0x01,0x00,0x02,0x00,0x03,0x00,0x04,0x00,0x1d}},
		{0x39,  4, {0xb0,0x00,0x12,0xbd}},
		{0x39,  2, {0xbd,0x00}},
		{0x39,  4, {0xb0,0x00,0x17,0xbd}},
		{0x39,  2, {0xbd,0x00}},
		{0x39,  2, {0xbd,0x23}},
		{0x39,  4, {0xb0,0x00,0x14,0xbd}},
		{0x39,  2, {0xbd,0x01}},
		{0x39,  4, {0xb0,0x00,0x16,0xbd}},
		{0x39,  3, {0xbd,0x00,0x00}},
		{0x39,  2, {0xf7,0x0f}},
		{0x39,  3, {0xf0,0xa5,0xa5}},
	};
	for (unsigned i = 0; i < 32u; ++i) {
		int rc = dsiSendDcs(kSeq[i].dt, kSeq[i].data, kSeq[i].len);
		if (rc != 0) {
			return static_cast<int>(i * 10u + static_cast<unsigned>(rc));
		}
	}
	return 0;
}

}  // namespace

class NuwaBacklight : public IOService {
	OSDeclareDefaultStructors(NuwaBacklight)

	IOWorkLoop *loop_ = nullptr;
	IOTimerEventSource *fade_ = nullptr;
	IOTimerEventSource *request_ = nullptr;
	IOTimerEventSource *bootRestore_ = nullptr;
	uint32_t level_ = kInitLevel;
	uint32_t from_ = kInitLevel;
	uint32_t to_ = kInitLevel;
	int32_t written_ = -1;
	uint64_t start_ = 0;
	uint64_t period_ = 0;
	bool published_ = false;
	bool bootDimmed_ = false;

	static inline const OSMetaClass *gAppleClass = nullptr;

	static uint64_t now() { return mach_absolute_time(); }

	void writeHw(uint32_t goal) {
		if (gDsiHalt || !published_) return;
		const uint32_t flips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
		const uint32_t floorLvl = (flips > 3u) ? kMinLevel : kBootMinLevel;
		const uint32_t mapped = uiToDbv(goal);
		const uint32_t clamped =
		    mapped > kMaxLevel ? kMaxLevel : (mapped < floorLvl ? floorLvl : mapped);
		if (written_ == static_cast<int32_t>(clamped)) return;
		const int rc = dsiSetBrightness(clamped);
		if (rc == 0) {
			written_ = static_cast<int32_t>(clamped);
			__atomic_store_n(&gLastWr, clamped, __ATOMIC_RELAXED);
		} else if (rc >= 5) {
			written_ = static_cast<int32_t>(clamped);
			gDsiHalt = true;
			IOLog("nuwa-backlight: DSI write halt lvl=%u rc=%d\n", clamped, rc);
		}
	}

	static void fadeStep(OSObject *owner, IOTimerEventSource *sender) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self) return;
		const uint64_t elapsed = now() - self->start_;
		uint32_t next = self->to_;
		if (elapsed < self->period_) {
			next = static_cast<uint32_t>(
			    static_cast<int64_t>(self->from_) +
			    (static_cast<int64_t>(self->to_) - static_cast<int64_t>(self->from_)) *
			        static_cast<int64_t>(elapsed) / static_cast<int64_t>(self->period_));
		}
		if (next != self->level_) {
			self->writeHw(next);
			self->level_ = next;
		}
		if (next != self->to_) {
			sender->setTimeoutMS(kStepMs);
		}
	}

	void beginFade(uint32_t goal, uint32_t ms) {
		fade_->cancelTimeout();
		from_ = level_;
		to_ = goal;
		start_ = now();
		nanoseconds_to_absolutetime(static_cast<uint64_t>(ms) * NSEC_PER_MSEC, &period_);
		fadeStep(this, fade_);
	}

	static void requestFired(OSObject *owner, IOTimerEventSource *) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self) return;
		const uint64_t req = __atomic_exchange_n(&gRequest, 0ULL, __ATOMIC_ACQUIRE);
		if (req >> 63) {
			if (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) > 3u) {
				self->bootDimmed_ = false;
				if (self->bootRestore_) self->bootRestore_->cancelTimeout();
			}
			self->beginFade(static_cast<uint32_t>((req >> 16) & 0xffffu),
			                static_cast<uint32_t>(req & 0xffffu));
		}
	}

	static void bootRestoreFired(OSObject *owner, IOTimerEventSource *sender) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self || !self->bootDimmed_) return;
		if (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) > 3u) {
			self->bootDimmed_ = false;
			if (self->written_ == static_cast<int32_t>(kBootDimLevel)) {
				self->level_ = kBootDimUi;
			}
			const uint32_t target = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
			self->beginFade(target <= kMaxLevel ? target : kInitLevel, 400u);
			return;
		}
		sender->setTimeoutMS(500);
	}

	void publishParams(uint32_t value) {
		OSDictionary *brt = OSDictionary::withCapacity(3);
		OSDictionary *params = OSDictionary::withCapacity(1);
		OSNumber *minN = OSNumber::withNumber(0ULL, 32);
		OSNumber *maxN = OSNumber::withNumber(kMaxLevel, 32);
		OSNumber *curN = OSNumber::withNumber(value, 32);
		if (brt && params && minN && maxN && curN) {
			brt->setObject("min", minN);
			brt->setObject("max", maxN);
			brt->setObject("value", curN);
			params->setObject("brightness", brt);
			setProperty("IODisplayParameters", params);
		}
		OSSafeReleaseNULL(minN);
		OSSafeReleaseNULL(maxN);
		OSSafeReleaseNULL(curN);
		OSSafeReleaseNULL(brt);
		OSSafeReleaseNULL(params);
	}

	static bool impersonate() {
		(void)OSKextLoadKextWithIdentifier("com.apple.driver.AppleARMPlatform");
		const OSSymbol *name = OSSymbol::withCString("AppleARMBacklight");
		gAppleClass = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
		OSSafeReleaseNULL(name);
		return gAppleClass != nullptr;
	}

public:
	static inline NuwaBacklight *gInstance = nullptr;

	bool startBacklight() {
		loop_ = IOWorkLoop::workLoop();
		fade_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::fadeStep);
		request_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::requestFired);
		bootRestore_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::bootRestoreFired);
		if (!loop_ || !fade_ || !request_ || !bootRestore_) return false;
		if (loop_->addEventSource(fade_) != kIOReturnSuccess ||
		    loop_->addEventSource(request_) != kIOReturnSuccess ||
		    loop_->addEventSource(bootRestore_) != kIOReturnSuccess) {
			return false;
		}
		if (impersonate()) {
			setProperty("NativeSandboxGrantProcess", "backboardd");
			setProperty("backlight-control", true);
		}
		unsigned vsyncHz = 0u;
		(void)PE_parse_boot_argn("sheng-vsync", &vsyncHz, sizeof(vsyncHz));
		unsigned hz120 = (vsyncHz >= 120u) ? 1u : 0u;
		(void)PE_parse_boot_argn("nuwa-120hz", &hz120, sizeof(hz120));
		if (hz120) {
			const int rc120 = dsiSwitch120Hz();
			__atomic_store_n(&gHz120Rc, rc120, __ATOMIC_RELAXED);
			IOLog("nuwa-backlight: 120Hz DCS switch rc=%d\n", rc120);
		}
		if (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) <= 3u) {
			const int rcDim = dsiSetBrightness(kBootDimLevel);
			if (rcDim == 0) {
				written_ = static_cast<int32_t>(kBootDimLevel);
				level_ = kBootDimUi;
				from_ = kBootDimUi;
				to_ = kBootDimUi;
				bootDimmed_ = true;
				__atomic_store_n(&gLastWr, kBootDimLevel, __ATOMIC_RELAXED);
			}
			IOLog("nuwa-backlight: pre-UI boot dim lvl=%u rc=%d\n", kBootDimLevel, rcDim);
		}
		published_ = true;
		__atomic_store_n(&gInstance, this, __ATOMIC_RELEASE);
		if (bootDimmed_) {
			bootRestore_->setTimeoutMS(500);
		}
		publishParams(kInitLevel);
		registerService();
		IOLog("nuwa-backlight: started impersonated=%d ctrl=%08x stat=%08x\n",
		      gAppleClass != nullptr, rd(kDsiCtrl), rd(kDsiStatus));
		return true;
	}

	IOReturn setProperties(OSObject *properties) override {
		OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
		if (!dict) return kIOReturnBadArgument;
		OSNumber *brt = OSDynamicCast(OSNumber, dict->getObject("brightness"));
		if (!brt) return kIOReturnSuccess;
		OSNumber *fadePeriod = OSDynamicCast(OSNumber, dict->getObject("FadePeriod"));
		const int32_t requested = static_cast<int32_t>(brt->unsigned32BitValue());
		const uint32_t goal = requested < 0 ? 0u :
		    (static_cast<uint32_t>(requested) > kMaxLevel ? kMaxLevel : static_cast<uint32_t>(requested));
		__atomic_store_n(&gLastReq, goal, __ATOMIC_RELAXED);
		uint64_t ms = fadePeriod ? ((static_cast<uint64_t>(fadePeriod->unsigned32BitValue()) * 1000ULL) >> 16) : 0ULL;
		if (ms > 5000ULL) ms = 5000ULL;
		IOLog("nuwa-backlight: setProperties req=%d goal=%u ms=%llu\n", requested, goal, ms);
		__atomic_store_n(&gRequest, (1ULL << 63) | (static_cast<uint64_t>(goal) << 16) | ms, __ATOMIC_RELEASE);
		request_->setTimeoutUS(1);
		publishParams(goal);
		return kIOReturnSuccess;
	}

	void postForce(uint32_t level) {
		if (level > kMaxLevel) level = kMaxLevel;
		__atomic_store_n(&gLastReq, level, __ATOMIC_RELAXED);
		__atomic_store_n(&gRequest, (1ULL << 63) | (static_cast<uint64_t>(level) << 16), __ATOMIC_RELEASE);
		if (request_) request_->setTimeoutUS(1);
	}
};

NuwaBacklight::MetaClass NuwaBacklight::gMetaClass;
const OSMetaClass *const NuwaBacklight::metaClass = &NuwaBacklight::gMetaClass;
const OSMetaClass *const NuwaBacklight::superClass = &IOService::gMetaClass;
NuwaBacklight::NuwaBacklight(const OSMetaClass *meta) : IOService(meta) {}
NuwaBacklight::~NuwaBacklight() {}
const OSMetaClass *NuwaBacklight::getMetaClass() const {
	return gAppleClass ? gAppleClass : &gMetaClass;
}
OSMetaClassConstructorInit(NuwaBacklight, IOService, )
OSDefineDefaultStructors(NuwaBacklight, IOService)

extern "C" void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc) {
	if (lastReq) *lastReq = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
	if (lastWr)  *lastWr  = __atomic_load_n(&gLastWr, __ATOMIC_RELAXED);
	if (hz120Rc) *hz120Rc = __atomic_load_n(&gHz120Rc, __ATOMIC_RELAXED);
}

extern "C" void nuwa_backlight_force(uint32_t level) {
	if (level > kMaxLevel) level = kMaxLevel;
	if (NuwaBacklight *inst = __atomic_load_n(&NuwaBacklight::gInstance, __ATOMIC_ACQUIRE)) {
		inst->postForce(level);
	}
}

extern "C" void nuwa_backlight_install(void) {
	if (gDsiVa) {
		return;
	}
	uint32_t enabled = 1u;
	(void)PE_parse_boot_argn("nuwa-backlight", &enabled, sizeof(enabled));
	if (enabled == 0u) {
		return;
	}
	IODeviceMemory *mem = IODeviceMemory::withRange(kDsi0Base, kDsi0Size);
	if (!mem) {
		return;
	}
	gDsiMap = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
	mem->release();
	if (!gDsiMap || !gDsiMap->getVirtualAddress() || gDsiMap->getLength() < kDsi0Size) {
		if (gDsiMap) { gDsiMap->release(); gDsiMap = nullptr; }
		return;
	}
	gDsiVa = reinterpret_cast<volatile uint32_t *>(gDsiMap->getVirtualAddress());

	if (!gMetaRegistered) {
		void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
		if (!handle) {
			return;
		}
		nuwa_backlight_static_init();
		if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
			return;
		}
		gMetaRegistered = true;
	}

	NuwaBacklight *bl = OSTypeAlloc(NuwaBacklight);
	if (!bl || !bl->init() || !bl->attach(IOService::getPlatform()) || !bl->startBacklight()) {
		if (bl) bl->release();
		return;
	}
	bl->release();
}
