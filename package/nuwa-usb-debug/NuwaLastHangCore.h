// SPDX-License-Identifier: BSD-2-Clause-Patent
// Lock-free DRAM last-hang snapshot (0xA6FE0000, 64 KiB at the tail of Qualcomm
// DBI Dump 0xA6100000..0xA7000000 — NoHob warm-reboot-preserved region, untouched
// by UEFI DisplayDxe, XNU window-outside RAM adoption, and WCN7850 DMA arena).
// Isomorphic with enuma's EnumaLastHangCore.h (commit 33dd7d3): written with
// `dc cvac; dsb sy` to PoC before PSCI SYSTEM_RESET2 / OOB fastboot / panic,
// then copied into an immutable kernel buffer at early boot for `COM3 last-hang`.
#ifndef NUWA_LASTHANG_CORE_H
#define NUWA_LASTHANG_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NUWA_LASTHANG_PHYS      UINT64_C(0xA6FE0000)
#define NUWA_LASTHANG_SIZE      0x10000u
#define NUWA_LASTHANG_MAGIC     UINT32_C(0x474E484E) /* "NHNG" */
#define NUWA_LASTHANG_VERSION   1u
#define NUWA_LASTHANG_KLOG_CAP  16384u

enum nuwa_lasthang_reason {
	NUWA_LH_REASON_NONE            = 0u,
	NUWA_LH_REASON_REBOOT_FASTBOOT = 1u,
	NUWA_LH_REASON_REBOOT          = 2u,
	NUWA_LH_REASON_OOB_FASTBOOT    = 3u,
	NUWA_LH_REASON_WDT_HANG        = 4u,
	NUWA_LH_REASON_PANIC           = 5u,
};

struct nuwa_lasthang_record {
	uint32_t magic;
	uint32_t version;
	uint32_t reason;
	uint32_t crc32;        /* CRC32 over bytes [offsetof(uptime_ns) .. sizeof(record)) */
	uint64_t uptime_ns;
	uint64_t cpu_id;
	uint64_t pc;
	uint64_t lr;
	uint64_t sp;

	/* Direct lockless A740 GPU MMIO snapshot (valid when hw_valid == 1) */
	uint32_t hw_valid;
	uint32_t hw_rbbm;
	uint32_t hw_rptr;
	uint32_t hw_wptr;
	uint32_t hw_ib1_lo;
	uint32_t hw_ib1_hi;
	uint32_t hw_ib1_rem;
	uint32_t hw_ib2_lo;
	uint32_t hw_ib2_hi;
	uint32_t hw_ib2_rem;
	uint32_t hw_cp_flt;
	uint32_t hw_cp_ist;

	/* Atomic driver snapshots: FENCE / DISP / GPU / CPU */
	uint32_t gpu_fence[8];
	uint32_t fps_flips;
	uint32_t fps_dir;
	uint32_t gpu_busy;
	uint32_t gpu_mhz;

	/* Last 16 KiB klog tail (lockless snapshot of msgbufp ring) */
	uint32_t klog_len;
	char     klog[NUWA_LASTHANG_KLOG_CAP];
};

static inline uint32_t
nuwa_lasthang_crc32_bytes(const uint8_t *data, size_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; ++i) {
		crc ^= (uint32_t)data[i];
		for (unsigned b = 0; b < 8u; ++b) {
			crc = (crc & 1u) ? ((crc >> 1u) ^ 0xEDB88320u) : (crc >> 1u);
		}
	}
	return ~crc;
}

static inline uint32_t
nuwa_lasthang_compute_crc(const struct nuwa_lasthang_record *rec)
{
	const size_t off = offsetof(struct nuwa_lasthang_record, uptime_ns);
	const uint8_t *base = (const uint8_t *)rec;
	return nuwa_lasthang_crc32_bytes(base + off, sizeof(*rec) - off);
}

static inline void
nuwa_lasthang_seal(struct nuwa_lasthang_record *rec, uint32_t reason)
{
	if (rec->klog_len > NUWA_LASTHANG_KLOG_CAP)
		rec->klog_len = NUWA_LASTHANG_KLOG_CAP;
	rec->magic = NUWA_LASTHANG_MAGIC;
	rec->version = NUWA_LASTHANG_VERSION;
	rec->reason = reason;
	rec->crc32 = nuwa_lasthang_compute_crc(rec);
}

static inline bool
nuwa_lasthang_verify(const struct nuwa_lasthang_record *rec)
{
	if (!rec) return false;
	if (rec->magic != NUWA_LASTHANG_MAGIC || rec->version != NUWA_LASTHANG_VERSION)
		return false;
	if (rec->klog_len > NUWA_LASTHANG_KLOG_CAP)
		return false;
	return nuwa_lasthang_compute_crc(rec) == rec->crc32;
}

/* Lockless copy of last <= cap non-NUL bytes from a circular klog buffer. */
static inline uint32_t
nuwa_lasthang_copy_klog_tail(const char *ring, uint32_t ring_size, uint32_t bufx,
                             char *dst, uint32_t cap)
{
	if (!ring || ring_size == 0u || !dst || cap == 0u)
		return 0u;
	if (bufx >= ring_size)
		bufx %= ring_size;
	const uint32_t span = (ring_size < cap) ? ring_size : cap;
	const uint32_t start = (bufx + ring_size - span) % ring_size;
	uint32_t out = 0u;
	for (uint32_t i = 0u; i < span && out < cap; ++i) {
		const char ch = ring[(start + i) % ring_size];
		if (ch != '\0')
			dst[out++] = ch;
	}
	return out;
}

static inline void
nuwa_lasthang_flush_poc(const volatile void *addr, size_t len)
{
#if defined(__aarch64__)
	const uintptr_t start = (uintptr_t)addr & ~(uintptr_t)63u;
	const uintptr_t end = ((uintptr_t)addr + len + 63u) & ~(uintptr_t)63u;
	__asm__ volatile("dsb ishst" ::: "memory");
	for (uintptr_t p = start; p < end; p += 64u) {
		__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy\nisb" ::: "memory");
#else
	(void)addr;
	(void)len;
#endif
}

static inline const char *
nuwa_lasthang_reason_str(uint32_t reason)
{
	switch (reason) {
	case NUWA_LH_REASON_REBOOT_FASTBOOT: return "reboot-fastboot";
	case NUWA_LH_REASON_REBOOT:          return "reboot";
	case NUWA_LH_REASON_OOB_FASTBOOT:    return "oob-fastboot";
	case NUWA_LH_REASON_WDT_HANG:        return "wdt-hang";
	case NUWA_LH_REASON_PANIC:           return "panic";
	default:                             return "unknown";
	}
}

#endif
