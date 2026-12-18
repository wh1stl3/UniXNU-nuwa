// SPDX-License-Identifier: BSD-2-Clause-Patent
// Kernel IOService "NuwaAudio" + NuwaAudioUserClient bridging iOS mediaserverd/audiomxd
// (NuwaAudio.driver) to NuwaAdsp AudioReach playback/capture rings.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include "NuwaAudioAbi.h"

extern "C" {
IOBufferMemoryDescriptor *nuwa_audio_memory(uint32_t type);
int nuwa_audio_request(uint32_t selector);
int nuwa_haptics_set(uint32_t amp, uint32_t duration_ms) __attribute__((weak_import));
int nuwa_flash_set_pct(uint32_t pct) __attribute__((weak_import));
volatile int32_t nuwa_audio_service_stats[8];
volatile uint64_t nuwa_audio_clock_stats[4];
volatile int32_t nuwa_ahs_notifier_state = 0;
vm_offset_t phystokv(uint64_t pa);
uint64_t pmap_find_pa(void *pmap, uint64_t va);
}

// Patch CoreAudio's 24 MHz host-clock constant in the dyld shared cache to this SoC's 19.2 MHz timer.
static IOReturn nuwaSetHostClock(task_t task, uint64_t address) {
	constexpr uint64_t kApple24MHz = 0x4176E36000000000ULL;  // 24000000.0
	nuwa_audio_clock_stats[1] = address;
	nuwa_audio_clock_stats[2] = 0;
	nuwa_audio_clock_stats[3] = 0;
	nuwa_audio_clock_stats[0] = 1;
	if ((address & 7u) || address < 0x180000000ULL || address >= 0x400000000ULL) {
		return kIOReturnBadArgument;
	}
	IOMemoryDescriptor *memory = IOMemoryDescriptor::withAddressRange(address, 8, kIODirectionOut, task);
	if (!memory) return kIOReturnNoMemory;
	nuwa_audio_clock_stats[0] = 2;
	IOReturn r = memory->prepare();
	if (r != kIOReturnSuccess) {
		memory->release();
		return r;
	}
	uint64_t seen = 0;
	nuwa_audio_clock_stats[0] = 3;
	r = copyin(address, &seen, 8) ? kIOReturnNotReadable : kIOReturnNoResources;
	nuwa_audio_clock_stats[3] = seen;
	const uint64_t pa = (r == kIOReturnNoResources) ? pmap_find_pa(get_task_pmap(task), address) : 0;
	nuwa_audio_clock_stats[2] = pa;
	if (pa) {
		nuwa_audio_clock_stats[0] = 4;
		volatile uint64_t *value = reinterpret_cast<volatile uint64_t *>(phystokv(pa));
		mach_timebase_info_data_t tb;
		clock_timebase_info(&tb);
		const uint64_t hz = (tb.numer != 0u) ? (1000000000ULL * tb.denom / tb.numer) : 19200000ULL;
		const unsigned top = 63u - static_cast<unsigned>(__builtin_clzll(hz));
		const uint64_t bits = (static_cast<uint64_t>(1023u + top) << 52) |
		                      ((hz << (52u - top)) & ((1ULL << 52) - 1ULL));
		r = kIOReturnUnsupported;
		if (*value == seen && (seen == kApple24MHz || seen == bits)) {
			nuwa_audio_clock_stats[0] = 5;
			*value = bits;
			__asm__ volatile("dsb sy" ::: "memory");
			nuwa_audio_clock_stats[0] = 0;
			r = kIOReturnSuccess;
		}
	}
	memory->complete();
	memory->release();
	return r;
}

class NuwaAudio : public IOService {
	OSDeclareDefaultStructors(NuwaAudio)
public:
	bool startAudio() {
		setProperty("NativeSandboxGrantProcess", "audiomxd,mediaserverd,coreaudiod,SpringBoard");
		setProperty("IOUserClientClass", "NuwaAudioUserClient");
		registerService();
		return true;
	}
};
OSDefineMetaClassAndStructors(NuwaAudio, IOService)

class NuwaAudioUserClient : public IOUserClient {
	OSDeclareDefaultStructors(NuwaAudioUserClient)
	task_t owner = nullptr;
public:
	bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
		if (!IOUserClient::initWithTask(task, security, type, properties)) return false;
		owner = task;
		return true;
	}
	bool start(IOService *provider) override {
		if (!OSDynamicCast(NuwaAudio, provider) || !IOUserClient::start(provider)) return false;
		__atomic_fetch_add(&nuwa_audio_service_stats[1], 1, __ATOMIC_RELAXED);
		return true;
	}
	IOReturn clientClose() override {
		(void)nuwa_audio_request(NuwaAudioStopOutput);
		(void)nuwa_audio_request(NuwaAudioStopInput);
		__atomic_fetch_add(&nuwa_audio_service_stats[2], 1, __ATOMIC_RELAXED);
		terminate();
		return kIOReturnSuccess;
	}
	IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
		IOBufferMemoryDescriptor *m = nuwa_audio_memory(type);
		if (!m) return kIOReturnBadArgument;
		*options = 0;
		*memory = m;  // caller consumes retained reference
		__atomic_fetch_add(&nuwa_audio_service_stats[5], 1, __ATOMIC_RELAXED);
		return kIOReturnSuccess;
	}
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
	                        IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override {
		(void)dispatch; (void)target; (void)reference;
		if (selector == NuwaAudioSetHostClock && args->scalarInputCount == 1 && !args->structureInputSize) {
			return nuwaSetHostClock(owner, args->scalarInput[0]);
		}
		if (selector == NuwaAudioSetHaptic && args->scalarInputCount == 2 && !args->structureInputSize) {
			if (&nuwa_haptics_set == nullptr) return kIOReturnUnsupported;
			return nuwa_haptics_set(static_cast<uint32_t>(args->scalarInput[0]),
			                        static_cast<uint32_t>(args->scalarInput[1]))
			           ? kIOReturnNotReady : kIOReturnSuccess;
		}
		if (selector == NuwaAudioSetTorch && args->scalarInputCount == 1 && !args->structureInputSize) {
			if (&nuwa_flash_set_pct == nullptr) return kIOReturnUnsupported;
			return nuwa_flash_set_pct(static_cast<uint32_t>(args->scalarInput[0]))
			           ? kIOReturnNotReady : kIOReturnSuccess;
		}
		if (selector > NuwaAudioStopInput || args->scalarInputCount || args->structureInputSize) {
			return kIOReturnBadArgument;
		}
		__atomic_fetch_add(&nuwa_audio_service_stats[3], 1, __ATOMIC_RELAXED);
		if (nuwa_audio_request(selector) != 0) {
			__atomic_fetch_add(&nuwa_audio_service_stats[4], 1, __ATOMIC_RELAXED);
			return kIOReturnNotReady;
		}
		return kIOReturnSuccess;
	}
};
OSDefineMetaClassAndStructors(NuwaAudioUserClient, IOUserClient)

// Ported from pubglite55/UniXNU-nuwa package/ShengAudioService.cpp (BSD-2-Clause-Patent).
// Publishing AHSFirmwareReadyNotifier allows iOS com.apple.audio.hapticd (AVHapticServer)
// to initialize and route system/UIKit haptics to the Actuator AudioHAL stream.
class AHSFirmwareReadyNotifier : public IOService {
	OSDeclareDefaultStructors(AHSFirmwareReadyNotifier)
public:
	bool startNotifier() {
		registerService();
		return true;
	}
};
OSDefineMetaClassAndStructors(AHSFirmwareReadyNotifier, IOService)

extern "C" void nuwa_audio_service_start(void) {
	NuwaAudio *audio = OSTypeAlloc(NuwaAudio);
	if (!audio || !audio->init() || !audio->attach(IOService::getPlatform())) {
		if (audio) audio->release();
		__atomic_store_n(&nuwa_audio_service_stats[0], -1, __ATOMIC_RELEASE);
		return;
	}
	if (!audio->start(IOService::getPlatform()) || !audio->startAudio()) {
		__atomic_store_n(&nuwa_audio_service_stats[0], -2, __ATOMIC_RELEASE);
		audio->detach(IOService::getPlatform());
		audio->release();
		return;
	}
	__atomic_store_n(&nuwa_audio_service_stats[0], 1, __ATOMIC_RELEASE);
	audio->release();  // platform attachment holds reference

	AHSFirmwareReadyNotifier *ahs = OSTypeAlloc(AHSFirmwareReadyNotifier);
	if (!ahs || !ahs->init() || !ahs->attach(IOService::getPlatform())) {
		if (ahs) ahs->release();
		__atomic_store_n(&nuwa_ahs_notifier_state, -1, __ATOMIC_RELEASE);
		return;
	}
	if (!ahs->start(IOService::getPlatform()) || !ahs->startNotifier()) {
		__atomic_store_n(&nuwa_ahs_notifier_state, -2, __ATOMIC_RELEASE);
		ahs->detach(IOService::getPlatform());
		ahs->release();
		return;
	}
	__atomic_store_n(&nuwa_ahs_notifier_state, 1, __ATOMIC_RELEASE);
	ahs->release();
	IOLog("[nuwa-haptics] AHSFirmwareReadyNotifier published\n");
}
