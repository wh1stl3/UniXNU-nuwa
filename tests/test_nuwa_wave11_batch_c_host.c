// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "NuwaFtm5HwSpiPolicy.h"

static void test_clock_clamp(void) {
    assert(nuwa_ftm5_hwspi_clamp_hz(0u) == NUWA_FTM5_HWSPI_DEFAULT_HZ);
    assert(nuwa_ftm5_hwspi_clamp_hz(500000u) == NUWA_FTM5_HWSPI_MIN_HZ);
    assert(nuwa_ftm5_hwspi_clamp_hz(1000000u) == 1000000u);
    assert(nuwa_ftm5_hwspi_clamp_hz(4800000u) == 4800000u);
    assert(nuwa_ftm5_hwspi_clamp_hz(10000000u) == 10000000u);
    assert(nuwa_ftm5_hwspi_clamp_hz(19200000u) == NUWA_FTM5_HWSPI_MAX_HZ);
}

static void test_plan_xfer(void) {
    size_t total = 0, dummy_off = 0, rx_off = 0;

    /* hwregRead: 5 tx + 1 dummy + 2 rx = 8 */
    assert(nuwa_ftm5_hwspi_plan_xfer(5u, 2u, 1, &total, &dummy_off, &rx_off) == 0);
    assert(total == 8u && dummy_off == 5u && rx_off == 6u);

    /* single FIFO event read: 1 tx + 1 dummy + 8 rx = 10 */
    assert(nuwa_ftm5_hwspi_plan_xfer(1u, 8u, 1, &total, &dummy_off, &rx_off) == 0);
    assert(total == 10u && dummy_off == 1u && rx_off == 2u);

    /* max FIFO multi-event read: 1 tx + 1 dummy + 248 rx = 250 */
    assert(nuwa_ftm5_hwspi_plan_xfer(1u, 248u, 1, &total, &dummy_off, &rx_off) == 0);
    assert(total == 250u && dummy_off == 1u && rx_off == 2u);

    /* write-only without dummy */
    assert(nuwa_ftm5_hwspi_plan_xfer(6u, 0u, 0, &total, &dummy_off, &rx_off) == 0);
    assert(total == 6u && rx_off == 6u);

    /* exact boundary 512 ok, 513 rejected */
    assert(nuwa_ftm5_hwspi_plan_xfer(1u, 510u, 1, &total, &dummy_off, &rx_off) == 0);
    assert(total == 512u);
    assert(nuwa_ftm5_hwspi_plan_xfer(1u, 511u, 1, &total, &dummy_off, &rx_off) == -1);
    assert(nuwa_ftm5_hwspi_plan_xfer(0u, 0u, 0, &total, &dummy_off, &rx_off) == -1);
    assert(nuwa_ftm5_hwspi_plan_xfer(SIZE_MAX, 1u, 0, &total, &dummy_off, &rx_off) == -1);
    assert(nuwa_ftm5_hwspi_plan_xfer(1u, SIZE_MAX, 1, &total, &dummy_off, &rx_off) == -1);
}

static void test_pack_unpack(void) {
    uint8_t tx_in[5] = {0xfbu, 0x20u, 0x00u, 0x00u, 0x00u};
    uint8_t tx_buf[16];
    memset(tx_buf, 0xaau, sizeof(tx_buf));
    assert(nuwa_ftm5_hwspi_pack_tx(tx_buf, sizeof(tx_buf), tx_in, 5u, 8u) == 0);
    assert(memcmp(tx_buf, tx_in, 5u) == 0);
    assert(tx_buf[5] == 0u && tx_buf[6] == 0u && tx_buf[7] == 0u);
    assert(tx_buf[8] == 0xaau);

    uint8_t rx_raw[10] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x99, 0x36, 0x52, 0x00, 0x00};
    uint8_t dummy = 0u;
    uint8_t rx_out[2] = {0u, 0u};
    assert(nuwa_ftm5_hwspi_unpack_rx(rx_raw, 5u, 1, &dummy, rx_out, 2u) == 0);
    assert(dummy == 0x99u && rx_out[0] == 0x36u && rx_out[1] == 0x52u);

    /* dummy_out == NULL allowed */
    uint8_t rx_out2[2] = {0u, 0u};
    assert(nuwa_ftm5_hwspi_unpack_rx(rx_raw, 5u, 1, NULL, rx_out2, 2u) == 0);
    assert(rx_out2[0] == 0x36u && rx_out2[1] == 0x52u);

    /* no dummy */
    uint8_t rx_nodummy[3] = {0u, 0u, 0u};
    assert(nuwa_ftm5_hwspi_unpack_rx(rx_raw, 5u, 0, NULL, rx_nodummy, 3u) == 0);
    assert(rx_nodummy[0] == 0x99u && rx_nodummy[1] == 0x36u && rx_nodummy[2] == 0x52u);

    /* invalid bounds */
    assert(nuwa_ftm5_hwspi_pack_tx(tx_buf, 4u, tx_in, 5u, 5u) == -1);
    assert(nuwa_ftm5_hwspi_unpack_rx(rx_raw, 5u, 1, NULL, NULL, 2u) == -1);
}

static void test_guard_fallback(void) {
    struct nuwa_ftm5_hwspi_guard g;
    nuwa_ftm5_hwspi_guard_init(&g, 1);
    assert(g.active == 1u && g.fell_back == 0u);

    /* 2 errors followed by success must reset consec_errs */
    assert(nuwa_ftm5_hwspi_guard_record(&g, -110) == 0);
    assert(nuwa_ftm5_hwspi_guard_record(&g, -5) == 0);
    assert(g.consec_errs == 2u && g.active == 1u);
    assert(nuwa_ftm5_hwspi_guard_record(&g, 0) == 0);
    assert(g.consec_errs == 0u && g.ok_xfers == 1u && g.err_xfers == 2u);

    /* 3 consecutive errors trip SW-SPI fallback */
    assert(nuwa_ftm5_hwspi_guard_record(&g, -110) == 0);
    assert(nuwa_ftm5_hwspi_guard_record(&g, -110) == 0);
    assert(nuwa_ftm5_hwspi_guard_record(&g, -110) == 1);
    assert(g.active == 0u && g.fell_back == 1u && g.err_xfers == 5u);

    /* Further calls after fallback are no-ops */
    assert(nuwa_ftm5_hwspi_guard_record(&g, -110) == 0);
    assert(g.err_xfers == 5u);
}

static void test_mode_select(void) {
    assert(nuwa_ftm5_hwspi_select_mode(1, 0, 1) == NUWA_FTM5_SPI_SW);
    assert(nuwa_ftm5_hwspi_select_mode(0, 0, 0) == NUWA_FTM5_SPI_HW_FIFO);
    assert(nuwa_ftm5_hwspi_select_mode(0, 1, 1) == NUWA_FTM5_SPI_HW_DMA);
    assert(nuwa_ftm5_hwspi_select_mode(0, 1, 0) == NUWA_FTM5_SPI_SW);
}

static void test_preheat_alignment(void) {
    assert(nuwa_preheat_clamp_bytes(0u, 16384u) == 0u);
    assert(nuwa_preheat_clamp_bytes(8192u, 16384u) == 16384u);
    assert(nuwa_preheat_clamp_bytes(32768u, 16384u) == 32768u);
    assert(nuwa_preheat_clamp_bytes(65536u, 16384u) == 65536u);
    assert(nuwa_preheat_clamp_bytes(131072u, 16384u) == 131072u);
    assert(nuwa_preheat_clamp_bytes(70000u, 16384u) == 65536u);
    assert(nuwa_preheat_clamp_bytes(524288u, 16384u) == 262144u);
}

int main(void) {
    test_clock_clamp();
    test_plan_xfer();
    test_pack_unpack();
    test_guard_fallback();
    test_mode_select();
    test_preheat_alignment();
    printf("test_nuwa_wave11_batch_c_host: PASS\n");
    return 0;
}
