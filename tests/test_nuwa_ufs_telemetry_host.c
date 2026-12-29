/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/nuwa-ufs/NuwaUfsTelemetryCore.h"
#include "../package/nuwa-ufs/NuwaUfsBenchCore.h"

int main(void) {
    /* 1. UTRIACR (0x4C) encoding & clamping */
    assert(nuwa_ufs_utriacr_encode(0, 4, 1) == 0u);
    assert(nuwa_ufs_utriacr_encode(1, 4, 0) == 0u); /* IATOVAL==0 forbidden */
    uint32_t v = nuwa_ufs_utriacr_encode(1, 4, 1);
    assert(v == 0x81010401u);
    uint32_t clamped = nuwa_ufs_utriacr_encode(1, 99, 500);
    assert(((clamped >> 8) & 0x1fu) == 31u);
    assert((clamped & 0xffu) == 255u);
    assert((clamped & NUWA_UFS_UTRIACR_IAEN) != 0u);
    assert((clamped & NUWA_UFS_UTRIACR_IAPWEN) != 0u);
    assert((clamped & NUWA_UFS_UTRIACR_CTR) != 0u);

    /* 2. Dynamic UTRD DW0 bit-24 (I) gating */
    assert(nuwa_ufs_cmd_immediate_irq(0, 0, 0, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 1, 0, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 1, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 0, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 3, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 4, 4) == 0);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 16, 4) == 0);

    /* 3. DME / WB telemetry formatting & short buffer safety */
    struct nuwa_ufs_link_snap lk = {
        .valid_mask = 0x3fu,
        .tx_lanes = 2u,
        .rx_lanes = 2u,
        .tx_gear = 5u,
        .rx_gear = 5u,
        .hs_series = 2u,
        .pwr_mode = 0x11u,
    };
    uint64_t wb[12] = {0};
    wb[0] = 2u; wb[4] = 1u; wb[5] = 10u; wb[6] = 0x7u; wb[7] = 0x7u; wb[10] = 4096u;
    char buf[256];
    int n = nuwa_ufs_format_ufs2_line(buf, sizeof(buf), &lk, wb, v);
    assert(n > 0 && (size_t)n < sizeof(buf));
    assert(strstr(buf, "tx:HG5x2/rx:HG5x2/hs:B") != NULL);
    assert(strstr(buf, "wb=st:2/en:1/fl:0x7->0x7/life:1/av:10/cur:4096") != NULL);
    assert(strstr(buf, "iacr=0x81010401") != NULL);

    /* Degraded DME values */
    assert(!nuwa_ufs_dme_val_ok(0xffffffffu));
    assert(!nuwa_ufs_dme_val_ok(0xffff0001u));
    assert(nuwa_ufs_dme_val_ok(5u));
    assert(nuwa_ufs_pwr_prefix(1u, 0x44u, 0) == 'H'); /* FASTAUTO TX */
    assert(nuwa_ufs_pwr_prefix(1u, 0x44u, 1) == 'H'); /* FASTAUTO RX */
    assert(nuwa_ufs_pwr_prefix(1u, 0x55u, 0) == 'P'); /* SLOWAUTO TX */
    assert(nuwa_ufs_pwr_prefix(1u, 0x55u, 1) == 'P'); /* SLOWAUTO RX */
    assert(nuwa_ufs_pwr_prefix(1u, 0x00u, 0) == '?');
    char small[16];
    int sn = nuwa_ufs_format_ufs2_line(small, sizeof(small), &lk, wb, v);
    assert(sn == 15 && small[15] == '\0');

    /* 4. Bench core LBA bounds, slot budget & overflow-safe math */
    assert(nuwa_ufs_bench_clamp_qd(0) == 1u);
    assert(nuwa_ufs_bench_clamp_qd(16) == 16u);
    assert(nuwa_ufs_bench_clamp_qd(31) == 24u);
    assert(nuwa_ufs_bench_clamp_qd(64) == 24u);

    uint32_t rng = 0x12345678u;
    uint64_t base = 0x600000ULL;
    uint64_t img_blocks = 20000ULL;
    for (uint32_t i = 0; i < 1000u; ++i) {
        uint64_t lba = 0;
        assert(nuwa_ufs_bench_pick_lba(base, img_blocks, 32u, i, 1, &rng, &lba));
        assert(lba >= base && lba + 32u <= base + NUWA_UFS_BENCH_WINDOW_BLOCKS);
        assert(nuwa_ufs_bench_pick_lba(base, img_blocks, 32u, i, 0, &rng, &lba));
        assert(lba >= base && lba + 32u <= base + NUWA_UFS_BENCH_WINDOW_BLOCKS);
    }
    uint64_t bad = 0;
    assert(!nuwa_ufs_bench_pick_lba(base, 10u, 32u, 0, 0, &rng, &bad));

    assert(nuwa_ufs_bench_mb_s(0, 1000) == 0u);
    assert(nuwa_ufs_bench_mb_s(1048576ULL * 1000ULL, 0) == 0u);
    assert(nuwa_ufs_bench_mb_s(1048576ULL * 500ULL, 1000000ULL) == 500u);
    assert(nuwa_ufs_bench_iops(0, 1000) == 0u);
    assert(nuwa_ufs_bench_iops(50000ULL, 0) == 0u);
    assert(nuwa_ufs_bench_iops(50000ULL, 1000000ULL) == 50000u);

    uint32_t samples[10];
    for (uint32_t i = 0; i < 10; ++i) samples[i] = (10u - i) * 10u;
    assert(nuwa_ufs_bench_p99_us(samples, 10u) == 100u);

    printf("PASS test_nuwa_ufs_telemetry_host\n");
    return 0;
}
