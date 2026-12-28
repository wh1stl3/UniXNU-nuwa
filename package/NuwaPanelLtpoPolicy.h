/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-integer Samsung E6 LTPO dynamic autorefresh divider policy for nuwa (SM8550).
 * Adapted from nx789j-hakios-ios26 Wave-65 (commit 0f6906e) state machine with nuwa E6
 * constraints:
 *   - NO 0x55 ACL command (absent from nuwa stock E6 DTBO entry_44_id0_rev0.dts).
 *   - Low-brightness DBV <= 325 stays on 16-pulse 1920 Hz PWM (forbid Auto BD 23).
 *   - Strict pause guard while panel sleep / DCS brightness sequences are active.
 * Shared between NuwaPanelProbe.cpp and host unit tests. FP_ARITH=0. */
#ifndef NUWA_PANEL_LTPO_POLICY_H
#define NUWA_PANEL_LTPO_POLICY_H

#include <stdint.h>

#define NUWA_LTPO_DIV_120HZ  1u
#define NUWA_LTPO_DIV_60HZ   2u
#define NUWA_LTPO_DIV_30HZ   4u
#define NUWA_LTPO_DIV_10HZ   12u

#define NUWA_LTPO_IDLE_60HZ_NS  2000000000ULL  /* 2 s static -> 60 Hz */
#define NUWA_LTPO_IDLE_30HZ_NS  5000000000ULL  /* 5 s static -> 30 Hz */
#define NUWA_LTPO_IDLE_10HZ_NS  8000000000ULL  /* 8 s static -> 10 Hz (opt-in only) */

#define NUWA_LTPO_ACTIVE_FLIP_MAX_NS 25000000ULL /* <= 25 ms (~>= 40 FPS) counts as fast motion */
#define NUWA_LTPO_VIDEO_FLIP_MAX_NS  45454545ULL /* 25..45.45 ms (~22..40 FPS) counts as video */
#define NUWA_LTPO_FAST_STREAK_NEED   3u          /* 3 consecutive >=40 FPS flips -> 120 Hz */
#define NUWA_LTPO_VIDEO_STREAK_NEED  4u          /* 4 consecutive 22..40 FPS flips -> 60 Hz lock */

#define NUWA_LTPO_EM16_MAX_DBV       325u        /* E6 16-pulse PWM boundary; forbid Auto BD 23 <= 325 */

struct nuwa_ltpo_state {
    uint64_t last_flip_ns;
    uint64_t last_touch_ns;
    uint32_t fast_streak;
    uint32_t video_streak;
    uint32_t cur_div;
    uint32_t hw_paused;     /* 1 while sleep/DCS transaction owns DSI/INTF */
    uint32_t allow_10hz;    /* opt-in flag (nuwa-panel-ltpo-min=10) */
};

static inline void nuwa_ltpo_init(struct nuwa_ltpo_state *st, uint32_t allow_10hz) {
    if (!st) return;
    st->last_flip_ns = 0ULL;
    st->last_touch_ns = 0ULL;
    st->fast_streak = 0u;
    st->video_streak = 0u;
    st->cur_div = NUWA_LTPO_DIV_120HZ;
    st->hw_paused = 0u;
    st->allow_10hz = allow_10hz ? 1u : 0u;
}

static inline uint32_t nuwa_ltpo_clamp_div(uint32_t div, uint32_t allow_10hz) {
    if (div == NUWA_LTPO_DIV_120HZ || div == NUWA_LTPO_DIV_60HZ || div == NUWA_LTPO_DIV_30HZ) {
        return div;
    }
    if (div == NUWA_LTPO_DIV_10HZ && allow_10hz) {
        return NUWA_LTPO_DIV_10HZ;
    }
    return NUWA_LTPO_DIV_120HZ;
}

/* Record a display flip. Sub-22 Hz background/clock ticks do NOT break idle drop;
 * 22..40 FPS locks 60 Hz (div=2); >=40 FPS streak of 3 snaps to 120 Hz (div=1).
 * Returns the desired divider (caller only writes INTF when !hw_paused). */
static inline uint32_t nuwa_ltpo_note_flip(struct nuwa_ltpo_state *st, uint64_t now_ns) {
    if (!st) return NUWA_LTPO_DIV_120HZ;
    if (st->last_flip_ns != 0ULL && now_ns >= st->last_flip_ns) {
        const uint64_t dt = now_ns - st->last_flip_ns;
        if (dt <= NUWA_LTPO_ACTIVE_FLIP_MAX_NS) {
            if (st->fast_streak < 16u) st->fast_streak++;
            st->video_streak = 0u;
            if (st->fast_streak >= NUWA_LTPO_FAST_STREAK_NEED) {
                st->cur_div = NUWA_LTPO_DIV_120HZ;
            }
        } else if (dt <= NUWA_LTPO_VIDEO_FLIP_MAX_NS) {
            if (st->video_streak < 16u) st->video_streak++;
            st->fast_streak = 0u;
            if (st->video_streak >= NUWA_LTPO_VIDEO_STREAK_NEED &&
                st->cur_div > NUWA_LTPO_DIV_60HZ) {
                st->cur_div = NUWA_LTPO_DIV_60HZ;
            }
        } else {
            /* < 22 Hz (e.g. status bar clock, cursor blink, ambient indicator): ignore */
            st->fast_streak = 0u;
            st->video_streak = 0u;
        }
    }
    st->last_flip_ns = now_ns;
    return nuwa_ltpo_clamp_div(st->cur_div, st->allow_10hz);
}

/* Instant (< 1 us) wake to 120 Hz on touch down/move. */
static inline uint32_t nuwa_ltpo_note_touch(struct nuwa_ltpo_state *st, uint64_t now_ns) {
    if (!st) return NUWA_LTPO_DIV_120HZ;
    st->last_touch_ns = now_ns;
    st->fast_streak = NUWA_LTPO_FAST_STREAK_NEED;
    st->video_streak = 0u;
    st->cur_div = NUWA_LTPO_DIV_120HZ;
    return NUWA_LTPO_DIV_120HZ;
}

/* Periodic static-idle evaluation. Returns the desired divider to apply, or 0 if hw_paused. */
static inline uint32_t nuwa_ltpo_eval_idle(
    struct nuwa_ltpo_state *st,
    uint64_t now_ns,
    uint32_t dbv,
    uint32_t sleeping)
{
    if (!st || sleeping || st->hw_paused) return 0u;
    const uint64_t last_active = (st->last_touch_ns > st->last_flip_ns)
                                     ? st->last_touch_ns
                                     : st->last_flip_ns;
    const uint64_t idle_ns = (last_active != 0ULL && now_ns >= last_active)
                                 ? (now_ns - last_active)
                                 : 0ULL;
    uint32_t want = NUWA_LTPO_DIV_120HZ;
    if (st->allow_10hz && dbv > NUWA_LTPO_EM16_MAX_DBV && idle_ns >= NUWA_LTPO_IDLE_10HZ_NS) {
        want = NUWA_LTPO_DIV_10HZ;
    } else if (idle_ns >= NUWA_LTPO_IDLE_30HZ_NS) {
        want = NUWA_LTPO_DIV_30HZ;
    } else if (idle_ns >= NUWA_LTPO_IDLE_60HZ_NS) {
        want = NUWA_LTPO_DIV_60HZ;
    } else if (st->video_streak >= NUWA_LTPO_VIDEO_STREAK_NEED) {
        want = NUWA_LTPO_DIV_60HZ;
    }
    st->cur_div = nuwa_ltpo_clamp_div(want, st->allow_10hz);
    return st->cur_div;
}

/* Whether E6 Auto BD 23 mode switch is permitted at this DBV (strictly forbidden <= 325). */
static inline int nuwa_ltpo_auto_bd23_allowed(uint32_t dbv, uint32_t sleeping) {
    if (sleeping) return 0;
    return (dbv > NUWA_LTPO_EM16_MAX_DBV) ? 1 : 0;
}

/* Dynamic latch timeout in ms scaled to current autorefresh divider. */
static inline uint32_t nuwa_ltpo_latch_timeout_ms(uint32_t div) {
    const uint32_t scaled = div * 15u;
    return (scaled > 50u) ? scaled : 50u;
}

#endif /* NUWA_PANEL_LTPO_POLICY_H */
