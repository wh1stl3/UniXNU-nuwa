// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit test for NuwaWifiScanCursor.h (#36 concurrent wifid + locationd).
#include <assert.h>
#include <stdio.h>
#include "NuwaWifiScanCursor.h"
#include "WifiScanPolicy.h"

static void test_concurrent_pid_isolation(void) {
	struct nuwa_scan_cursor_table tbl;
	nuwa_scan_cursor_init(&tbl);

	unsigned slot_w = 99u, slot_l = 99u;
	unsigned *cw = nuwa_scan_cursor_find_or_alloc(&tbl, 44, &slot_w);
	unsigned *cl = nuwa_scan_cursor_find_or_alloc(&tbl, 66, &slot_l);
	assert(cw != 0 && cl != 0 && slot_w != slot_l);
	*cw = 3u;
	*cl = 1u;

	/* Cached scan for wifid (pid 44) must NOT wipe locationd (pid 66). */
	nuwa_scan_cursor_reset_pid(&tbl, 44);
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 44, 0) == 0u);
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 66, 0) == 1u);

	/* Advance locationd and reset unknown PID -> no side effects. */
	*nuwa_scan_cursor_find_or_alloc(&tbl, 66, 0) = 4u;
	nuwa_scan_cursor_reset_pid(&tbl, 999);
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 66, 0) == 4u);

	/* Real on-air scan resets everyone. */
	*nuwa_scan_cursor_find_or_alloc(&tbl, 44, 0) = 2u;
	nuwa_scan_cursor_reset_all(&tbl);
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 44, 0) == 0u);
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 66, 0) == 0u);
}

static void test_lru_eviction(void) {
	struct nuwa_scan_cursor_table tbl;
	nuwa_scan_cursor_init(&tbl);

	for (int pid = 100; pid < 100 + (int)NUWA_WIFI_SCAN_CURSORS; ++pid) {
		unsigned *c = nuwa_scan_cursor_find_or_alloc(&tbl, pid, 0);
		*c = (unsigned)(pid - 99);
	}
	/* Touch PID 100 so PID 101 becomes oldest. */
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 100, 0) == 1u);

	/* Inserting PID 200 evicts PID 101, keeping PID 100 intact. */
	unsigned *c200 = nuwa_scan_cursor_find_or_alloc(&tbl, 200, 0);
	assert(*c200 == 0u);
	*c200 = 77u;

	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 100, 0) == 1u);
	/* PID 101 was evicted and re-allocated at 0. */
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 101, 0) == 0u);
}

static void test_wraparound_safety(void) {
	struct nuwa_scan_cursor_table tbl;
	nuwa_scan_cursor_init(&tbl);
	tbl.clock = 0xfffffffcu;
	for (int pid = 1; pid <= (int)NUWA_WIFI_SCAN_CURSORS + 4; ++pid) {
		unsigned *c = nuwa_scan_cursor_find_or_alloc(&tbl, pid, 0);
		*c = (unsigned)pid;
	}
	assert(*nuwa_scan_cursor_find_or_alloc(&tbl, 20, 0) == 20u);
}

static void test_sparse_wps_rescan(void) {
	/* Sparse cache (<= 4) rescans once link settled and RESCAN_MS elapsed (or first scan). */
	assert(sheng_wifi_sparse_wps_rescan(3u, ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS, 0u, 20000u) == true);
	assert(sheng_wifi_sparse_wps_rescan(3u, ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS - 1u, 0u, 20000u) == false);
	assert(sheng_wifi_sparse_wps_rescan(3u, ShengWifiLinkJoining, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 0u, 20000u) == false);
	assert(sheng_wifi_sparse_wps_rescan(5u, ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 0u, 20000u) == false);
	assert(sheng_wifi_sparse_wps_rescan(3u, ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 5000u, 10000u, 10000u + SHENG_WIFI_RESCAN_MS - 1u) == false);
	assert(sheng_wifi_sparse_wps_rescan(3u, ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 5000u, 10000u, 10000u + SHENG_WIFI_RESCAN_MS) == true);
}

static void test_per_key_cursor_and_wps_periodic(void) {
	struct nuwa_scan_cursor_table tbl;
	nuwa_scan_cursor_init(&tbl);
	unsigned s1 = 99u, s2 = 99u;
	unsigned *c1 = nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x1000ULL, &s1);
	unsigned *c2 = nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x2000ULL, &s2);
	assert(c1 != 0 && c2 != 0 && s1 != s2);
	*c1 = 2u;
	*c2 = 5u;
	assert(*nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x1000ULL, 0) == 2u);
	assert(*nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x2000ULL, 0) == 5u);
	nuwa_scan_cursor_reset_pid(&tbl, 44);
	assert(*nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x1000ULL, 0) == 0u);
	assert(*nuwa_scan_cursor_find_or_alloc_key(&tbl, 44, 0x2000ULL, 0) == 0u);

	assert(sheng_wifi_wps_rescan_due(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS, 0u, 20000u) == true);
	assert(sheng_wifi_wps_rescan_due(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS - 1u, 0u, 20000u) == false);
	assert(sheng_wifi_wps_rescan_due(ShengWifiLinkJoining, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 0u, 20000u) == false);
	assert(sheng_wifi_wps_rescan_due(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 10000u, 10000u + SHENG_WIFI_WPS_RESCAN_MS - 1u) == false);
	assert(sheng_wifi_wps_rescan_due(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 10000u, 10000u + SHENG_WIFI_WPS_RESCAN_MS) == true);
}

int main(void) {
	test_concurrent_pid_isolation();
	test_lru_eviction();
	test_wraparound_safety();
	test_sparse_wps_rescan();
	test_per_key_cursor_and_wps_periodic();
	printf("test_nuwa_wifi_scan_cursor_host: PASS\n");
	return 0;
}
