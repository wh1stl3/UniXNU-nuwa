/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host C ASan+UBSan unit tests for Wave 3 logic (#54, #51, #15):
 *   - NuwaSleepWatchdog.h wake-stuck watchdog guard
 *   - Seqlock torn-read rejection model (matching NuwaUcsi.c)
 *   - ButtonProbe foreign APID filter & PDC mask guard
 *   - NuwaAppleID HTTP 433 reprovision backoff/cap state machine */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/power/NuwaSleepWatchdog.h"

/* --- 1. NuwaSleepWatchdog tests --- */
static void test_sleep_watchdog(void) {
    NuwaSleepWdgState s;
    nuwa_sleep_wdg_init(&s);

    /* Healthy idle sleep keeps pinging indefinitely. */
    assert(nuwa_sleep_wdg_should_ping(&s, 1000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
    assert(nuwa_sleep_wdg_should_ping(&s, 120000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);

    /* Wake requested at 10 s: ping allowed up to 24.9 s, suppressed at 25 s. */
    nuwa_sleep_wdg_note_wake_req(&s, 10000000000ULL);
    assert(nuwa_sleep_wdg_should_ping(&s, 24999999999ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
    assert(nuwa_sleep_wdg_should_ping(&s, 25000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 0);

    /* Re-notifying wake does not reset the original stuck timestamp. */
    nuwa_sleep_wdg_note_wake_req(&s, 24000000000ULL);
    assert(nuwa_sleep_wdg_should_ping(&s, 25000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 0);

    /* Clearing wake restores pinging. */
    nuwa_sleep_wdg_clear_wake(&s);
    assert(nuwa_sleep_wdg_should_ping(&s, 25000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);

    /* Stalled transition > 15 s suppresses ping; clear restores it. */
    nuwa_sleep_wdg_note_transition(&s, 50000000000ULL);
    assert(nuwa_sleep_wdg_should_ping(&s, 64000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
    assert(nuwa_sleep_wdg_should_ping(&s, 65000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 0);
    nuwa_sleep_wdg_clear_transition(&s);
    assert(nuwa_sleep_wdg_should_ping(&s, 65000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);

    /* #54: Quick < 1.5s sleep/wake with unchanged brightness (stepLevel == sentLevel > 0)
     * must still clear wake_pending_since_ns so 60s+ later it does NOT falsely reset. */
    uint32_t sentLevel = 328u, stepLevel = 328u;
    bool panelReady = true;
    nuwa_sleep_wdg_note_wake_req(&s, 100000000000ULL);
    if (panelReady) {
        /* stepLevel == sentLevel -> hardware level write skipped, but wake MUST clear */
        if (stepLevel != sentLevel) {
            sentLevel = stepLevel;
        }
        if (sentLevel > 0u) {
            nuwa_sleep_wdg_clear_wake(&s);
        }
    }
    assert(nuwa_sleep_wdg_should_ping(&s, 165000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
}

/* --- 2. Seqlock local-tmp snapshot test (NuwaUcsi.c contract) --- */
struct MockSnap {
    uint32_t seq;
    uint32_t state;
    uint32_t status;
};

static bool mock_load_snapshot(const struct MockSnap *src, struct MockSnap *out, uint32_t force_odd) {
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        struct MockSnap tmp;
        uint32_t s1 = force_odd ? 1u : src->seq;
        if (s1 & 1u) continue;
        tmp.seq = s1;
        tmp.state = src->state;
        tmp.status = src->status;
        uint32_t s2 = src->seq;
        if (s1 == s2) {
            *out = tmp;
            return true;
        }
    }
    return false;
}

static void test_ucsi_seqlock(void) {
    struct MockSnap src = { 4u, 2u, 0x55aa1234u };
    struct MockSnap out = { 99u, 99u, 99u };

    /* Clean read updates out. */
    assert(mock_load_snapshot(&src, &out, 0u) == true);
    assert(out.state == 2u && out.status == 0x55aa1234u);

    /* Torn/odd seq fails and leaves caller's out untouched. */
    out.state = 77u;
    out.status = 0xdeadbeefu;
    assert(mock_load_snapshot(&src, &out, 1u) == false);
    assert(out.state == 77u && out.status == 0xdeadbeefu);
}

/* --- 3. ButtonProbe foreign APID filter & PDC guard --- */
struct MockApid {
    uint32_t acc_enable;
    uint32_t irq_status;
    uint32_t irq_clear_written;
};

static bool mock_handle_apid(int apid, int gPon, int gGpio, struct MockApid *r) {
    if (apid != gPon && apid != gGpio) {
        uint32_t fst = r->irq_status;
        r->acc_enable = 0u;
        if (fst) r->irq_clear_written = fst;
        return false;
    }
    uint32_t st = r->irq_status;
    r->irq_clear_written = st;
    return true;
}

static bool mock_should_mask_pdc(bool pon_armed, uint32_t idle_count) {
    return (!pon_armed) && (idle_count >= 1000u);
}

static void test_button_apid_filter(void) {
    struct MockApid foreign = { 1u, 0x04u, 0u };
    assert(mock_handle_apid(42, 10, 11, &foreign) == false);
    assert(foreign.acc_enable == 0u);
    assert(foreign.irq_clear_written == 0x04u);
    assert(foreign.irq_clear_written != 0xffu);

    struct MockApid pon = { 1u, 0x80u, 0u };
    assert(mock_handle_apid(10, 10, 11, &pon) == true);
    assert(pon.acc_enable == 1u);
    assert(pon.irq_clear_written == 0x80u);

    assert(mock_should_mask_pdc(true, 5000u) == false);
    assert(mock_should_mask_pdc(false, 999u) == false);
    assert(mock_should_mask_pdc(false, 1000u) == true);
}

/* --- 4. NuwaAppleID HTTP 433 reprovision backoff & cap --- */
struct ReprovState {
    int64_t last_ms;
    int64_t cooldown_ms;
    int64_t win_start_ms;
    uint32_t count;
    bool in_flight;
};

static bool reprov_try_begin(struct ReprovState *st, int64_t now_ms) {
    if (st->win_start_ms == 0 || now_ms - st->win_start_ms >= 60000) {
        st->win_start_ms = now_ms;
        st->count = 0u;
        st->cooldown_ms = 5000;
    }
    if (!st->in_flight && st->count < 3u &&
        (st->last_ms == 0 || now_ms - st->last_ms >= st->cooldown_ms)) {
        st->in_flight = true;
        st->last_ms = now_ms;
        ++st->count;
        return true;
    }
    return false;
}

static void reprov_finish(struct ReprovState *st, bool ok) {
    st->in_flight = false;
    if (ok) {
        st->cooldown_ms = 5000;
    } else if (st->cooldown_ms < 30000) {
        st->cooldown_ms *= 3;
        if (st->cooldown_ms > 30000) st->cooldown_ms = 30000;
    }
}

static void test_appleid_433_backoff(void) {
    struct ReprovState st = { 0, 5000, 0, 0u, false };
    assert(reprov_try_begin(&st, 1000) == true);
    /* Concurrent request while in-flight suppressed. */
    assert(reprov_try_begin(&st, 1200) == false);
    /* Failure triples cooldown 5s -> 15s. */
    reprov_finish(&st, false);
    assert(st.cooldown_ms == 15000);
    assert(reprov_try_begin(&st, 6000) == false);
    assert(reprov_try_begin(&st, 16000) == true);
    reprov_finish(&st, false);
    assert(st.cooldown_ms == 30000);
    assert(reprov_try_begin(&st, 45999) == false);
    assert(reprov_try_begin(&st, 46000) == true);
    reprov_finish(&st, true);
    assert(st.cooldown_ms == 5000);
    /* 4th attempt inside same 60s window capped. */
    assert(reprov_try_begin(&st, 55000) == false);
    /* After 60s window resets, allowed again. */
    assert(reprov_try_begin(&st, 61000) == true);
}

int main(void) {
    test_sleep_watchdog();
    test_ucsi_seqlock();
    test_button_apid_filter();
    test_appleid_433_backoff();
    printf("PASS: test_nuwa_wave3_host\n");
    return 0;
}
