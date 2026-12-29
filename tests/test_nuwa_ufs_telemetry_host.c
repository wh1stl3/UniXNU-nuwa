/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/nuwa-ufs/NuwaUfsTelemetryCore.h"
#include "../package/nuwa-ufs/NuwaUfsBenchCore.h"

static void test_sliding_window_ooo_fixes_qd16_inversion(void) {
    /* Non-contiguous hardware entries (simulating interleaved background slots) */
    const uint32_t hw_entries[16] = {
        2u, 4u, 5u, 7u, 9u, 11u, 12u, 14u,
        16u, 18u, 19u, 21u, 23u, 25u, 28u, 30u
    };
    struct nuwa_ufs_bench_win w;
    const uint32_t total_ops = 4096u;
    assert(nuwa_ufs_bench_win_init(&w, 16u, total_ops, hw_entries) == 1);

    /* Reject panic slot 31 or duplicate entries */
    uint32_t bad_entries[2] = { 0u, 31u };
    struct nuwa_ufs_bench_win bw;
    assert(nuwa_ufs_bench_win_init(&bw, 2u, 10u, bad_entries) == 0);
    bad_entries[1] = 0u;
    assert(nuwa_ufs_bench_win_init(&bw, 2u, 10u, bad_entries) == 0);

    /* Simulate UFS 4.0 NAND dies where slot k=0 hits a slow GC die (300 us) while slots 1..15
     * complete in 50..80 us out of order. Verify zero head-of-line blocking, zero buffer aliasing,
     * SCSI BUSY retry re-issue, and QD16 IOPS >> QD1 IOPS! */
    uint64_t finish_at_us[16] = {0};
    uint32_t slot_busy[16] = {0};
    uint64_t now_us = 0ULL;
    uint32_t live_utrldbr = 0u;
    uint32_t batched_doorbell_writes = 0u;
    uint32_t busy_retries_tested = 0u;
    uint32_t imm_irq_tail_count = 0u;
    uint32_t coalesced_irq_count = 0u;

    while (w.completed < total_ops) {
        uint32_t batch_bits = 0u;
        uint32_t k = 0u, op_idx = 0u;
        while (1) {
            const uint32_t hw_bit = nuwa_ufs_bench_win_take_free(&w, &k, &op_idx);
            if (hw_bit == 0u) break;
            assert(k < 16u);
            assert(slot_busy[k] == 0u); /* strict zero buffer aliasing! */
            slot_busy[k] = 1u;
            const int imm = nuwa_ufs_bench_want_imm_irq(1, total_ops - w.issued, w.inflight, 4u);
            if (imm) imm_irq_tail_count++;
            else coalesced_irq_count++;
            const uint64_t lat = (k == 0u) ? 300ULL : (50ULL + (uint64_t)((op_idx * 7u) % 30u));
            finish_at_us[k] = now_us + lat;
            batch_bits |= hw_bit;
        }
        if (batch_bits != 0u) {
            assert((live_utrldbr & batch_bits) == 0u);
            live_utrldbr |= batch_bits;
            batched_doorbell_writes++;
        }

        /* Advance simulated clock to earliest finishing hardware slot among active slots */
        uint64_t next_us = UINT64_MAX;
        for (uint32_t s = 0u; s < 16u; ++s) {
            if (slot_busy[s] && finish_at_us[s] < next_us) {
                next_us = finish_at_us[s];
            }
        }
        assert(next_us != UINT64_MAX);
        now_us = next_us;

        /* Hardware clears UTRLDBR for all slots finished by now_us + 2 us coalescing window */
        for (uint32_t s = 0u; s < 16u; ++s) {
            if (slot_busy[s] && finish_at_us[s] <= now_us + 2ULL) {
                live_utrldbr &= ~w.hw_bits[s];
            }
        }

        uint32_t done_hw = nuwa_ufs_bench_win_done_hw(&w, live_utrldbr);
        assert(done_hw != 0u);
        while (done_hw != 0u) {
            const uint32_t entry = (uint32_t)__builtin_ctz(done_hw);
            done_hw &= done_hw - 1u;
            const int done_k = nuwa_ufs_bench_win_release_hw_entry(&w, entry);
            assert(done_k >= 0 && done_k < 16);
            assert(slot_busy[done_k] == 1u);
            slot_busy[done_k] = 0u;

            /* Inject 3 transient SCSI BUSY retries mid-run */
            if (busy_retries_tested < 3u && done_k == 5 && w.completed > 100u) {
                busy_retries_tested++;
                const uint32_t rbit = nuwa_ufs_bench_win_reissue_slot(&w, (uint32_t)done_k);
                assert(rbit == w.hw_bits[done_k]);
                slot_busy[done_k] = 1u;
                finish_at_us[done_k] = now_us + 55ULL;
                live_utrldbr |= rbit;
            }
        }
    }

    assert(w.issued == total_ops && w.completed == total_ops && w.inflight == 0u);
    assert(w.active_hw_mask == 0u && w.free_bench_mask == 0xffffu);
    assert(busy_retries_tested == 3u);
    assert(coalesced_irq_count > 4000u && imm_irq_tail_count >= 3u);
    assert(batched_doorbell_writes < total_ops); /* multi-bit batching saved MMIO writes */

    const uint32_t qd1_iops = nuwa_ufs_bench_iops(1ULL, 76ULL); /* 13,157 IOPS baseline */
    const uint32_t qd16_iops = nuwa_ufs_bench_iops(total_ops, now_us);
    assert(qd16_iops > qd1_iops * 10u); /* QD16 (~220k IOPS) >> QD1 (~13k IOPS)! */
}

static void test_wbench_safety_and_page_integrity(void) {
    assert(nuwa_ufs_wbench_path_ok("/private/var/tmp/nuwa_ufs_wbench.bin") == 1);
    assert(nuwa_ufs_wbench_path_ok("/private/var/tmp/nuwa_ufs_wb_00.tmp") == 1);
    assert(nuwa_ufs_wbench_path_ok("/private/var/tmp/nuwa_ufs_wb_15.tmp") == 1);
    assert(nuwa_ufs_wbench_path_ok("/private/var/tmp/nuwa_ufs_wb_16.tmp") == 0);
    assert(nuwa_ufs_wbench_path_ok("/private/var/tmp/../etc/passwd") == 0);
    assert(nuwa_ufs_wbench_path_ok("/dev/disk0") == 0);
    assert(nuwa_ufs_wbench_path_ok("/dev/rdisk0s1") == 0);
    assert(nuwa_ufs_wbench_path_ok("/System/Library/test.bin") == 0);
    assert(nuwa_ufs_wbench_path_ok(NULL) == 0);

    uint8_t page[4096];
    nuwa_ufs_wbench_fill_page(page, 7u, 42u, 5u);
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 42u, 5u) == 1);
    assert(nuwa_ufs_wbench_verify_page(page, 8u, 42u, 5u) == 0);
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 43u, 5u) == 0);
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 42u, 6u) == 0);

    /* Single-bit corruption anywhere in 4 KiB payload or checksum is caught */
    page[2048] ^= 0x01u;
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 42u, 5u) == 0);
    page[2048] ^= 0x01u;
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 42u, 5u) == 1);
    page[4095] ^= 0x80u;
    assert(nuwa_ufs_wbench_verify_page(page, 7u, 42u, 5u) == 0);

    struct nuwa_ufs_wbench_result wr = {
        .status = 0,
        .sync_seq128k_mbs = 620u,
        .async_seq128k_mbs = 1480u,
        .sync_w4k_qd16_iops = 9800u,
        .async_w4k_qd1_iops = 11200u,
        .async_w4k_qd16_iops = 48500u,
        .verify_errors = 0u,
        .aq_w_delta = 2432ULL,
    };
    char line[256];
    int n = nuwa_ufs_format_wbench_line(line, sizeof(line), &wr);
    assert(n > 0 && (size_t)n < sizeof(line));
    assert(strstr(line, "UFS_WBENCH rc=0 sync_seq=620MB/s async_seq=1480MB/s") != NULL);
    assert(strstr(line, "async_w4k16=48500IOPS verr=0 aqw_dt=2432") != NULL);
}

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

    /* 2. Dynamic UTRD DW0 bit-24 (I) gating & tail-aware batch gating */
    assert(nuwa_ufs_cmd_immediate_irq(0, 0, 0, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 1, 0, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 1, 16, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 0, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 3, 4) == 1);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 4, 4) == 0);
    assert(nuwa_ufs_cmd_immediate_irq(1, 0, 0, 16, 4) == 0);

    assert(nuwa_ufs_bench_want_imm_irq(0, 100u, 16u, 4u) == 1);
    assert(nuwa_ufs_bench_want_imm_irq(1, 100u, 3u, 4u) == 1);
    assert(nuwa_ufs_bench_want_imm_irq(1, 100u, 4u, 4u) == 0);
    assert(nuwa_ufs_bench_want_imm_irq(1, 3u, 16u, 4u) == 1); /* tail bypasses 40 us IACR timer */
    assert(nuwa_ufs_bench_want_imm_irq(1, 0u, 16u, 4u) == 1);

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

    /* 5. Zero-HoL out-of-order sliding-window QD16 simulation & safe VFS write-bench */
    test_sliding_window_ooo_fixes_qd16_inversion();
    test_wbench_safety_and_page_integrity();

    printf("PASS test_nuwa_ufs_telemetry_host\n");
    return 0;
}
