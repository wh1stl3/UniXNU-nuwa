// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 helpers for ST FTM5 hardware QUP1_SE4 GENI SPI transport and fallback guard.
// Zero IOKit/kernel headers; host-tested by tests/test_nuwa_wave11_batch_c_host.c.
#ifndef NUWA_FTM5_HWSPI_POLICY_H
#define NUWA_FTM5_HWSPI_POLICY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_FTM5_HWSPI_DEFAULT_HZ 8000000u
#define NUWA_FTM5_HWSPI_MIN_HZ 1000000u
#define NUWA_FTM5_HWSPI_MAX_HZ 10000000u
#define NUWA_FTM5_HWSPI_MAX_XFER 512u
#define NUWA_FTM5_HWSPI_ERR_FALLBACK 3u

enum nuwa_ftm5_spi_mode {
    NUWA_FTM5_SPI_SW = 0,
    NUWA_FTM5_SPI_HW_FIFO = 1,
    NUWA_FTM5_SPI_HW_DMA = 2,
};

struct nuwa_ftm5_hwspi_guard {
    uint32_t ok_xfers;
    uint32_t err_xfers;
    uint32_t consec_errs;
    uint8_t active;
    uint8_t fell_back;
};

static inline uint32_t nuwa_ftm5_hwspi_clamp_hz(uint32_t req_hz) {
    if (req_hz == 0u) return NUWA_FTM5_HWSPI_DEFAULT_HZ;
    if (req_hz < NUWA_FTM5_HWSPI_MIN_HZ) return NUWA_FTM5_HWSPI_MIN_HZ;
    if (req_hz > NUWA_FTM5_HWSPI_MAX_HZ) return NUWA_FTM5_HWSPI_MAX_HZ;
    return req_hz;
}

static inline int nuwa_ftm5_hwspi_plan_xfer(size_t nt, size_t nr, int has_dummy,
                                            size_t *total_out, size_t *dummy_off_out,
                                            size_t *rx_off_out) {
    const size_t dummy_bytes = has_dummy ? 1u : 0u;
    if (nt > NUWA_FTM5_HWSPI_MAX_XFER || nr > NUWA_FTM5_HWSPI_MAX_XFER) return -1;
    if (dummy_bytes > NUWA_FTM5_HWSPI_MAX_XFER - nt) return -1;
    const size_t rx_off = nt + dummy_bytes;
    if (nr > NUWA_FTM5_HWSPI_MAX_XFER - rx_off) return -1;
    const size_t total = rx_off + nr;
    if (total == 0u) return -1;
    if (total_out) *total_out = total;
    if (dummy_off_out) *dummy_off_out = nt;
    if (rx_off_out) *rx_off_out = rx_off;
    return 0;
}

static inline int nuwa_ftm5_hwspi_pack_tx(uint8_t *buf, size_t buf_cap,
                                          const uint8_t *tx, size_t nt, size_t total) {
    if (!buf || total == 0u || total > buf_cap || nt > total) return -1;
    if (nt > 0u && !tx) return -1;
    if (nt > 0u) memcpy(buf, tx, nt);
    if (total > nt) memset(buf + nt, 0, total - nt);
    return 0;
}

static inline int nuwa_ftm5_hwspi_unpack_rx(const uint8_t *rx_buf, size_t nt, int has_dummy,
                                            uint8_t *dummy_out, uint8_t *rx_out, size_t nr) {
    if (!rx_buf) return -1;
    size_t total = 0u, dummy_off = 0u, rx_off = 0u;
    if (nuwa_ftm5_hwspi_plan_xfer(nt, nr, has_dummy, &total, &dummy_off, &rx_off) != 0) return -1;
    if (has_dummy && dummy_out) *dummy_out = rx_buf[dummy_off];
    if (nr > 0u) {
        if (!rx_out) return -1;
        memcpy(rx_out, rx_buf + rx_off, nr);
    }
    return 0;
}

static inline void nuwa_ftm5_hwspi_guard_init(struct nuwa_ftm5_hwspi_guard *g, int hw_ready) {
    if (!g) return;
    g->ok_xfers = 0u;
    g->err_xfers = 0u;
    g->consec_errs = 0u;
    g->active = hw_ready ? 1u : 0u;
    g->fell_back = 0u;
}

/* Records a transfer result (0 = success, non-zero = error).
 * Returns 1 when consecutive errors reach threshold and SW-SPI fallback should engage. */
static inline int nuwa_ftm5_hwspi_guard_record(struct nuwa_ftm5_hwspi_guard *g, int rc) {
    if (!g || !g->active) return 0;
    if (rc == 0) {
        g->ok_xfers++;
        g->consec_errs = 0u;
        return 0;
    }
    g->err_xfers++;
    g->consec_errs++;
    if (g->consec_errs >= NUWA_FTM5_HWSPI_ERR_FALLBACK) {
        g->active = 0u;
        g->fell_back = 1u;
        return 1;
    }
    return 0;
}

static inline int nuwa_ftm5_hwspi_select_mode(int force_swspi, int fifo_disabled, int dma_ready) {
    if (force_swspi) return NUWA_FTM5_SPI_SW;
    if (!fifo_disabled) return NUWA_FTM5_SPI_HW_FIFO;
    if (dma_ready) return NUWA_FTM5_SPI_HW_DMA;
    return NUWA_FTM5_SPI_SW;
}

/* Pure helper matching nuwa-vm-preheat-64k.patch 16 KiB / 4 KiB page-granularity bounds. */
static inline uint32_t nuwa_preheat_clamp_bytes(uint32_t req_bytes, uint32_t page_bytes) {
    if (page_bytes == 0u) return 0u;
    if (req_bytes == 0u) return 0u;
    const uint32_t min_bytes = page_bytes;
    const uint32_t max_bytes = 256u * 1024u;
    uint32_t v = req_bytes;
    if (v < min_bytes) v = min_bytes;
    if (v > max_bytes) v = max_bytes;
    return (v / page_bytes) * page_bytes;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_FTM5_HWSPI_POLICY_H */
