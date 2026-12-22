/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Asynchronous PMK8550 RTC wall-clock offset persistence for nuwa (/private/var/db/unixnu-rtc-offset).
 * PMK8550 SPMI hardware RTC remains strictly read-only; never writes PMIC hardware registers. */
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <sys/fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/vnode.h>

#include "NuwaRtcOffsetCore.h"

extern "C" {
volatile uint32_t nuwa_rtc_raw = 0;
volatile int32_t nuwa_rtc_status = -1;
extern volatile uint32_t native_data_persist_state __attribute__((weak_import));
void clock_set_calendar_microtime(clock_sec_t secs, clock_usec_t microsecs);
void nuwa_spmi_lock(void) __attribute__((weak_import));
void nuwa_spmi_unlock(void) __attribute__((weak_import));
}

namespace {

constexpr const char *kRtcOffsetPath = "/private/var/db/unixnu-rtc-offset";

// SM8550 SPMI PMIC Arbiter v7 (NuwaBattery.h) — strictly read-only PMK8550 RTC access.
constexpr uint64_t kSpmiCoreBase = 0x0C400000ULL;
constexpr uint64_t kSpmiCoreSize = 0x3000ULL;
constexpr uint32_t kSpmiCoreApidMapBase = 0x2000U;
constexpr uint64_t kSpmiObserverBase = 0x0C440000ULL;
constexpr uint64_t kSpmiObserverSize = 0x80000ULL;
constexpr uint32_t kSpmiEeApss = 0U;
constexpr uint32_t kSpmiEeStride = 0x8000U;
constexpr uint32_t kSpmiApidStride = 0x20U;
constexpr uint32_t kSpmiMaxApids = 1024U;
constexpr uint32_t kSpmiRegCmd = 0x00U;
constexpr uint32_t kSpmiRegStatus = 0x08U;
constexpr uint32_t kSpmiRegRdata0 = 0x18U;
constexpr uint32_t kSpmiStatusDone = (1U << 0);
constexpr uint32_t kSpmiStatusErrorMask = (1U << 1) | (1U << 2) | (1U << 3);
constexpr uint8_t  kSpmiOpExtReadL = 1U;
constexpr uint32_t kSpmiDefaultPollBudget = 256U;
constexpr uint16_t kPmk8550RtcPpid = 0x061U;
constexpr uint16_t kPmk8550RtcReadBase = 0x6148U;
constexpr uint64_t kRtcEpochBase = 1797417488ULL;

inline bool spanContains32(uint64_t span, uint32_t offset) {
	return (offset & 3U) == 0U && static_cast<uint64_t>(offset) <= span - 4ULL;
}

inline uint32_t rawMmioRead32(volatile uint8_t *base, uint32_t offset) {
	volatile uint32_t *reg = reinterpret_cast<volatile uint32_t *>(base + offset);
	const uint32_t value = *reg;
	__asm__ volatile("dmb ld" ::: "memory");
	return value;
}

inline void rawMmioWrite32(volatile uint8_t *base, uint32_t offset, uint32_t value) {
	volatile uint32_t *reg = reinterpret_cast<volatile uint32_t *>(base + offset);
	__asm__ volatile("dmb st" ::: "memory");
	*reg = value;
}

static void samplePmk8550Rtc(void) {
	IODeviceMemory *coreMem = IODeviceMemory::withRange(kSpmiCoreBase, kSpmiCoreSize);
	IODeviceMemory *obsMem = IODeviceMemory::withRange(kSpmiObserverBase, kSpmiObserverSize);
	IOMemoryMap *coreMap = coreMem ? coreMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	IOMemoryMap *obsMap = obsMem ? obsMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (coreMem) coreMem->release();
	if (obsMem) obsMem->release();
	volatile uint8_t *coreVirt = (coreMap && coreMap->getLength() >= kSpmiCoreSize)
	                             ? reinterpret_cast<volatile uint8_t *>(coreMap->getVirtualAddress())
	                             : nullptr;
	volatile uint8_t *obsVirt = (obsMap && obsMap->getLength() >= kSpmiObserverSize)
	                            ? reinterpret_cast<volatile uint8_t *>(obsMap->getVirtualAddress())
	                            : nullptr;
	if (!coreVirt || !obsVirt) {
		if (coreMap) coreMap->release();
		if (obsMap) obsMap->release();
		__atomic_store_n(&nuwa_rtc_status, -1, __ATOMIC_RELEASE);
		return;
	}

	struct SpmiGuard {
		SpmiGuard() { if (&nuwa_spmi_lock) nuwa_spmi_lock(); }
		~SpmiGuard() { if (&nuwa_spmi_unlock) nuwa_spmi_unlock(); }
	} spmiGuard;

	uint16_t rtcApid = 0U;
	bool foundRtc = false;
	for (uint32_t apid = 0U; apid < kSpmiMaxApids; ++apid) {
		const uint32_t off = kSpmiCoreApidMapBase + 4U * apid;
		if (!spanContains32(kSpmiCoreSize, off)) break;
		const uint32_t mapWord = rawMmioRead32(coreVirt, off);
		const uint16_t ppid = static_cast<uint16_t>((mapWord >> 8) & 0xFFFU);
		if (mapWord != 0U && ppid == kPmk8550RtcPpid) {
			rtcApid = static_cast<uint16_t>(apid);
			foundRtc = true;
			break;
		}
	}

	if (!foundRtc) {
		coreMap->release();
		obsMap->release();
		__atomic_store_n(&nuwa_rtc_status, -2, __ATOMIC_RELEASE);
		return;
	}

	auto readRtcByte = [&](uint16_t addr, uint8_t *outB) -> bool {
		const uint64_t chOff64 = static_cast<uint64_t>(kSpmiEeApss) * kSpmiEeStride +
		                         static_cast<uint64_t>(rtcApid) * kSpmiApidStride;
		if (chOff64 + kSpmiRegRdata0 + 4ULL > kSpmiObserverSize) return false;
		const uint32_t chOff = static_cast<uint32_t>(chOff64);
		const uint32_t cmd = (static_cast<uint32_t>(kSpmiOpExtReadL & 0x1FU) << 27) |
		                     (static_cast<uint32_t>(addr & 0xFFU) << 4);
		if (!spanContains32(kSpmiObserverSize, chOff + kSpmiRegCmd)) return false;
		rawMmioWrite32(obsVirt, chOff + kSpmiRegCmd, cmd);
		for (uint32_t attempt = 0U; attempt < kSpmiDefaultPollBudget; ++attempt) {
			const uint32_t st = rawMmioRead32(obsVirt, chOff + kSpmiRegStatus);
			if (st & kSpmiStatusDone) {
				if (st & kSpmiStatusErrorMask) return false;
				const uint32_t rdata = rawMmioRead32(obsVirt, chOff + kSpmiRegRdata0);
				*outB = static_cast<uint8_t>(rdata & 0xFFU);
				return true;
			}
		}
		return false;
	};

	auto readRtcSecs = [&](uint32_t *outSecs) -> bool {
		uint8_t b[4] = {};
		for (uint16_t i = 0U; i < 4U; ++i) {
			if (!readRtcByte(static_cast<uint16_t>(kPmk8550RtcReadBase + i), &b[i])) return false;
		}
		*outSecs = static_cast<uint32_t>(b[0]) |
		           (static_cast<uint32_t>(b[1]) << 8) |
		           (static_cast<uint32_t>(b[2]) << 16) |
		           (static_cast<uint32_t>(b[3]) << 24);
		return true;
	};

	uint32_t s1 = 0U, s2 = 0U;
	bool ok = false;
	for (unsigned tries = 0U; tries < 4U; ++tries) {
		if (readRtcSecs(&s1) && readRtcSecs(&s2) && s1 == s2) {
			ok = true;
			break;
		}
	}

	coreMap->release();
	obsMap->release();

	if (!ok) {
		__atomic_store_n(&nuwa_rtc_status, -3, __ATOMIC_RELEASE);
		return;
	}

	__atomic_store_n(&nuwa_rtc_raw, s1, __ATOMIC_RELEASE);
	if (s1 > 1577836800U) {
		clock_set_calendar_microtime(static_cast<clock_sec_t>(s1), 0);
		__atomic_store_n(&nuwa_rtc_status, 0, __ATOMIC_RELEASE);
	} else if (s1 > 0U) {
		clock_set_calendar_microtime(static_cast<clock_sec_t>(kRtcEpochBase + static_cast<uint64_t>(s1)), 0);
		__atomic_store_n(&nuwa_rtc_status, 2, __ATOMIC_RELEASE);
	} else {
		__atomic_store_n(&nuwa_rtc_status, 1, __ATOMIC_RELEASE);
	}
}

volatile int64_t gRtcOffset = 0;
volatile uint32_t gRtcHasOffset = 0;
volatile uint32_t gRtcRestored = 0;
volatile uint32_t gRtcSaves = 0;
volatile uint32_t gRtcErrs = 0;
volatile uint32_t gRtcStarted = 0;

static bool readOffsetFile(uint8_t out[NUWA_RTC_RECORD_BYTES]) {
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int err = vnode_open(kRtcOffsetPath, FREAD, 0, 0, &vp, ctx);
	if (err != 0 || vp == NULLVP) return false;
	int resid = 0;
	err = vn_rdwr(UIO_READ, vp, reinterpret_cast<caddr_t>(out),
	              static_cast<int>(NUWA_RTC_RECORD_BYTES), 0,
	              UIO_SYSSPACE, IO_NOAUTH, vfs_context_ucred(ctx),
	              &resid, vfs_context_proc(ctx));
	(void)vnode_close(vp, FREAD, ctx);
	return err == 0 && resid == 0;
}

static bool writeOffsetFile(const uint8_t in[NUWA_RTC_RECORD_BYTES]) {
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int err = vnode_open(kRtcOffsetPath, O_CREAT | FWRITE, 0644, 0, &vp, ctx);
	if (err != 0 || vp == NULLVP) return false;
	struct vnode_attr va;
	VATTR_INIT(&va);
	VATTR_SET(&va, va_data_size, NUWA_RTC_RECORD_BYTES);
	(void)vnode_setattr(vp, &va, ctx);
	int resid = 0;
	err = vn_rdwr(UIO_WRITE, vp,
	              reinterpret_cast<caddr_t>(const_cast<uint8_t *>(in)),
	              static_cast<int>(NUWA_RTC_RECORD_BYTES), 0,
	              UIO_SYSSPACE, IO_NOAUTH, vfs_context_ucred(ctx),
	              &resid, vfs_context_proc(ctx));
	if (err == 0 && resid == 0) {
		(void)VNOP_FSYNC(vp, MNT_WAIT, ctx);
	}
	(void)vnode_close(vp, FWRITE, ctx);
	return err == 0 && resid == 0;
}

static void rtcPersistThread(void *, wait_result_t) {
	thread_set_thread_name(current_thread(), "nuwa-rtc-persist");

	samplePmk8550Rtc();

	// Wait for Data volume mount and PMK8550 read-only RTC raw sample
	for (unsigned i = 0; i < 120u; ++i) {
		const bool dataOk = (&native_data_persist_state == nullptr) ||
		                    (__atomic_load_n(&native_data_persist_state, __ATOMIC_RELAXED) == 2u ||
		                     __atomic_load_n(&native_data_persist_state, __ATOMIC_RELAXED) == 3u);
		const bool rtcOk = (__atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) > 0 &&
		                    __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED) > 0u);
		if (dataOk && rtcOk) break;
		IOSleep(500);
	}
	IOSleep(1500);

	// 1. Boot-time restore if valid offset file exists
	uint64_t bootNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &bootNs);
	const uint64_t bootSec = bootNs / 1000000000ULL;
	const uint32_t bootRaw = __atomic_load_n(&nuwa_rtc_raw, __ATOMIC_RELAXED);
	if (__atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) > 0 && bootRaw > 0u) {
		uint8_t rec[NUWA_RTC_RECORD_BYTES];
		int64_t off = 0, wall = 0;
		if (readOffsetFile(rec) && nuwa_rtc_decode_record(rec, bootRaw, &off, &wall)) {
			clock_set_calendar_microtime(static_cast<clock_sec_t>(wall), 0);
			__atomic_store_n(&gRtcOffset, off, __ATOMIC_RELEASE);
			__atomic_store_n(&gRtcHasOffset, 1u, __ATOMIC_RELEASE);
			__atomic_store_n(&gRtcRestored, 1u, __ATOMIC_RELEASE);
		}
	}

	// 2. Runtime monitor: detect wall-clock jumps >= 2s (Settings / NTP / rtc-set) and persist async
	for (;;) {
		IOSleep(2000);
		if (__atomic_load_n(&nuwa_rtc_status, __ATOMIC_RELAXED) <= 0 || bootRaw == 0u) continue;
		uint64_t nowNs = 0;
		absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
		const uint64_t nowSec = nowNs / 1000000000ULL;
		const uint32_t raw = bootRaw + static_cast<uint32_t>(nowSec > bootSec ? (nowSec - bootSec) : 0ULL);
		clock_sec_t curSec = 0;
		clock_usec_t curUsec = 0;
		clock_get_calendar_microtime(&curSec, &curUsec);
		const int64_t curOff = __atomic_load_n(&gRtcOffset, __ATOMIC_RELAXED);
		const bool hasOff = __atomic_load_n(&gRtcHasOffset, __ATOMIC_RELAXED) != 0u;
		int64_t nextOff = 0;
		if (nuwa_rtc_should_save(static_cast<int64_t>(curSec), raw, curOff, hasOff, &nextOff)) {
			uint8_t rec[NUWA_RTC_RECORD_BYTES];
			if (nuwa_rtc_encode_record(rec, raw, nextOff)) {
				if (writeOffsetFile(rec)) {
					__atomic_store_n(&gRtcOffset, nextOff, __ATOMIC_RELEASE);
					__atomic_store_n(&gRtcHasOffset, 1u, __ATOMIC_RELEASE);
					__atomic_fetch_add(&gRtcSaves, 1u, __ATOMIC_RELAXED);
				} else {
					__atomic_fetch_add(&gRtcErrs, 1u, __ATOMIC_RELAXED);
				}
			}
		}
	}
}

} // namespace

extern "C" void nuwa_rtc_persist_start(void) {
	uint32_t exp = 0;
	if (!__atomic_compare_exchange_n(&gRtcStarted, &exp, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return;
	}
	thread_t th = nullptr;
	if (kernel_thread_start(rtcPersistThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	}
}

extern "C" void nuwa_rtc_persist_stats(int64_t *outOff, uint32_t *outRestored,
                                       uint32_t *outSaves, uint32_t *outErrs) {
	if (outOff) *outOff = __atomic_load_n(&gRtcOffset, __ATOMIC_RELAXED);
	if (outRestored) *outRestored = __atomic_load_n(&gRtcRestored, __ATOMIC_RELAXED);
	if (outSaves) *outSaves = __atomic_load_n(&gRtcSaves, __ATOMIC_RELAXED);
	if (outErrs) *outErrs = __atomic_load_n(&gRtcErrs, __ATOMIC_RELAXED);
}
