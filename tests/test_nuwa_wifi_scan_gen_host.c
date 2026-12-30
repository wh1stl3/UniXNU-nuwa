// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for NuwaWifiScanGen.h (#44 / #52 item 5).
#include <assert.h>
#include <stdio.h>
#include "NuwaWifiScanGen.h"

int main(void) {
    struct nuwa_wifi_scan_gen st = {0};
    uint32_t g1 = 0u, g2 = 0u, hw = 0u;

    /* Normal cached scan completes and posts event */
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g1) == 1);
    assert(st.scanning == 1u && st.cached_pending == 1u && g1 == 1u);
    assert(nuwa_wifi_scan_gen_finish_cached(&st, g1) == 1);
    assert(st.scanning == 0u && st.cached_pending == 0u && st.stale_ignored == 0u);

    /* Cached scan superseded by HW scan: stale cached callback MUST NOT clear scanning/hw_active */
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g1) == 1);
    assert(nuwa_wifi_scan_gen_start_hw(&st, &hw) == 1);
    assert(hw > g1 && st.hw_active == 1u && st.scanning == 1u);
    assert(nuwa_wifi_scan_gen_finish_cached(&st, g1) == 0);
    assert(st.hw_active == 1u && st.scanning == 1u && st.stale_ignored == 1u);
    /* Starting a cached scan while HW scan is active is refused */
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g2) == 0);
    /* Real HW completion clears both */
    assert(nuwa_wifi_scan_gen_finish_hw(&st) == 1);
    assert(st.hw_active == 0u && st.scanning == 0u);

    /* Newer cached scan supersedes older cached scan */
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g1) == 1);
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g2) == 1);
    assert(nuwa_wifi_scan_gen_finish_cached(&st, g1) == 0);
    assert(st.scanning == 1u && st.stale_ignored == 2u);
    assert(nuwa_wifi_scan_gen_finish_cached(&st, g2) == 1);
    assert(st.scanning == 0u);

    /* Power off invalidates pending cached callback */
    assert(nuwa_wifi_scan_gen_start_cached(&st, &g1) == 1);
    nuwa_wifi_scan_gen_power_off(&st);
    assert(nuwa_wifi_scan_gen_finish_cached(&st, g1) == 0);
    assert(st.scanning == 0u && st.stale_ignored == 3u);

    /* HW failure clears flags cleanly */
    assert(nuwa_wifi_scan_gen_start_hw(&st, &hw) == 1);
    nuwa_wifi_scan_gen_hw_failed(&st);
    assert(st.hw_active == 0u && st.scanning == 0u);

    /* Active-traffic background scan throttle check */
    assert(nuwa_wifi_scan_is_data_throttled(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 1, 20000u, 19000u) == 1);
    assert(nuwa_wifi_scan_is_data_throttled(ShengWifiLinkUp, SHENG_WIFI_LINK_SETTLE_MS + 1000u, 1, 20000u, 10000u) == 0);
    assert(nuwa_wifi_scan_is_data_throttled(ShengWifiLinkNone, 0u, 1, 20000u, 19000u) == 0);

    printf("test_nuwa_wifi_scan_gen_host: PASS\n");
    return 0;
}
