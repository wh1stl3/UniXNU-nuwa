/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C curved-edge palm rejection & multi-finger promotion filter for nuwa (14400x32000 FTS). */
#ifndef NUWA_EDGE_FILTER_H
#define NUWA_EDGE_FILTER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_EDGE_BEZEL_X_MAX   14400
#define NUWA_EDGE_STRIP_PX      80     /* outer 8 physical px on left/right curved bezel */
#define NUWA_EDGE_KBD_Y_START   21000  /* exempt bottom keyboard & home-bar area */
#define NUWA_EDGE_SWIPE_DX      120    /* 12 physical px inward move releases edge-back swipe */

struct nuwa_edge_point {
    int x;
    int y;
    uint8_t id;
};

struct nuwa_edge_filter_state {
    bool palm_suppressed;
    int palm_start_x;
};

static inline bool nuwa_edge_is_bezel(int rx, int ry) {
    return (ry < NUWA_EDGE_KBD_Y_START) &&
           (rx < NUWA_EDGE_STRIP_PX || rx > (NUWA_EDGE_BEZEL_X_MAX - NUWA_EDGE_STRIP_PX));
}

/* Returns index [0..n-1] of the contact to report, or -1 if all contacts are suppressed. */
static inline int nuwa_edge_filter_select(struct nuwa_edge_filter_state *st,
                                          bool hid_down,
                                          const struct nuwa_edge_point *pts,
                                          unsigned n) {
    if (!st || !pts || n == 0u) {
        if (st) st->palm_suppressed = false;
        return -1;
    }
    /* If primary contact is on the curved bezel and another finger is cleanly inside the display,
     * promote the active interior finger instead of blocking it behind a bezel grip. */
    if (nuwa_edge_is_bezel(pts[0].x, pts[0].y)) {
        for (unsigned i = 1u; i < n; ++i) {
            if (!nuwa_edge_is_bezel(pts[i].x, pts[i].y)) {
                st->palm_suppressed = false;
                return (int)i;
            }
        }
    }
    const bool in_edge = nuwa_edge_is_bezel(pts[0].x, pts[0].y);
    if (!hid_down) {
        if (in_edge && !st->palm_suppressed) {
            st->palm_suppressed = true;
            st->palm_start_x = pts[0].x;
        }
        if (st->palm_suppressed) {
            int dx = pts[0].x - st->palm_start_x;
            if (dx < 0) dx = -dx;
            if (dx < NUWA_EDGE_SWIPE_DX && in_edge) {
                return -1;
            }
            st->palm_suppressed = false;
        }
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_EDGE_FILTER_H */
