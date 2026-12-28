// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C per-(PID, req_key) LRU scan cursor table for WifiNet.cpp (#36 concurrent wifid + locationd).
// Caller holds the protecting lock around all operations.

#ifndef NUWA_WIFI_SCAN_CURSOR_H
#define NUWA_WIFI_SCAN_CURSOR_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_WIFI_SCAN_CURSORS 16u

struct nuwa_scan_cursor_slot {
	int      pid;
	uint64_t req_key;
	unsigned cursor;
	uint32_t stamp;
};

struct nuwa_scan_cursor_table {
	struct nuwa_scan_cursor_slot slots[NUWA_WIFI_SCAN_CURSORS];
	uint32_t clock;
};

static inline void nuwa_scan_cursor_init(struct nuwa_scan_cursor_table *tbl) {
	if (!tbl) return;
	memset(tbl, 0, sizeof(*tbl));
}

static inline void nuwa_scan_cursor_reset_all(struct nuwa_scan_cursor_table *tbl) {
	if (!tbl) return;
	memset(tbl->slots, 0, sizeof(tbl->slots));
}

static inline void nuwa_scan_cursor_reset_pid(struct nuwa_scan_cursor_table *tbl, int pid) {
	if (!tbl || pid == 0) return;
	for (unsigned i = 0u; i < NUWA_WIFI_SCAN_CURSORS; ++i) {
		if (tbl->slots[i].pid == pid) {
			tbl->slots[i].cursor = 0u;
			tbl->slots[i].stamp = ++tbl->clock;
		}
	}
}

static inline unsigned *nuwa_scan_cursor_find_or_alloc_key(struct nuwa_scan_cursor_table *tbl,
                                                           int pid,
                                                           uint64_t req_key,
                                                           unsigned *slot_out) {
	if (!tbl) return 0;
	unsigned oldest_idx = 0u;
	unsigned empty_idx = NUWA_WIFI_SCAN_CURSORS;
	for (unsigned i = 0u; i < NUWA_WIFI_SCAN_CURSORS; ++i) {
		if (pid != 0 && tbl->slots[i].pid == pid && tbl->slots[i].req_key == req_key) {
			tbl->slots[i].stamp = ++tbl->clock;
			if (slot_out) *slot_out = i;
			return &tbl->slots[i].cursor;
		}
		if (tbl->slots[i].pid == 0 && empty_idx == NUWA_WIFI_SCAN_CURSORS) {
			empty_idx = i;
		}
		if ((int32_t)(tbl->slots[i].stamp - tbl->slots[oldest_idx].stamp) < 0) {
			oldest_idx = i;
		}
	}
	const unsigned idx = (empty_idx < NUWA_WIFI_SCAN_CURSORS) ? empty_idx : oldest_idx;
	tbl->slots[idx].pid = pid;
	tbl->slots[idx].req_key = req_key;
	tbl->slots[idx].cursor = 0u;
	tbl->slots[idx].stamp = ++tbl->clock;
	if (slot_out) *slot_out = idx;
	return &tbl->slots[idx].cursor;
}

static inline unsigned *nuwa_scan_cursor_find_or_alloc(struct nuwa_scan_cursor_table *tbl,
                                                       int pid,
                                                       unsigned *slot_out) {
	return nuwa_scan_cursor_find_or_alloc_key(tbl, pid, 0u, slot_out);
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_WIFI_SCAN_CURSOR_H */
