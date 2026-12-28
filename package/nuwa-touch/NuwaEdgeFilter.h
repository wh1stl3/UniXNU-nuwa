/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* OEM-grade curved-edge palm rejection & multi-slot state machine for nuwa (14400x32000 FTS).
 *
 * Features:
 *   1. Zoned edge classification:
 *        - INTERIOR   : passes immediately
 *        - EXEMPT     : bottom keyboard/home-bar (y >= 21000) and top status/CC corners (y < 1400)
 *        - INNER_EDGE : soft guard (8..18 px from bezel), releases on inward swipe or quick tap
 *        - DEAD_BEZEL : hard grip guard (outer 8 px curved bezel), releases on inward edge-back swipe
 *   2. Per-slot independent state machine (up to NUWA_EDGE_MAX_SLOTS = 10 simultaneous fingers).
 *   3. Multi-finger concurrency: bezel palm grip on one slot never blocks an interior finger on another;
 *      promoting an interior finger cancels pending lift-up tap replay on held grip slots.
 *   4. Lift-up replay of falsely blocked taps: a brief edge contact released cleanly without drifting
 *      into a palm/vertical slide replays a synthetic quick tap at (start_x, start_y).
 *
 * Pure C, allocation-free, kernel & host ASan/UBSan safe.
 */
#ifndef NUWA_EDGE_FILTER_H
#define NUWA_EDGE_FILTER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_EDGE_BEZEL_X_MAX      14400
#define NUWA_EDGE_STRIP_PX         80     /* outer 8 physical px on left/right curved bezel */
#define NUWA_EDGE_INNER_PX         180    /* soft inner guard band (8..18 px from bezel) */
#define NUWA_EDGE_TOP_EXEMPT_Y     1400   /* exempt top status bar / CC / NC pull-down */
#define NUWA_EDGE_KBD_Y_START      21000  /* bottom keyboard / grip zone (area/palm gated) */
#define NUWA_EDGE_HOME_BAR_Y_START 30600  /* centered Home bar indicator zone */
#define NUWA_EDGE_KBD_DEAD_PX      90     /* narrow outer 9 px curved glass in keyboard Y zone */
#define NUWA_EDGE_KBD_GUARD_PX     260    /* 9..26 px side-grip band gated by palm/area */
#define NUWA_EDGE_KBD_PALM_MAJOR   14u    /* FTM5 6-bit major >= 14 (~14 mm) in keyboard guard band */
#define NUWA_EDGE_KBD_PALM_AREA    120u   /* major*minor >= 120 in keyboard guard band */
#define NUWA_EDGE_PALM_MAJOR       16u    /* FTM5 6-bit major >= 16 (~16 mm) anywhere mid-screen */
#define NUWA_EDGE_PALM_AREA        180u   /* major*minor >= 180 anywhere mid-screen */
#define NUWA_EDGE_SWIPE_DX         120    /* 12 px inward horizontal move releases bezel edge-back */
#define NUWA_EDGE_INNER_SWIPE_DX   90     /* 9 px inward horizontal move releases inner-edge */
#define NUWA_EDGE_TAP_MAX_MS       220u   /* max duration for lift-up replay of blocked tap */
#define NUWA_EDGE_TAP_MAX_DRIFT    60     /* max drift (raw units) for dead-bezel tap replay */
#define NUWA_EDGE_INNER_TAP_DRIFT  80     /* max drift (raw units) for inner-edge tap replay */
#define NUWA_EDGE_PALM_LOCK_DY     200    /* vertical slide along bezel locks slot as palm */
#define NUWA_EDGE_MAX_SLOTS        10u

enum nuwa_edge_zone {
    NUWA_EDGE_ZONE_INTERIOR   = 0,
    NUWA_EDGE_ZONE_EXEMPT     = 1,
    NUWA_EDGE_ZONE_INNER_EDGE = 2,
    NUWA_EDGE_ZONE_DEAD_BEZEL = 3,
    NUWA_EDGE_ZONE_KBD_GUARD  = 4,
};

enum nuwa_edge_slot_state {
    NUWA_EDGE_SLOT_IDLE            = 0,
    NUWA_EDGE_SLOT_SUPPRESSED_DEAD = 1,
    NUWA_EDGE_SLOT_SUPPRESSED_INNER = 2,
    NUWA_EDGE_SLOT_ACTIVE          = 3,
    NUWA_EDGE_SLOT_PALM_LOCKED     = 4,
};

enum nuwa_edge_action_kind {
    NUWA_EDGE_ACT_NONE       = 0,
    NUWA_EDGE_ACT_CONTACT    = 1, /* report pts[index] down/move */
    NUWA_EDGE_ACT_UP         = 2, /* report lift-up (no contact active) */
    NUWA_EDGE_ACT_REPLAY_TAP = 3, /* emit short synthetic tap at (replay_x, replay_y, replay_id) */
};

struct nuwa_edge_point {
    int x;
    int y;
    uint8_t id;
    uint8_t major;
    uint8_t minor;
    uint8_t palm;
};

struct nuwa_edge_slot {
    uint8_t state;
    uint8_t id;
    bool seen;
    bool promoted_other;
    bool from_left;
    int start_x;
    int start_y;
    int last_x;
    int last_y;
    int max_dx;
    int max_dy;
    uint64_t start_ms;
};

struct nuwa_edge_filter_state {
    /* Legacy fields retained for zero-initializer compatibility with existing callers. */
    bool palm_suppressed;
    int palm_start_x;
    /* OEM per-slot state machine. */
    struct nuwa_edge_slot slots[NUWA_EDGE_MAX_SLOTS];
    uint64_t fallback_ms;
    bool initialized;
    /* Counters for host/live diagnostics. */
    uint32_t suppressed_events;
    uint32_t palm_locks;
    uint32_t swipe_releases;
    uint32_t replayed_taps;
};

struct nuwa_edge_decision {
    enum nuwa_edge_action_kind action;
    int index;           /* valid when action == NUWA_EDGE_ACT_CONTACT */
    int replay_x;        /* valid when action == NUWA_EDGE_ACT_REPLAY_TAP */
    int replay_y;
    uint8_t replay_id;
};

struct nuwa_edge_multi_decision {
    unsigned active_count;
    int active_indices[NUWA_EDGE_MAX_SLOTS];
    uint32_t anchor_mask;      /* indexed by pt index in pts[]; emit (anchor_x, anchor_y) before pt */
    int anchor_x[NUWA_EDGE_MAX_SLOTS];
    int anchor_y[NUWA_EDGE_MAX_SLOTS];
    uint32_t palm_cancel_mask; /* indexed by pt index in pts[]; emit one TouchValid=0 cancel frame */
    bool has_replay_tap;
    int replay_x;
    int replay_y;
    uint8_t replay_id;
};

/* Map FTM5 6-bit axis length (0..63, ~1 mm/LSB) to HID 8-bit logical value (0..255, 0.2 mm/LSB).
 * raw6==0 (unknown/synthetic) defaults to 40 (8.0 mm diameter -> ~24.5 pt UITouch.majorRadius). */
static inline uint8_t nuwa_ftm5_major_to_hid_u8(uint8_t raw6) {
    if (raw6 == 0u) return 40u;
    uint32_t v = (uint32_t)raw6 * 5u;
    return (v > 255u) ? 255u : (uint8_t)v;
}

static inline int nuwa_edge_abs(int v) {
    return v < 0 ? -v : v;
}

static inline enum nuwa_edge_zone nuwa_edge_classify(int rx, int ry) {
    if (ry < NUWA_EDGE_TOP_EXEMPT_Y) {
        return NUWA_EDGE_ZONE_EXEMPT;
    }
    if (ry >= NUWA_EDGE_HOME_BAR_Y_START && rx >= NUWA_EDGE_INNER_PX &&
        rx <= (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_INNER_PX)) {
        return NUWA_EDGE_ZONE_EXEMPT;
    }
    if (ry >= NUWA_EDGE_KBD_Y_START) {
        if (rx < NUWA_EDGE_KBD_DEAD_PX || rx > (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_KBD_DEAD_PX)) {
            return NUWA_EDGE_ZONE_DEAD_BEZEL;
        }
        if (rx < NUWA_EDGE_KBD_GUARD_PX || rx > (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_KBD_GUARD_PX)) {
            return NUWA_EDGE_ZONE_KBD_GUARD;
        }
        return NUWA_EDGE_ZONE_INTERIOR;
    }
    if (rx < NUWA_EDGE_STRIP_PX || rx > (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_STRIP_PX)) {
        return NUWA_EDGE_ZONE_DEAD_BEZEL;
    }
    if (rx < NUWA_EDGE_INNER_PX || rx > (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_INNER_PX)) {
        return NUWA_EDGE_ZONE_INNER_EDGE;
    }
    return NUWA_EDGE_ZONE_INTERIOR;
}

static inline bool nuwa_edge_is_palm_contact(const struct nuwa_edge_point *pt,
                                             enum nuwa_edge_zone zone,
                                             uint8_t kbd_palm_major) {
    if (!pt) return false;
    if (pt->palm != 0u) return true;
    const uint32_t area = (uint32_t)pt->major * (uint32_t)pt->minor;
    if (zone == NUWA_EDGE_ZONE_KBD_GUARD) {
        const uint8_t thr = kbd_palm_major ? kbd_palm_major : (uint8_t)NUWA_EDGE_KBD_PALM_MAJOR;
        return (pt->major >= thr) || (area >= NUWA_EDGE_KBD_PALM_AREA);
    }
    if (zone == NUWA_EDGE_ZONE_DEAD_BEZEL || zone == NUWA_EDGE_ZONE_INNER_EDGE) {
        return (pt->major >= NUWA_EDGE_PALM_MAJOR) || (area >= NUWA_EDGE_PALM_AREA);
    }
    return false;
}

static inline bool nuwa_edge_is_bezel(int rx, int ry) {
    return nuwa_edge_classify(rx, ry) == NUWA_EDGE_ZONE_DEAD_BEZEL;
}

static inline void nuwa_edge_filter_init(struct nuwa_edge_filter_state *st) {
    if (!st) return;
    st->palm_suppressed = false;
    st->palm_start_x = 0;
    for (unsigned i = 0u; i < NUWA_EDGE_MAX_SLOTS; ++i) {
        st->slots[i].state = NUWA_EDGE_SLOT_IDLE;
        st->slots[i].id = (uint8_t)i;
        st->slots[i].seen = false;
        st->slots[i].promoted_other = false;
        st->slots[i].from_left = false;
        st->slots[i].start_x = 0;
        st->slots[i].start_y = 0;
        st->slots[i].last_x = 0;
        st->slots[i].last_y = 0;
        st->slots[i].max_dx = 0;
        st->slots[i].max_dy = 0;
        st->slots[i].start_ms = 0u;
    }
    st->fallback_ms = 0u;
    st->initialized = true;
    st->suppressed_events = 0u;
    st->palm_locks = 0u;
    st->swipe_releases = 0u;
    st->replayed_taps = 0u;
}

static inline void nuwa_edge_mark_other_promoted(struct nuwa_edge_filter_state *st, unsigned active_slot) {
    for (unsigned i = 0u; i < NUWA_EDGE_MAX_SLOTS; ++i) {
        if (i == active_slot) continue;
        if (st->slots[i].state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD ||
            st->slots[i].state == NUWA_EDGE_SLOT_SUPPRESSED_INNER) {
            st->slots[i].promoted_other = true;
        }
    }
}

static inline struct nuwa_edge_multi_decision nuwa_edge_filter_step_multi(
    struct nuwa_edge_filter_state *st,
    bool hid_down,
    const struct nuwa_edge_point *pts,
    unsigned n,
    uint64_t now_ms,
    uint8_t kbd_palm_major) {
    struct nuwa_edge_multi_decision out;
    out.active_count = 0u;
    out.anchor_mask = 0u;
    out.palm_cancel_mask = 0u;
    out.has_replay_tap = false;
    out.replay_x = 0;
    out.replay_y = 0;
    out.replay_id = 0u;
    for (unsigned i = 0u; i < NUWA_EDGE_MAX_SLOTS; ++i) {
        out.active_indices[i] = -1;
        out.anchor_x[i] = 0;
        out.anchor_y[i] = 0;
    }
    if (!st) return out;
    if (!st->initialized) nuwa_edge_filter_init(st);

    for (unsigned i = 0u; i < NUWA_EDGE_MAX_SLOTS; ++i) {
        st->slots[i].seen = false;
    }

    if (pts && n > 0u) {
        for (unsigned i = 0u; i < n && i < NUWA_EDGE_MAX_SLOTS; ++i) {
            const unsigned sid = (unsigned)pts[i].id;
            if (sid >= NUWA_EDGE_MAX_SLOTS) continue;
            struct nuwa_edge_slot *sl = &st->slots[sid];
            sl->seen = true;

            const enum nuwa_edge_zone zone = nuwa_edge_classify(pts[i].x, pts[i].y);
            const bool is_palm = nuwa_edge_is_palm_contact(&pts[i], zone, kbd_palm_major);
            if (sl->state == NUWA_EDGE_SLOT_IDLE) {
                sl->id = pts[i].id;
                sl->start_x = pts[i].x;
                sl->start_y = pts[i].y;
                sl->last_x = pts[i].x;
                sl->last_y = pts[i].y;
                sl->max_dx = 0;
                sl->max_dy = 0;
                sl->start_ms = now_ms;
                sl->promoted_other = false;
                sl->from_left = (pts[i].x < (NUWA_EDGE_BEZEL_X_MAX / 2));

                if (pts[i].palm != 0u || is_palm) {
                    sl->state = NUWA_EDGE_SLOT_PALM_LOCKED;
                    ++st->palm_locks;
                } else if (zone == NUWA_EDGE_ZONE_DEAD_BEZEL) {
                    sl->state = NUWA_EDGE_SLOT_SUPPRESSED_DEAD;
                } else if (zone == NUWA_EDGE_ZONE_INNER_EDGE && !hid_down) {
                    sl->state = NUWA_EDGE_SLOT_SUPPRESSED_INNER;
                } else {
                    sl->state = NUWA_EDGE_SLOT_ACTIVE;
                }
            } else {
                const int dx = nuwa_edge_abs(pts[i].x - sl->start_x);
                const int dy = nuwa_edge_abs(pts[i].y - sl->start_y);
                const int inward = sl->from_left ? (pts[i].x - sl->start_x) : (sl->start_x - pts[i].x);
                if (dx > sl->max_dx) sl->max_dx = dx;
                if (dy > sl->max_dy) sl->max_dy = dy;
                sl->last_x = pts[i].x;
                sl->last_y = pts[i].y;

                if (sl->state == NUWA_EDGE_SLOT_ACTIVE) {
                    if (is_palm && (zone == NUWA_EDGE_ZONE_KBD_GUARD ||
                                    zone == NUWA_EDGE_ZONE_DEAD_BEZEL ||
                                    zone == NUWA_EDGE_ZONE_INNER_EDGE)) {
                        sl->state = NUWA_EDGE_SLOT_PALM_LOCKED;
                        out.palm_cancel_mask |= (1u << i);
                        ++st->palm_locks;
                    }
                } else if (sl->state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD ||
                           sl->state == NUWA_EDGE_SLOT_SUPPRESSED_INNER) {
                    const int swipe_thresh = (sl->state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD)
                        ? NUWA_EDGE_SWIPE_DX : NUWA_EDGE_INNER_SWIPE_DX;
                    if (is_palm || (sl->max_dy >= NUWA_EDGE_PALM_LOCK_DY && inward < swipe_thresh)) {
                        sl->state = NUWA_EDGE_SLOT_PALM_LOCKED;
                        ++st->palm_locks;
                    } else if (inward >= swipe_thresh && (inward >= dy || zone == NUWA_EDGE_ZONE_INTERIOR)) {
                        sl->state = NUWA_EDGE_SLOT_ACTIVE;
                        out.anchor_mask |= (1u << i);
                        out.anchor_x[i] = sl->start_x;
                        out.anchor_y[i] = sl->start_y;
                        ++st->swipe_releases;
                    } else if (zone == NUWA_EDGE_ZONE_EXEMPT) {
                        sl->state = NUWA_EDGE_SLOT_ACTIVE;
                        ++st->swipe_releases;
                    }
                }
            }

            if (sl->state == NUWA_EDGE_SLOT_ACTIVE && out.active_count < NUWA_EDGE_MAX_SLOTS) {
                out.active_indices[out.active_count++] = (int)i;
                nuwa_edge_mark_other_promoted(st, sid);
            }
        }
    }

    for (unsigned i = 0u; i < NUWA_EDGE_MAX_SLOTS; ++i) {
        struct nuwa_edge_slot *sl = &st->slots[i];
        if (sl->state == NUWA_EDGE_SLOT_IDLE || sl->seen) continue;
        const bool eligible_state = (sl->state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD ||
                                     sl->state == NUWA_EDGE_SLOT_SUPPRESSED_INNER);
        const int max_drift = (sl->state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD)
            ? NUWA_EDGE_TAP_MAX_DRIFT : NUWA_EDGE_INNER_TAP_DRIFT;
        const uint64_t dur = (now_ms >= sl->start_ms) ? (now_ms - sl->start_ms) : (NUWA_EDGE_TAP_MAX_MS + 1u);
        if (!out.has_replay_tap && out.active_count == 0u && !hid_down && eligible_state && !sl->promoted_other &&
            dur <= NUWA_EDGE_TAP_MAX_MS && sl->max_dx <= max_drift && sl->max_dy <= max_drift) {
            out.has_replay_tap = true;
            out.replay_x = sl->start_x;
            out.replay_y = sl->start_y;
            out.replay_id = sl->id;
        }
        sl->state = NUWA_EDGE_SLOT_IDLE;
        sl->promoted_other = false;
        sl->max_dx = 0;
        sl->max_dy = 0;
    }

    if (out.active_count > 0u) {
        st->palm_suppressed = false;
        return out;
    }
    if (out.has_replay_tap) {
        ++st->replayed_taps;
        st->palm_suppressed = false;
        return out;
    }
    if (pts && n > 0u) {
        st->palm_suppressed = true;
        st->palm_start_x = pts[0].x;
        ++st->suppressed_events;
        return out;
    }
    st->palm_suppressed = false;
    return out;
}

static inline struct nuwa_edge_decision nuwa_edge_filter_step(struct nuwa_edge_filter_state *st,
                                                              bool hid_down,
                                                              const struct nuwa_edge_point *pts,
                                                              unsigned n,
                                                              uint64_t now_ms) {
    struct nuwa_edge_decision dec = {NUWA_EDGE_ACT_NONE, -1, 0, 0, 0u};
    if (!st) return dec;
    const struct nuwa_edge_multi_decision md =
        nuwa_edge_filter_step_multi(st, hid_down, pts, n, now_ms, (uint8_t)NUWA_EDGE_KBD_PALM_MAJOR);
    if (md.active_count > 0u) {
        dec.action = NUWA_EDGE_ACT_CONTACT;
        dec.index = md.active_indices[0];
        return dec;
    }
    if (md.has_replay_tap) {
        dec.action = NUWA_EDGE_ACT_REPLAY_TAP;
        dec.replay_x = md.replay_x;
        dec.replay_y = md.replay_y;
        dec.replay_id = md.replay_id;
        return dec;
    }
    if (pts && n > 0u) {
        dec.action = NUWA_EDGE_ACT_NONE;
        return dec;
    }
    dec.action = hid_down ? NUWA_EDGE_ACT_UP : NUWA_EDGE_ACT_NONE;
    return dec;
}

/* Backward-compatible wrapper returning contact index [0..n-1] or -1 when suppressed. */
static inline int nuwa_edge_filter_select(struct nuwa_edge_filter_state *st,
                                          bool hid_down,
                                          const struct nuwa_edge_point *pts,
                                          unsigned n) {
    if (!st) return -1;
    st->fallback_ms += 10u;
    const struct nuwa_edge_decision dec = nuwa_edge_filter_step(st, hid_down, pts, n, st->fallback_ms);
    return (dec.action == NUWA_EDGE_ACT_CONTACT) ? dec.index : -1;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_EDGE_FILTER_H */
