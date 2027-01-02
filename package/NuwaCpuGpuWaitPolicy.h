/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 helpers for CPU/GPU hot-path wait optimization:
 *   1. Stepped backoff for GMU HFI / OOB ACK polls (eliminates fixed 100 us spins).
 *   2. Sequence-checked sleep guard for GPU ringIdle() (eliminates 1 ms lost-wakeup).
 *   3. Async-first fast probe + govThread sleep cap for CPU memBcm RPMh TCS votes.
 * Shared between CpuFreqProbe.cpp, GpuPowerProbe.cpp, and host unit tests. */
#ifndef NUWA_CPU_GPU_WAIT_POLICY_H
#define NUWA_CPU_GPU_WAIT_POLICY_H

#include <stdint.h>

/* Stepped backoff schedule for GMU HFI / OOB ACK polling. */
#define NUWA_HFI_BACKOFF_FAST_STEPS   10u   /* attempts  0..9 :   5 us (total    50 us) */
#define NUWA_HFI_BACKOFF_MED_STEPS    25u   /* attempts 10..24:  20 us (total   350 us) */
#define NUWA_HFI_BACKOFF_SLOW_STEPS   60u   /* attempts 25..59:  50 us (total  2100 us) */
#define NUWA_HFI_BACKOFF_FAST_US       5u
#define NUWA_HFI_BACKOFF_MED_US       20u
#define NUWA_HFI_BACKOFF_SLOW_US      50u
#define NUWA_HFI_BACKOFF_TAIL_US     100u

static inline uint32_t nuwa_hfi_backoff_us(uint32_t attempt) {
    if (attempt < NUWA_HFI_BACKOFF_FAST_STEPS) return NUWA_HFI_BACKOFF_FAST_US;
    if (attempt < NUWA_HFI_BACKOFF_MED_STEPS)  return NUWA_HFI_BACKOFF_MED_US;
    if (attempt < NUWA_HFI_BACKOFF_SLOW_STEPS) return NUWA_HFI_BACKOFF_SLOW_US;
    return NUWA_HFI_BACKOFF_TAIL_US;
}

/* Per-transaction HFI/OOB backoff context (P1-6: eliminates shared cross-tx attempt state). */
struct nuwa_hfi_backoff_ctx {
    uint32_t attempt;
};

static inline uint32_t nuwa_hfi_backoff_next_us(struct nuwa_hfi_backoff_ctx *ctx) {
    if (!ctx) return NUWA_HFI_BACKOFF_FAST_US;
    return nuwa_hfi_backoff_us(ctx->attempt++);
}

/* Single-owner IFPC OOB refcount (P1-6: avoids serial 11.1 ms ACK polls across nested callers). */
struct nuwa_ifpc_oob_owner {
    uint32_t refs;
    uint32_t reused;
    uint8_t  hw_held;
};

static inline int nuwa_ifpc_oob_acquire_need_hw(struct nuwa_ifpc_oob_owner *o) {
    if (!o) return 1;
    if (o->refs == 0u) {
        o->refs = 1u;
        return 1;
    }
    o->refs++;
    o->reused++;
    return 0;
}

static inline int nuwa_ifpc_oob_release_need_hw(struct nuwa_ifpc_oob_owner *o) {
    if (!o || o->refs == 0u) return 0;
    o->refs--;
    if (o->refs == 0u && o->hw_held) {
        o->hw_held = 0u;
        return 1;
    }
    return 0;
}

/* Lost-wakeup guard for GPU ringIdle(): only block if no GPU IRQ arrived since seen_irq. */
static inline int nuwa_ring_idle_should_block(uint32_t seen_irq, uint32_t now_irq) {
    return (now_irq == seen_irq) ? 1 : 0;
}

/* Extended guard (P0-4): also skip blocking when target ring is already idle (rptr == wptr). */
static inline int nuwa_ring_idle_should_block_ex(uint32_t seen_irq, uint32_t now_irq, int ring_already_idle) {
    if (ring_already_idle) return 0;
    return (now_irq == seen_irq) ? 1 : 0;
}

/* Post-wake display epoch guard (P0-4): reset dark-screen state ONLY if fresh post-wake dispOn == 0. */
static inline int nuwa_gpu_disp_should_reset_dark(int post_disp_on, uint32_t seen_gen, uint32_t post_gen) {
    (void)seen_gen;
    (void)post_gen;
    return post_disp_on ? 0 : 1;
}

/* Async-first fast-probe budget for CPU memBcm RPMh TCS vote (30 us max under gLock). */
#define NUWA_MEM_BCM_FAST_PROBE_SPINS    6u
#define NUWA_MEM_BCM_FAST_PROBE_STEP_US  5u
#define NUWA_MEM_BCM_INFLIGHT_SLEEP_MS   2u

/* Cap govThread sleep while a memBcm TCS request is in flight so AppsSmmuLock is reclaimed promptly. */
static inline uint32_t nuwa_mem_bcm_gov_sleep_cap_ms(int bcm_in_flight, uint32_t requested_sleep_ms) {
    if (bcm_in_flight && requested_sleep_ms > NUWA_MEM_BCM_INFLIGHT_SLEEP_MS) {
        return NUWA_MEM_BCM_INFLIGHT_SLEEP_MS;
    }
    return requested_sleep_ms;
}

#endif /* NUWA_CPU_GPU_WAIT_POLICY_H */
