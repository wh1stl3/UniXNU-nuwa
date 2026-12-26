/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Pure C11 core for nuwa COM3 autotest infrastructure:
 * - Zero-overhead atomic-gated lock-free NuwaFrameTrace ring (Perfetto JSON source)
 * - Strict read-only VFS path whitelist (no traversal / no write)
 * - Synthetic HID coordinate clamping & 1440x3200 -> 0..32767 scaling
 * - NUWABIN1 binary framing header & IEEE CRC32
 */
#ifndef NUWA_AUTOTEST_CORE_H
#define NUWA_AUTOTEST_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Screen & HID constants ---- */
#define NUWA_SCREEN_W       1440u
#define NUWA_SCREEN_H       3200u
#define NUWA_HID_MAX        32767u

/* ---- Binary frame protocol (NUWABIN1) ---- */
#define NUWA_BIN_MAGIC      "NUWABIN1"
#define NUWA_BIN_TYPE_SNAP  1u  /* payload: raw RGB24 (width * height * 3) */
#define NUWA_BIN_TYPE_TRACE 2u  /* payload: array of struct nuwa_trace_entry */

struct nuwa_bin_hdr {
	char     magic[8];
	uint32_t type;
	uint32_t width;       /* snap: width; trace: tick_numer */
	uint32_t height;      /* snap: height; trace: tick_denom */
	uint32_t payload_len;
	uint32_t crc32;
};

/* ---- Zero-overhead lock-free NuwaFrameTrace ---- */
#define NUWA_TRACE_CAP      4096u  /* power of 2; 4096 * 24 B = 96 KiB BSS */

enum nuwa_trace_cat {
	NUWA_TR_TOUCH = 1u,
	NUWA_TR_CPU   = 2u,
	NUWA_TR_GPU   = 3u,
	NUWA_TR_DPU   = 4u,
	NUWA_TR_UFS   = 5u,
	NUWA_TR_CRASH = 6u,
};

struct nuwa_trace_entry {
	uint64_t ts_ticks;
	uint16_t cat;
	uint16_t op;
	uint32_t arg0;
	uint64_t arg1;
};

extern volatile uint32_t nuwa_trace_active;

void nuwa_trace_start(void);
void nuwa_trace_stop(void);
void nuwa_trace_emit_ts(uint64_t ts_ticks, uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1);
uint32_t nuwa_trace_count(void);
uint32_t nuwa_trace_copy_out(struct nuwa_trace_entry *dst, uint32_t max_entries);
void nuwa_trace_event_export(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1);

/* Hot-path inline gate: single relaxed load, predicted not-taken when disabled. */
#if defined(NUWA_HOST_TEST)
static inline void nuwa_trace_event(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) {
	if (__builtin_expect(__atomic_load_n(&nuwa_trace_active, __ATOMIC_RELAXED) != 0u, 0)) {
		nuwa_trace_emit_ts(0ULL, cat, op, arg0, arg1);
	}
}
#else
extern uint64_t mach_absolute_time(void);
static inline void nuwa_trace_event(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) {
	if (__builtin_expect(__atomic_load_n(&nuwa_trace_active, __ATOMIC_RELAXED) != 0u, 0)) {
		nuwa_trace_emit_ts(mach_absolute_time(), cat, op, arg0, arg1);
	}
}
#endif

/* ---- Read-only VFS path whitelist ---- */
bool nuwa_vfs_path_allowed(const char *path);

/* ---- Synthetic HID coordinate clamping & scaling ---- */
void nuwa_hid_clamp_scale(int32_t px, int32_t py, uint16_t *out_hx, uint16_t *out_hy);

/* ---- IEEE 802.3 CRC32 (incremental) ---- */
uint32_t nuwa_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t nuwa_crc32_finish(uint32_t crc);

#ifdef __cplusplus
}
#endif

#endif /* NUWA_AUTOTEST_CORE_H */
