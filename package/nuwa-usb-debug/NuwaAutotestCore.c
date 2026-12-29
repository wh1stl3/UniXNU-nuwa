/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "NuwaAutotestCore.h"
#include <string.h>

volatile uint32_t nuwa_trace_active = 0u;

static struct nuwa_trace_entry g_trace_ring[NUWA_TRACE_CAP];
static volatile uint32_t g_trace_write_idx = 0u;

void nuwa_trace_start(void) {
	__atomic_store_n(&nuwa_trace_active, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&g_trace_write_idx, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&nuwa_trace_active, 1u, __ATOMIC_RELEASE);
}

void nuwa_trace_stop(void) {
	__atomic_store_n(&nuwa_trace_active, 0u, __ATOMIC_RELEASE);
}

void nuwa_trace_emit_ts(uint64_t ts_ticks, uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) {
	if (__atomic_load_n(&nuwa_trace_active, __ATOMIC_RELAXED) == 0u) {
		return;
	}
	const uint32_t seq = __atomic_fetch_add(&g_trace_write_idx, 1u, __ATOMIC_RELAXED);
	struct nuwa_trace_entry *e = &g_trace_ring[seq & (NUWA_TRACE_CAP - 1u)];
	e->ts_ticks = ts_ticks;
	e->cat = cat;
	e->op = op;
	e->arg0 = arg0;
	e->arg1 = arg1;
}

uint32_t nuwa_trace_count(void) {
	const uint32_t total = __atomic_load_n(&g_trace_write_idx, __ATOMIC_ACQUIRE);
	return (total < NUWA_TRACE_CAP) ? total : NUWA_TRACE_CAP;
}

uint32_t nuwa_trace_copy_out(struct nuwa_trace_entry *dst, uint32_t max_entries) {
	if (!dst || max_entries == 0u) {
		return 0u;
	}
	const uint32_t total = __atomic_load_n(&g_trace_write_idx, __ATOMIC_ACQUIRE);
	const uint32_t avail = (total < NUWA_TRACE_CAP) ? total : NUWA_TRACE_CAP;
	const uint32_t n = (avail < max_entries) ? avail : max_entries;
	const uint32_t start = (total > avail) ? (total - avail) : 0u;
	for (uint32_t i = 0u; i < n; ++i) {
		dst[i] = g_trace_ring[(start + i) & (NUWA_TRACE_CAP - 1u)];
	}
	return n;
}

void nuwa_trace_event_export(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) {
	nuwa_trace_event(cat, op, arg0, arg1);
}

bool nuwa_vfs_path_allowed(const char *path) {
	if (!path || path[0] != '/') {
		return false;
	}
	size_t len = 0u;
	while (path[len] != '\0') {
		const unsigned char c = (unsigned char)path[len];
		if (c < 0x20u || c == 0x7Fu || c == '\\') {
			return false;
		}
		if (++len >= 256u) {
			return false;
		}
	}
	/* Reject any ".." path component anywhere in the path. */
	for (size_t i = 0u; i < len; ++i) {
		if (path[i] == '.' && i + 1u < len && path[i + 1u] == '.') {
			const bool prev_slash = (i == 0u || path[i - 1u] == '/');
			const bool next_end_or_slash = (i + 2u == len || path[i + 2u] == '/');
			if (prev_slash && next_end_or_slash) {
				return false;
			}
		}
	}
	static const char *const kAllowed[] = {
		"/private/var/log",
		"/private/var/tmp/nuwa_appleid_diag.log",
		"/private/var/hakios_sapd",
		"/private/var/anisetted.log",
		"/private/var/mobile/Library/Logs",
		"/Library/Logs",
		"/private/var/db/diagnostics",
		"/Applications",
		"/private/var/staged_system_apps",
		"/private/var/installd/Library/MobileInstallation",
		"/private/var/mobile/Library/MobileInstallation",
		"/private/var/mobile/Library/SpringBoard",
		"/private/var/db/lsd",
		"/private/var/db/locationd",
		"/private/var/root/Library/Caches/locationd",
		"/private/var/mobile/Library/Preferences/com.apple.locationd.plist",
		"/private/var/mobile/Media/DCIM",
		"/private/var/mobile/Containers/Data/InternalDaemon",
		"/private/var/containers/Data/InternalDaemon",
		"/private/var/containers/Data/System",
		"/private/var/containers/Shared/SystemGroup",
		"/private/var/mobile/Library/Caches",
		"/private/var/mobile/Library/ApplePushService",
		"/private/var/preferences",
		"/private/var/Keychains",
	};
	for (size_t i = 0u; i < sizeof(kAllowed) / sizeof(kAllowed[0]); ++i) {
		const size_t plen = strlen(kAllowed[i]);
		if (len >= plen && memcmp(path, kAllowed[i], plen) == 0) {
			if (len == plen || path[plen] == '/') {
				return true;
			}
		}
	}
	return false;
}

void nuwa_hid_clamp_scale(int32_t px, int32_t py, uint16_t *out_hx, uint16_t *out_hy) {
	if (px < 0) px = 0;
	if (px >= (int32_t)NUWA_SCREEN_W) px = (int32_t)(NUWA_SCREEN_W - 1u);
	if (py < 0) py = 0;
	if (py >= (int32_t)NUWA_SCREEN_H) py = (int32_t)(NUWA_SCREEN_H - 1u);
	const uint16_t hx = (uint16_t)(((uint64_t)(uint32_t)px * NUWA_HID_MAX) / (NUWA_SCREEN_W - 1u));
	const uint16_t hy = (uint16_t)(((uint64_t)(uint32_t)py * NUWA_HID_MAX) / (NUWA_SCREEN_H - 1u));
	if (out_hx) *out_hx = hx;
	if (out_hy) *out_hy = hy;
}

uint32_t nuwa_crc32_update(uint32_t crc, const void *data, size_t len) {
	const uint8_t *p = (const uint8_t *)data;
	for (size_t i = 0u; i < len; ++i) {
		crc ^= (uint32_t)p[i];
		for (unsigned b = 0u; b < 8u; ++b) {
			const uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
			crc = (crc >> 1) ^ (0xEDB88320u & mask);
		}
	}
	return crc;
}

uint32_t nuwa_crc32_finish(uint32_t crc) {
	return crc ^ 0xFFFFFFFFu;
}
