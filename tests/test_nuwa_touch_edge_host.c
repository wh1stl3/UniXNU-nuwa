/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for nuwa FTM5 decoding, curved-edge palm rejection & multi-finger state machine (#35). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/NuwaFtm5Core.h"
#include "../package/nuwa-touch/NuwaEdgeFilter.h"

static void make_ev(uint8_t e[8], uint8_t kind, uint8_t tid, uint8_t ttype,
                    uint16_t rx, uint16_t ry, uint8_t major, uint8_t minor) {
    memset(e, 0, 8);
    e[0] = (uint8_t)((kind << 4) | ((major >> 2) & 0x0Cu));
    e[1] = (uint8_t)((tid << 4) | (ttype & 0x0Fu));
    e[2] = (uint8_t)(rx & 0xFFu);
    e[3] = (uint8_t)(rx >> 8);
    e[4] = (uint8_t)(ry & 0xFFu);
    e[5] = (uint8_t)(ry >> 8);
    e[6] = (uint8_t)(((major & 0x0Fu) << 4) | (minor & 0x0Fu));
    e[7] = (uint8_t)((minor & 0x30u) << 2);
}

int main(void) {
    /* 1. FTM5 major/minor/palm decoding + HID mapping */
    struct nuwa_ftm5_state fst;
    nuwa_ftm5_init(&fst, 1, 0, 0);
    uint8_t e[8];
    make_ev(e, 1u, 0u, 4u /* PALM */, 150u, 26000u, 53u, 42u);
    assert(nuwa_ftm5_process_event(&fst, e, NULL) == 1);
    int ids[10], xs[10], ys[10], sxs[10], sys[10];
    uint8_t maj[10], min[10], plm[10];
    assert(nuwa_ftm5_pack_ext(&fst, ids, xs, ys, sxs, sys, maj, min, plm, 10u) == 1u);
    assert(sxs[0] == 150 && sys[0] == 26000);
    assert(maj[0] == 53u && min[0] == 42u && plm[0] == 1u);
    assert(nuwa_ftm5_major_to_hid_u8(0u) == 40u);
    assert(nuwa_ftm5_major_to_hid_u8(8u) == 40u);   /* 8 mm -> ~24.5 pt UITouch.majorRadius */
    assert(nuwa_ftm5_major_to_hid_u8(24u) == 120u); /* 24 mm -> ~73.6 pt palm */
    assert(nuwa_ftm5_major_to_hid_u8(63u) == 255u);

    /* 2. Keyboard Y-zone palm rejection vs fingertip pass-through */
    struct nuwa_edge_filter_state st;
    nuwa_edge_filter_init(&st);
    /* Hardware palm in keyboard guard band -> locked, no replay */
    struct nuwa_edge_point palm = {150, 26000, 0u, 10u, 8u, 1u};
    struct nuwa_edge_multi_decision md = nuwa_edge_filter_step_multi(&st, false, &palm, 1u, 100u, 14u);
    assert(md.active_count == 0u);
    md = nuwa_edge_filter_step_multi(&st, false, NULL, 0u, 150u, 14u);
    assert(!md.has_replay_tap);

    /* Large area in keyboard guard band -> locked, no replay */
    struct nuwa_edge_point big = {200, 25000, 1u, 16u, 10u, 0u};
    md = nuwa_edge_filter_step_multi(&st, false, &big, 1u, 200u, 14u);
    assert(md.active_count == 0u);
    md = nuwa_edge_filter_step_multi(&st, false, NULL, 0u, 240u, 14u);
    assert(!md.has_replay_tap);

    /* Normal fingertip on inset Q / 123 / P / Backspace -> immediate ACTIVE */
    struct nuwa_edge_point tip = {340, 25000, 2u, 7u, 6u, 0u};
    md = nuwa_edge_filter_step_multi(&st, false, &tip, 1u, 300u, 14u);
    assert(md.active_count == 1u && md.active_indices[0] == 0);
    md = nuwa_edge_filter_step_multi(&st, true, NULL, 0u, 360u, 14u);
    assert(md.active_count == 0u);

    /* Narrow dead-bezel quick fingertip tap -> replayed cleanly once */
    struct nuwa_edge_point dtap = {60, 25000, 3u, 6u, 5u, 0u};
    md = nuwa_edge_filter_step_multi(&st, false, &dtap, 1u, 400u, 14u);
    assert(md.active_count == 0u);
    md = nuwa_edge_filter_step_multi(&st, false, NULL, 0u, 490u, 14u);
    assert(md.has_replay_tap && md.replay_x == 60 && md.replay_y == 25000);

    /* 3. Edge-back inward swipe emits anchor frame */
    nuwa_edge_filter_init(&st);
    struct nuwa_edge_point sw0 = {40, 15000, 0u, 7u, 6u, 0u};
    md = nuwa_edge_filter_step_multi(&st, false, &sw0, 1u, 500u, 14u);
    assert(md.active_count == 0u);
    struct nuwa_edge_point sw1 = {200, 15000, 0u, 7u, 6u, 0u};
    md = nuwa_edge_filter_step_multi(&st, false, &sw1, 1u, 530u, 14u);
    assert(md.active_count == 1u && (md.anchor_mask & 1u) != 0u);
    assert(md.anchor_x[0] == 40 && md.anchor_y[0] == 15000);
    md = nuwa_edge_filter_step_multi(&st, true, &sw1, 1u, 540u, 14u);
    assert(md.active_count == 1u && md.anchor_mask == 0u);

    /* 4. Multi-finger concurrency + mid-touch morph to palm cancels cleanly */
    nuwa_edge_filter_init(&st);
    struct nuwa_edge_point two[2] = {
        {4000, 15000, 0u, 7u, 6u, 0u},
        {8000, 15000, 1u, 7u, 6u, 0u},
    };
    md = nuwa_edge_filter_step_multi(&st, false, two, 2u, 600u, 14u);
    assert(md.active_count == 2u);
    struct nuwa_edge_point morph = {180, 25000, 2u, 7u, 6u, 0u};
    md = nuwa_edge_filter_step_multi(&st, true, &morph, 1u, 700u, 14u);
    assert(md.active_count == 1u);
    morph.palm = 1u;
    md = nuwa_edge_filter_step_multi(&st, true, &morph, 1u, 720u, 14u);
    assert(md.active_count == 0u && (md.palm_cancel_mask & 1u) != 0u);

    /* 5. Cross-lockscreen reset clears suppressed state */
    struct nuwa_edge_point held = {30, 16000, 5u, 7u, 6u, 0u};
    (void)nuwa_edge_filter_step_multi(&st, false, &held, 1u, 800u, 14u);
    nuwa_edge_filter_init(&st);
    md = nuwa_edge_filter_step_multi(&st, false, NULL, 0u, 820u, 14u);
    assert(!md.has_replay_tap && md.active_count == 0u);

    puts("TEST_NUWA_TOUCH_EDGE PASS");
    return 0;
}
