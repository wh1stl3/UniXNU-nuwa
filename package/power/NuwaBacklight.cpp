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
void nuwa_backlight_static_init(void) __asm__("__GLOBAL__sub_I_NuwaBacklight.cpp");
void nuwa_backlight_install(void);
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
constexpr uint32_t kMinLevel = 8u;      // floor to avoid blacking out panel before sleep/wake
constexpr uint32_t kInitLevel = 1535u;  // 75% initial level
constexpr uint32_t kStepMs = 16u;

IOMemoryMap *gDsiMap = nullptr;
volatile uint32_t *gDsiVa = nullptr;
volatile uint64_t gRequest = 0;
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

static int dsiSend(uint32_t header, uint32_t payload, unsigned words) {
	if (!gDsiVa) return 7;
	if ((rd(kDsiCtrl) & 5u) != 5u) return 1;      // controller enabled + command mode
	if (rd(kDsiStatus) & 2u) return 2;            // command DMA busy
	if (rd(kDsiTpgCtrl)) return 3;                // TPG FIFO busy
	if (rd(kDsiIntCtrl) & kDsiIntError) return 4; // pending DSI error

	const uint32_t dma = rd(kDsiDmaCtrl);
	const uint32_t schedule = rd(kDsiDmaSchedule);
	const uint32_t length = rd(kDsiDmaLen);

	wr(kDsiIntCtrl, (rd(kDsiIntCtrl) & ~kDsiIntStatusBits) | kDsiIntDmaDone);
	wr(kDsiTpgCtrl, 0x30006u);
	wr(kDsiTpgFifo, header);
	wr(kDsiTpgFifo, words == 2u ? payload : 0u);
	wr(kDsiDmaCtrl, (dma & 0x2bffffffu) | 0x10000000u);
	wr(kDsiDmaSchedule, schedule & ~2u);
	wr(kDsiDmaLen, words * 4u);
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

// DCS 0x51 (set_display_brightness), 12-bit big-endian (qcom,mdss-dsi-bl-inverted-dbv)
static int dsiSetBrightness(uint32_t level) {
	const uint32_t payload =
	    0xff000051u | ((level & 0xffu) << 16) | (((level >> 8) & 0xffu) << 8);
	return dsiSend(0xc0390003u, payload, 2u);
}

}  // namespace

class NuwaBacklight : public IOService {
	OSDeclareDefaultStructors(NuwaBacklight)

	IOWorkLoop *loop_ = nullptr;
	IOTimerEventSource *fade_ = nullptr;
	IOTimerEventSource *request_ = nullptr;
	uint32_t level_ = kInitLevel;
	uint32_t from_ = kInitLevel;
	uint32_t to_ = kInitLevel;
	int32_t written_ = -1;
	uint64_t start_ = 0;
	uint64_t period_ = 0;
	bool published_ = false;

	static inline const OSMetaClass *gAppleClass = nullptr;

	static uint64_t now() { return mach_absolute_time(); }

	void writeHw(uint32_t goal) {
		if (gDsiHalt || !published_) return;
		const uint32_t clamped =
		    goal > kMaxLevel ? kMaxLevel : (goal < kMinLevel ? kMinLevel : goal);
		if (written_ == static_cast<int32_t>(clamped)) return;
		const int rc = dsiSetBrightness(clamped);
		if (rc == 0) {
			written_ = static_cast<int32_t>(clamped);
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
			self->beginFade(static_cast<uint32_t>((req >> 16) & 0xffffu),
			                static_cast<uint32_t>(req & 0xffffu));
		}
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
	bool startBacklight() {
		loop_ = IOWorkLoop::workLoop();
		fade_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::fadeStep);
		request_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::requestFired);
		if (!loop_ || !fade_ || !request_) return false;
		if (loop_->addEventSource(fade_) != kIOReturnSuccess ||
		    loop_->addEventSource(request_) != kIOReturnSuccess) {
			return false;
		}
		if (impersonate()) {
			setProperty("NativeSandboxGrantProcess", "backboardd");
			setProperty("backlight-control", true);
		}
		published_ = true;
		publishParams(level_);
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
		uint64_t ms = fadePeriod ? ((static_cast<uint64_t>(fadePeriod->unsigned32BitValue()) * 1000ULL) >> 16) : 0ULL;
		if (ms > 5000ULL) ms = 5000ULL;
		__atomic_store_n(&gRequest, (1ULL << 63) | (static_cast<uint64_t>(goal) << 16) | ms, __ATOMIC_RELEASE);
		request_->setTimeoutUS(1);
		publishParams(goal);
		return kIOReturnSuccess;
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

extern "C" void nuwa_backlight_install(void) {
	if (gDsiVa) {
		return;
	}
	uint32_t enabled = 0;
	if (!PE_parse_boot_argn("nuwa-backlight", &enabled, sizeof(enabled)) || enabled == 0) {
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
