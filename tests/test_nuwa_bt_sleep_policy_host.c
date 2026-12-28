/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host unit test (ASan+UBSan) for BT screen-off A2DP wake-race & #28 0 Hz sleep policy (#14/#28). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    int powered;
    int gated;
    int sleep_quiesced;
    int sleep_gated_by_us;
    uint32_t sleep_retries;
    uint64_t sleep_next_retry_ns;
} BtSleepState;

static uint64_t bt_sleep_step(BtSleepState *bt, int want_sleep, uint64_t t, int clock_off_rc, uint64_t qbt_dl, uint64_t health_dl)
{
    if (want_sleep && bt->sleep_quiesced && !bt->gated && bt->powered) {
        bt->sleep_quiesced = 0;
        bt->sleep_next_retry_ns = t + 250000000ULL;
    }
    if (want_sleep && !bt->sleep_quiesced) {
        if (!bt->powered || bt->gated) {
            bt->sleep_quiesced = 1;
            bt->sleep_next_retry_ns = 0u;
        } else if (bt->sleep_next_retry_ns == 0u || t >= bt->sleep_next_retry_ns) {
            if (clock_off_rc == 0) {
                bt->gated = 1;
                bt->sleep_gated_by_us = 1;
                bt->sleep_quiesced = 1;
                bt->sleep_next_retry_ns = 0u;
            } else {
                bt->sleep_retries++;
                bt->sleep_next_retry_ns = t + 250000000ULL;
            }
        }
    } else if (!want_sleep && (bt->sleep_quiesced || bt->sleep_next_retry_ns != 0u)) {
        bt->sleep_quiesced = 0;
        bt->sleep_next_retry_ns = 0u;
        if (bt->powered && bt->sleep_gated_by_us) {
            bt->sleep_gated_by_us = 0;
            if (bt->gated) bt->gated = 0;
        }
    }
    int deep = bt->sleep_quiesced && (!bt->powered || bt->gated);
    uint64_t dl = deep ? UINT64_MAX : (bt->powered ? qbt_dl : UINT64_MAX);
    if (!deep && health_dl < dl) dl = health_dl;
    if (want_sleep && !bt->sleep_quiesced && bt->sleep_next_retry_ns && bt->sleep_next_retry_ns < dl)
        dl = bt->sleep_next_retry_ns;
    return dl;
}

int main(void)
{
    BtSleepState bt = {1, 0, 0, 0, 0, 0};
    /* Idle screen-off converges immediately to 0 Hz UINT64_MAX */
    uint64_t dl = bt_sleep_step(&bt, 1, 1000000000ULL, 0, 1020000000ULL, 2000000000ULL);
    assert(bt.sleep_quiesced && bt.gated && dl == UINT64_MAX);

    /* Incoming A2DP TX wakes UART (gated=0 while sleep_quiesced was 1) -> must clear quiesced & keep qbt_deadline */
    bt.gated = 0;
    dl = bt_sleep_step(&bt, 1, 1010000000ULL, -16, 1020000000ULL, 2000000000ULL);
    assert(!bt.sleep_quiesced && dl == 1020000000ULL);

    /* Busy retries every 250ms and includes retry deadline */
    dl = bt_sleep_step(&bt, 1, 1300000000ULL, -16, 9000000000ULL, 9000000000ULL);
    assert(!bt.sleep_quiesced && bt.sleep_retries == 1u && dl == 1550000000ULL);

    /* Once A2DP drains, re-converges to 0 Hz UINT64_MAX */
    dl = bt_sleep_step(&bt, 1, 1600000000ULL, 0, 9000000000ULL, 9000000000ULL);
    assert(bt.sleep_quiesced && bt.gated && dl == UINT64_MAX);

    /* Screen-on resumes immediately */
    dl = bt_sleep_step(&bt, 0, 2000000000ULL, 0, 2010000000ULL, 3000000000ULL);
    assert(!bt.sleep_quiesced && !bt.gated && dl == 2010000000ULL);

    printf("TEST_NUWA_BT_SLEEP_POLICY PASS\n");
    return 0;
}
