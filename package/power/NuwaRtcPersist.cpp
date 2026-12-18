/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Asynchronous PMK8550 RTC wall-clock offset persistence for nuwa (/private/var/db/unixnu-rtc-offset).
 * PMK8550 SPMI hardware RTC remains strictly read-only; never writes PMIC hardware registers. */
#include <IOKit/IOLib.h>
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
extern volatile uint32_t nuwa_rtc_raw;
extern volatile int32_t nuwa_rtc_status;
extern volatile uint32_t native_data_persist_state __attribute__((weak_import));
void clock_set_calendar_microtime(clock_sec_t secs, clock_usec_t microsecs);
}

namespace {

constexpr const char *kRtcOffsetPath = "/private/var/db/unixnu-rtc-offset";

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
