/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C Bluetooth power-off grace timer & IBS-coherent sleep policy (#68/#28).
 * Shared between BluetoothProbe.cpp and host ASan+UBSan unit tests. */
#ifndef NUWA_BT_LIFECYCLE_POLICY_H
#define NUWA_BT_LIFECYCLE_POLICY_H

#include <stdint.h>

#define NUWA_BT_CLOSE_GRACE_NS 1500000000ULL /* 1.5 s grace after active -> inactive */

typedef struct {
    uint64_t close_at_ns;
    uint32_t last_connect_count;
    int service_active;
} NuwaBtCloseState;

/* Clear any armed close timer when a power-on request arrives (even if already
 * powered) or when power is already off. */
static inline void nuwa_bt_close_on_power_cmd(NuwaBtCloseState *st,
                                              uint32_t cmd,
                                              int powered) {
    if (!st) return;
    if (cmd == 1u || !powered) {
        st->close_at_ns = 0u;
    }
}

/* Advance close-timer state machine. Returns 1 only when the controller should
 * be powered off after a quiet disconnect grace window with no new connection
 * or pending power command. */
static inline int nuwa_bt_close_step(NuwaBtCloseState *st,
                                     int powered,
                                     int active,
                                     uint32_t conn_count,
                                     uint32_t pending_cmd,
                                     uint64_t now_ns) {
    if (!st) return 0;
    if (!powered) {
        st->close_at_ns = 0u;
        st->service_active = 0;
        st->last_connect_count = conn_count;
        return 0;
    }
    if (conn_count != st->last_connect_count) {
        st->last_connect_count = conn_count;
        st->close_at_ns = 0u;
    }
    if (active != st->service_active) {
        st->service_active = active;
        st->close_at_ns = active ? 0u : (now_ns + NUWA_BT_CLOSE_GRACE_NS);
    }
    return (!active && st->close_at_ns != 0u && now_ns >= st->close_at_ns &&
            pending_cmd == 0u)
               ? 1
               : 0;
}

/* Compute worker sleep deadline without ever gating UART behind qbt_core's back
 * (preserves IBS invariant q->clock_on == !bt.gated). Once IBS has gated UART or
 * BT is powered off during sleep, suppress 1 Hz health updates and sleep at
 * UINT64_MAX (0 Hz). */
static inline uint64_t nuwa_bt_sleep_deadline_step(int want_sleep,
                                                   int powered,
                                                   int gated,
                                                   int *sleep_quiesced,
                                                   uint64_t qbt_dl,
                                                   uint64_t geni_dl,
                                                   uint64_t health_dl,
                                                   uint64_t close_at) {
    int quiesced = 0;
    if (want_sleep) {
        quiesced = (!powered || gated) ? 1 : 0;
    }
    if (sleep_quiesced) {
        *sleep_quiesced = quiesced;
    }
    if (quiesced) {
        return UINT64_MAX;
    }
    uint64_t dl = powered ? qbt_dl : UINT64_MAX;
    if (powered && !gated && geni_dl < dl) dl = geni_dl;
    if (health_dl < dl) dl = health_dl;
    if (close_at && close_at < dl) dl = close_at;
    return dl;
}

#endif /* NUWA_BT_LIFECYCLE_POLICY_H */
