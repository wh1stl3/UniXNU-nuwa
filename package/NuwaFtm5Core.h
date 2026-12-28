// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure event decoder and HID coordinate scaler for Xiaomi 13 Pro (nuwa) ST FTM5 touch controller.
#ifndef NUWA_FTM5_CORE_H
#define NUWA_FTM5_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    NUWA_FTM5_MAX_SLOTS = 10,
    NUWA_FTM5_MAX_EVENTS = 32,
    NUWA_FTM5_SUPER_MAX_X = 14400,
    NUWA_FTM5_SUPER_MAX_Y = 32000,
    NUWA_FTM5_STD_MAX_X = 1440,
    NUWA_FTM5_STD_MAX_Y = 3200,
    NUWA_FTM5_HID_MAX_X = 30480,
    NUWA_FTM5_HID_MAX_Y = 20320,
    NUWA_FTM5_CHIP_ID_0 = 0x36,
    NUWA_FTM5_HEALTH_IDLE_TICKS = 1250, /* ~5s at 4ms awake idle poll */
    NUWA_FTM5_STUCK_IRQ_LIMIT = 64,     /* ~256ms of IRQ-low with empty FIFO */
    NUWA_FTM5_RECOVER_COOLDOWN = 500,   /* ~2s minimum between watchdog recoveries */
};

enum nuwa_ftm5_recover_tier {
    NUWA_FTM5_TIER_REARM = 0,
    NUWA_FTM5_TIER_SPI4 = 1,
    NUWA_FTM5_TIER_RESET = 2,
    NUWA_FTM5_TIER_RPMH_RESET = 3,
    NUWA_FTM5_TIER_FAILED = 0xff,
};

enum nuwa_ftm5_irq_action {
    NUWA_FTM5_IRQ_REARM = 0,
    NUWA_FTM5_IRQ_BACKOFF = 1,
    NUWA_FTM5_IRQ_RECOVER = 2,
    NUWA_FTM5_IRQ_FALLBACK_POLL = 3,
};

struct nuwa_ftm5_irq_guard {
    uint32_t empty_streak;
    uint32_t consec_recover_fails;
    uint32_t total_empty_wakes;
    uint32_t total_recoveries;
    uint32_t total_storm_trips;
    uint8_t irq_tripped;
    uint64_t cooldown_until_ns;
};

struct nuwa_ftm5_watchdog {
    uint32_t health_ticks;
    uint32_t empty_irq_reads;
    uint32_t cooldown_ticks;
};

struct nuwa_ftm5_state {
    uint32_t active_mask;
    int slot_x[NUWA_FTM5_MAX_SLOTS];
    int slot_y[NUWA_FTM5_MAX_SLOTS];
    int slot_raw_x[NUWA_FTM5_MAX_SLOTS];
    int slot_raw_y[NUWA_FTM5_MAX_SLOTS];
    uint16_t slot_super_x[NUWA_FTM5_MAX_SLOTS];
    uint16_t slot_super_y[NUWA_FTM5_MAX_SLOTS];
    uint8_t slot_major[NUWA_FTM5_MAX_SLOTS];
    uint8_t slot_minor[NUWA_FTM5_MAX_SLOTS];
    uint8_t slot_type[NUWA_FTM5_MAX_SLOTS];
    int super_res;
    int flip_x;
    int flip_y;
    int letterbox;
    int lb_dx, lb_dy, lb_w, lb_h; /* logical px within 1440x3200 panel */
};

static inline void nuwa_ftm5_init(struct nuwa_ftm5_state *st, int super_res, int flip_x, int flip_y) {
    memset(st, 0, sizeof(*st));
    st->super_res = super_res ? 1 : 0;
    st->flip_x = flip_x ? 1 : 0;
    st->flip_y = flip_y ? 1 : 0;
}

static inline void nuwa_ftm5_set_letterbox(struct nuwa_ftm5_state *st, int w, int h) {
    if (!st || w <= 0 || h <= 0 || w > NUWA_FTM5_STD_MAX_X || h > NUWA_FTM5_STD_MAX_Y) return;
    if (w == NUWA_FTM5_STD_MAX_X && h == NUWA_FTM5_STD_MAX_Y) {
        st->letterbox = 0;
        return;
    }
    st->letterbox = 1;
    st->lb_w = w;
    st->lb_h = h;
    st->lb_dx = (NUWA_FTM5_STD_MAX_X - w) / 2;
    st->lb_dy = (NUWA_FTM5_STD_MAX_Y - h) / 2;
}

static inline int nuwa_ftm5_scale_window(unsigned raw, unsigned raw_max, int win_off, int win_len,
                                         unsigned hid_max, int flip) {
    if (raw_max < 2 || hid_max < 2 || win_len < 2) return 0;
    if (raw >= raw_max) raw = raw_max - 1;
    if (flip) raw = (raw_max - 1) - raw;
    const unsigned scale = raw_max / (raw_max >= NUWA_FTM5_SUPER_MAX_X ? NUWA_FTM5_STD_MAX_X : NUWA_FTM5_STD_MAX_X);
    (void)scale;
    const int64_t panel_dim = (raw_max > 5000u) ? (int64_t)raw_max / 10 : (int64_t)raw_max;
    const int64_t start = ((int64_t)win_off * (int64_t)(raw_max - 1)) / panel_dim;
    const int64_t span = ((int64_t)(win_len - 1) * (int64_t)(raw_max - 1)) / panel_dim;
    if (span <= 0) return 0;
    int64_t rel = (int64_t)raw - start;
    if (rel < 0) rel = 0;
    if (rel > span) rel = span;
    return (int)((rel * (int64_t)(hid_max - 1)) / span);
}

static inline int nuwa_ftm5_scale(unsigned raw, unsigned raw_max, unsigned hid_max, int flip) {
    if (raw_max < 2 || hid_max < 2) return 0;
    if (raw >= raw_max) raw = raw_max - 1;
    if (flip) raw = (raw_max - 1) - raw;
    return (int)(((uint64_t)raw * (uint64_t)(hid_max - 1)) / (uint64_t)(raw_max - 1));
}

// Decode one 8-byte ST FTM5 FIFO event. Returns 1 if active contact state changed, 0 otherwise.
static inline int nuwa_ftm5_process_event(struct nuwa_ftm5_state *st, const uint8_t e[8], int *need_reset_out) {
    if (e[0] == 0x00u || e[0] == 0xffu) return 0;
    if (e[0] == 0x03u) {
        if (need_reset_out) *need_reset_out = 1;
        const int had_active = st->active_mask != 0u;
        st->active_mask = 0u;
        return had_active ? 1 : 0;
    }
    const uint8_t hi = (uint8_t)(e[0] & 0xf0u);
    if (hi == 0x10u || hi == 0x20u) {
        const unsigned ttype = (unsigned)(e[1] & 0x0fu);
        const unsigned tid = (unsigned)((e[1] >> 4) & 0x0fu);
        if (tid >= NUWA_FTM5_MAX_SLOTS || (ttype != 1u && ttype != 2u && ttype != 4u)) return 0;
        unsigned rx = 0, ry = 0, mx = 0, my = 0;
        if (st->super_res) {
            rx = ((unsigned)e[3] << 8) | (unsigned)e[2];
            ry = ((unsigned)e[5] << 8) | (unsigned)e[4];
            mx = NUWA_FTM5_SUPER_MAX_X;
            my = NUWA_FTM5_SUPER_MAX_Y;
        } else {
            rx = (((unsigned)e[3] & 0x0fu) << 8) | (unsigned)e[2];
            ry = ((unsigned)e[4] << 4) | (((unsigned)e[3] >> 4) & 0x0fu);
            mx = NUWA_FTM5_STD_MAX_X;
            my = NUWA_FTM5_STD_MAX_Y;
        }
        const int hx = st->letterbox
            ? nuwa_ftm5_scale_window(rx, mx, st->lb_dx, st->lb_w, NUWA_FTM5_HID_MAX_X, st->flip_x)
            : nuwa_ftm5_scale(rx, mx, NUWA_FTM5_HID_MAX_X, st->flip_x);
        const int hy = st->letterbox
            ? nuwa_ftm5_scale_window(ry, my, st->lb_dy, st->lb_h, NUWA_FTM5_HID_MAX_Y, st->flip_y)
            : nuwa_ftm5_scale(ry, my, NUWA_FTM5_HID_MAX_Y, st->flip_y);
        const int panel_x = nuwa_ftm5_scale(rx, mx, NUWA_FTM5_STD_MAX_X, st->flip_x);
        const int panel_y = nuwa_ftm5_scale(ry, my, NUWA_FTM5_STD_MAX_Y, st->flip_y);
        const unsigned super_x = st->super_res
            ? (st->flip_x ? (NUWA_FTM5_SUPER_MAX_X - 1u - (rx >= NUWA_FTM5_SUPER_MAX_X ? NUWA_FTM5_SUPER_MAX_X - 1u : rx))
                          : (rx >= NUWA_FTM5_SUPER_MAX_X ? NUWA_FTM5_SUPER_MAX_X - 1u : rx))
            : (unsigned)nuwa_ftm5_scale(rx, mx, NUWA_FTM5_SUPER_MAX_X, st->flip_x);
        const unsigned super_y = st->super_res
            ? (st->flip_y ? (NUWA_FTM5_SUPER_MAX_Y - 1u - (ry >= NUWA_FTM5_SUPER_MAX_Y ? NUWA_FTM5_SUPER_MAX_Y - 1u : ry))
                          : (ry >= NUWA_FTM5_SUPER_MAX_Y ? NUWA_FTM5_SUPER_MAX_Y - 1u : ry))
            : (unsigned)nuwa_ftm5_scale(ry, my, NUWA_FTM5_SUPER_MAX_Y, st->flip_y);
        const uint8_t major = (uint8_t)(((e[0] & 0x0Cu) << 2) | ((e[6] & 0xF0u) >> 4));
        const uint8_t minor = (uint8_t)(((e[7] & 0xC0u) >> 2) | (e[6] & 0x0Fu));
        const uint32_t bit = 1u << tid;
        if (!(st->active_mask & bit) || st->slot_x[tid] != hx || st->slot_y[tid] != hy ||
            st->slot_raw_x[tid] != panel_x || st->slot_raw_y[tid] != panel_y ||
            st->slot_major[tid] != major || st->slot_minor[tid] != minor ||
            st->slot_type[tid] != (uint8_t)ttype) {
            st->slot_x[tid] = hx;
            st->slot_y[tid] = hy;
            st->slot_raw_x[tid] = panel_x;
            st->slot_raw_y[tid] = panel_y;
            st->slot_super_x[tid] = (uint16_t)super_x;
            st->slot_super_y[tid] = (uint16_t)super_y;
            st->slot_major[tid] = major;
            st->slot_minor[tid] = minor;
            st->slot_type[tid] = (uint8_t)ttype;
            st->active_mask |= bit;
            return 1;
        }
        return 0;
    }
    if (hi == 0x30u) {
        // FOD-only release while a normal contact remains active does not lift fingers.
        if (e[1] == 0xb5u && st->active_mask != 0u) return 0;
        const unsigned tid = (unsigned)((e[1] >> 4) & 0x0fu);
        if (tid < NUWA_FTM5_MAX_SLOTS) {
            const uint32_t bit = 1u << tid;
            if (st->active_mask & bit) {
                st->active_mask &= ~bit;
                return 1;
            }
        }
        return 0;
    }
    return 0;
}

// Clear all active slots (e.g. before display sleep or controller reset). Returns 1 if any contact was active.
static inline int nuwa_ftm5_clear_contacts(struct nuwa_ftm5_state *st) {
    if (!st || st->active_mask == 0u) return 0;
    st->active_mask = 0u;
    return 1;
}

static inline int nuwa_ftm5_chip_id_ok(uint8_t id0) {
    return id0 == (uint8_t)NUWA_FTM5_CHIP_ID_0;
}

static inline void nuwa_ftm5_watchdog_reset(struct nuwa_ftm5_watchdog *wd, uint32_t cooldown) {
    if (!wd) return;
    wd->health_ticks = 0u;
    wd->empty_irq_reads = 0u;
    wd->cooldown_ticks = cooldown;
}

// Advance awake watchdog by one poll tick. Returns:
//   0 = no action, 1 = lightweight chip-ID health check, 2 = stuck-IRQ force re-arm/recovery.
static inline int nuwa_ftm5_watchdog_tick(struct nuwa_ftm5_watchdog *wd, int has_active, int got_event, int irq_low_empty) {
    if (!wd) return 0;
    if (wd->cooldown_ticks > 0u) --wd->cooldown_ticks;
    if (got_event || has_active) {
        wd->health_ticks = 0u;
        wd->empty_irq_reads = 0u;
        return 0;
    }
    if (irq_low_empty) {
        if (++wd->empty_irq_reads >= (uint32_t)NUWA_FTM5_STUCK_IRQ_LIMIT && wd->cooldown_ticks == 0u) {
            nuwa_ftm5_watchdog_reset(wd, (uint32_t)NUWA_FTM5_RECOVER_COOLDOWN);
            return 2;
        }
    } else {
        wd->empty_irq_reads = 0u;
    }
    if (++wd->health_ticks >= (uint32_t)NUWA_FTM5_HEALTH_IDLE_TICKS && wd->cooldown_ticks == 0u) {
        wd->health_ticks = 0u;
        return 1;
    }
    return 0;
}

static inline void nuwa_ftm5_irq_guard_reset(struct nuwa_ftm5_irq_guard *g) {
    if (!g) return;
    memset(g, 0, sizeof(*g));
}

// Guard against stuck level-low IRQ storms on GPIO 25.
static inline enum nuwa_ftm5_irq_action nuwa_ftm5_irq_guard_step(
    struct nuwa_ftm5_irq_guard *g, int got_event, int irq_still_low, uint64_t now_ns) {
    if (!g) return NUWA_FTM5_IRQ_REARM;
    if (g->irq_tripped) return NUWA_FTM5_IRQ_FALLBACK_POLL;
    if (got_event || !irq_still_low) {
        g->empty_streak = 0u;
        g->consec_recover_fails = 0u;
        return NUWA_FTM5_IRQ_REARM;
    }
    ++g->total_empty_wakes;
    ++g->empty_streak;
    if (g->empty_streak < 4u) return NUWA_FTM5_IRQ_BACKOFF;
    if (g->cooldown_until_ns != 0u && now_ns < g->cooldown_until_ns) return NUWA_FTM5_IRQ_BACKOFF;
    if (++g->consec_recover_fails >= 3u) {
        g->irq_tripped = 1u;
        ++g->total_storm_trips;
        return NUWA_FTM5_IRQ_FALLBACK_POLL;
    }
    g->empty_streak = 0u;
    g->cooldown_until_ns = now_ns + 2000000000ull; /* 2s cooldown between recoveries */
    ++g->total_recoveries;
    return NUWA_FTM5_IRQ_RECOVER;
}

// Pack active slots into contiguous arrays using 1-based tracking IDs (1..10).
static inline unsigned nuwa_ftm5_pack(const struct nuwa_ftm5_state *st, int *ids, int *xs, int *ys, unsigned max_out) {
    unsigned n = 0;
    for (unsigned tid = 0; tid < NUWA_FTM5_MAX_SLOTS && n < max_out; ++tid) {
        if (st->active_mask & (1u << tid)) {
            ids[n] = (int)(tid + 1u);
            xs[n] = st->slot_x[tid];
            ys[n] = st->slot_y[tid];
            ++n;
        }
    }
    return n;
}

// Pack native panel coordinates [0..1440) x [0..3200) for tap-to-wake logic.
static inline unsigned nuwa_ftm5_pack_raw(const struct nuwa_ftm5_state *st, int *ids, int *xs, int *ys, unsigned max_out) {
    unsigned n = 0;
    for (unsigned tid = 0; tid < NUWA_FTM5_MAX_SLOTS && n < max_out; ++tid) {
        if (st->active_mask & (1u << tid)) {
            ids[n] = (int)(tid + 1u);
            xs[n] = st->slot_raw_x[tid];
            ys[n] = st->slot_raw_y[tid];
            ++n;
        }
    }
    return n;
}

// Pack extended contact state including super-res coordinates, 6-bit major/minor, and palm flag.
static inline unsigned nuwa_ftm5_pack_ext(const struct nuwa_ftm5_state *st,
                                          int *ids, int *xs, int *ys,
                                          int *super_xs, int *super_ys,
                                          uint8_t *majors, uint8_t *minors, uint8_t *palms,
                                          unsigned max_out) {
    unsigned n = 0;
    for (unsigned tid = 0; tid < NUWA_FTM5_MAX_SLOTS && n < max_out; ++tid) {
        if (st->active_mask & (1u << tid)) {
            if (ids) ids[n] = (int)(tid + 1u);
            if (xs) xs[n] = st->slot_x[tid];
            if (ys) ys[n] = st->slot_y[tid];
            if (super_xs) super_xs[n] = (int)st->slot_super_x[tid];
            if (super_ys) super_ys[n] = (int)st->slot_super_y[tid];
            if (majors) majors[n] = st->slot_major[tid];
            if (minors) minors[n] = st->slot_minor[tid];
            if (palms) palms[n] = (st->slot_type[tid] == 4u) ? 1u : 0u;
            ++n;
        }
    }
    return n;
}

#endif
