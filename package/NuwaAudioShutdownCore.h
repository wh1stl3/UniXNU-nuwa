/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Callback-driven, interrupt/atomic-context safe CS35L41 soft-mute & shutdown sequencer
 * for nuwa (#26 reboot pop elimination). Zero heap, zero locks, zero sleep. */
#ifndef NUWA_AUDIO_SHUTDOWN_CORE_H
#define NUWA_AUDIO_SHUTDOWN_CORE_H

#include <stdint.h>

#define NUWA_CS41_TEST_KEY_CTL     0x00000040u
#define NUWA_CS41_PWR_CTRL1        0x00002014u
#define NUWA_CS41_PWR_CTRL2        0x00002018u
#define NUWA_CS41_ERRATA_PDN_REG   0x00002084u
#define NUWA_CS41_ERRATA_PDN_VAL   0x002F1AA3u
#define NUWA_CS41_SP_ENABLES       0x00004800u
#define NUWA_CS41_SP_ENABLES_MASK  0x00030001u /* ASP_RX1_EN | ASP_RX2_EN | ASP_TX1_EN */
#define NUWA_CS41_DAC_PCM1_SRC     0x00004C00u
#define NUWA_CS41_AMP_DIG_VOL_CTRL 0x00006000u
#define NUWA_CS41_VOL_MUTE_ENC     (0x4CFu << 3) /* Linux cs35l41 AMP_PCM_VOL_MUTE */
#define NUWA_CS41_VOL_RAMP_4MS     4u
#define NUWA_CS41_IRQ1_STATUS1     0x00010010u
#define NUWA_CS41_PDN_DONE         0x00800000u
#define NUWA_CS41_HALO_CORE        0x02BC1000u
#define NUWA_CS41_HALO_MBOX        0x00013020u
#define NUWA_CS41_HALO_MBOX_PAUSE  0x0B000002u

typedef struct {
    void *ctx;
    int (*read32)(void *ctx, uint32_t amp, uint32_t reg, uint32_t *val);
    int (*write32)(void *ctx, uint32_t amp, uint32_t reg, uint32_t val);
    void (*delay_us)(void *ctx, uint32_t us);
    void (*reset_low)(void *ctx, uint32_t amp);
} NuwaCs35QuiesceOps;

typedef struct {
    uint32_t amps_attempted;
    uint32_t pdn_done_mask;
    uint32_t pdn_timeout_mask;
    uint32_t io_errors;
    uint32_t resets_asserted;
} NuwaCs35QuiesceDiag;

static inline int nuwa_cs35_rmw32(
    const NuwaCs35QuiesceOps *ops,
    uint32_t amp,
    uint32_t reg,
    uint32_t mask,
    uint32_t value,
    NuwaCs35QuiesceDiag *diag)
{
    uint32_t cur = 0;
    if (!ops->read32(ops->ctx, amp, reg, &cur)) {
        if (diag) diag->io_errors++;
        return 0;
    }
    const uint32_t next = (cur & ~mask) | (value & mask);
    if (next != cur) {
        if (!ops->write32(ops->ctx, amp, reg, next)) {
            if (diag) diag->io_errors++;
            return 0;
        }
    }
    return 1;
}

static inline void nuwa_cs35_quiesce_amps(
    const NuwaCs35QuiesceOps *ops,
    uint32_t amp_mask,
    int halo_active,
    int assert_reset_gpio,
    NuwaCs35QuiesceDiag *diag)
{
    if (diag) {
        diag->amps_attempted = 0;
        diag->pdn_done_mask = 0;
        diag->pdn_timeout_mask = 0;
        diag->io_errors = 0;
        diag->resets_asserted = 0;
    }
    if (!ops || !ops->read32 || !ops->write32 || !ops->delay_us || amp_mask == 0u) return;

    /* Stage 1: Soft-mute digital volume with 4 ms ramp while BCLK/LRCLK are still active. */
    for (uint32_t amp = 0; amp < 2u; ++amp) {
        if (!(amp_mask & (1u << amp))) continue;
        if (diag) diag->amps_attempted |= (1u << amp);
        (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_AMP_DIG_VOL_CTRL,
                              (0x7FFu << 3) | 0x7u,
                              NUWA_CS41_VOL_MUTE_ENC | NUWA_CS41_VOL_RAMP_4MS,
                              diag);
    }
    ops->delay_us(ops->ctx, 5000u);

    for (uint32_t amp = 0; amp < 2u; ++amp) {
        if (!(amp_mask & (1u << amp))) continue;
        (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_DAC_PCM1_SRC, 0x7Fu, 0u, diag);
        if (halo_active) {
            (void)ops->write32(ops->ctx, amp, NUWA_CS41_HALO_MBOX, NUWA_CS41_HALO_MBOX_PAUSE);
            (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_HALO_CORE, 1u, 0u, diag);
        }
    }

    /* Stage 2: Disable AMP_EN & GLOBAL_EN, bounded poll for PDN_DONE, apply RevB0/B2 PDN errata. */
    for (uint32_t amp = 0; amp < 2u; ++amp) {
        if (!(amp_mask & (1u << amp))) continue;
        (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_PWR_CTRL2, 1u, 0u, diag);
        (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_PWR_CTRL1, 1u, 0u, diag);

        int done = 0;
        for (uint32_t tries = 0; tries < 25u; ++tries) {
            ops->delay_us(ops->ctx, 1000u);
            uint32_t st = 0;
            if (!ops->read32(ops->ctx, amp, NUWA_CS41_IRQ1_STATUS1, &st)) {
                if (diag) diag->io_errors++;
                break;
            }
            if (st & NUWA_CS41_PDN_DONE) {
                done = 1;
                break;
            }
        }
        if (done) {
            if (diag) diag->pdn_done_mask |= (1u << amp);
            (void)ops->write32(ops->ctx, amp, NUWA_CS41_IRQ1_STATUS1, NUWA_CS41_PDN_DONE);
        } else {
            if (diag) diag->pdn_timeout_mask |= (1u << amp);
        }

        if (!ops->write32(ops->ctx, amp, NUWA_CS41_TEST_KEY_CTL, 0x00000055u) ||
            !ops->write32(ops->ctx, amp, NUWA_CS41_TEST_KEY_CTL, 0x000000AAu)) {
            if (diag) diag->io_errors++;
        } else {
            if (!ops->write32(ops->ctx, amp, NUWA_CS41_ERRATA_PDN_REG, NUWA_CS41_ERRATA_PDN_VAL))
                if (diag) diag->io_errors++;
            (void)ops->write32(ops->ctx, amp, NUWA_CS41_TEST_KEY_CTL, 0x000000CCu);
            (void)ops->write32(ops->ctx, amp, NUWA_CS41_TEST_KEY_CTL, 0x00000033u);
        }
        (void)nuwa_cs35_rmw32(ops, amp, NUWA_CS41_SP_ENABLES, NUWA_CS41_SP_ENABLES_MASK, 0u, diag);
    }

    /* Stage 3: Clamp RESET_N low strictly AFTER PDN_DONE so warm SoC reset cannot pop amps. */
    if (assert_reset_gpio && ops->reset_low) {
        for (uint32_t amp = 0; amp < 2u; ++amp) {
            if (!(amp_mask & (1u << amp))) continue;
            ops->reset_low(ops->ctx, amp);
            if (diag) diag->resets_asserted |= (1u << amp);
        }
        ops->delay_us(ops->ctx, 2000u);
    }
}

#endif /* NUWA_AUDIO_SHUTDOWN_CORE_H */
