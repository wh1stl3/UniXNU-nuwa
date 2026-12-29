/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone UCSI 1.2/2.0 over PMIC GLINK (owner 32779) for Xiaomi 13 Pro (nuwa).
 * Exports the qcom_ucsi_* hooks consumed by ShengBattery.cpp plus COM3 telemetry.
 * Single-writer (ShengBattery IOWorkLoop) with lock-free seqlock snapshot for
 * cross-thread readers (nuwa_ucsi_status_row, qcom_ucsi_connection). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef KERNEL
extern int snprintf(char *str, size_t size, const char *format, ...);
#else
#include <stdio.h>
#endif

#include "NuwaUcsiCore.h"

struct NuwaUcsiSnapshot {
    int state;
    uint32_t version;
    int ready;
    int connected;
    uint8_t power_op_mode;
    uint8_t power_dir;
    int usb;
    int partner;
    int status_valid;
    uint32_t cci;
    uint32_t status;
    uint32_t changes;
    uint32_t errors;
    uint32_t connection_generation;
};

static struct QcomUcsi gUcsi;
static struct NuwaUcsiSnapshot gSnap;
static uint32_t gSnapSeq;
static int gVbus;
static uint32_t gRxMsgs;
static uint32_t gTxMsgs;
static uint32_t gNotifies;
static uint32_t gPollTicks;
static uint32_t gLastPollMs;

static void ucsi_publish_snapshot(void) {
    const uint32_t seq = __atomic_load_n(&gSnapSeq, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnapSeq, seq + 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&gSnap.state, gUcsi.state, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.version, gUcsi.version, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.ready, gUcsi.ready, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.connected, gUcsi.connected, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.power_op_mode, gUcsi.power_op_mode, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.power_dir, gUcsi.power_dir, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.usb, gUcsi.usb, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.partner, gUcsi.partner, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.status_valid, gUcsi.status_valid, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.cci, gUcsi.cci, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.status, gUcsi.status, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.changes, gUcsi.changes, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.errors, gUcsi.errors, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnap.connection_generation, gUcsi.connection_generation, __ATOMIC_RELAXED);
    __atomic_store_n(&gSnapSeq, seq + 2u, __ATOMIC_RELEASE);
}

static bool ucsi_load_snapshot(struct NuwaUcsiSnapshot *out) {
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        struct NuwaUcsiSnapshot tmp;
        const uint32_t s1 = __atomic_load_n(&gSnapSeq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) continue;
        tmp.state = __atomic_load_n(&gSnap.state, __ATOMIC_RELAXED);
        tmp.version = __atomic_load_n(&gSnap.version, __ATOMIC_RELAXED);
        tmp.ready = __atomic_load_n(&gSnap.ready, __ATOMIC_RELAXED);
        tmp.connected = __atomic_load_n(&gSnap.connected, __ATOMIC_RELAXED);
        tmp.power_op_mode = __atomic_load_n(&gSnap.power_op_mode, __ATOMIC_RELAXED);
        tmp.power_dir = __atomic_load_n(&gSnap.power_dir, __ATOMIC_RELAXED);
        tmp.usb = __atomic_load_n(&gSnap.usb, __ATOMIC_RELAXED);
        tmp.partner = __atomic_load_n(&gSnap.partner, __ATOMIC_RELAXED);
        tmp.status_valid = __atomic_load_n(&gSnap.status_valid, __ATOMIC_RELAXED);
        tmp.cci = __atomic_load_n(&gSnap.cci, __ATOMIC_RELAXED);
        tmp.status = __atomic_load_n(&gSnap.status, __ATOMIC_RELAXED);
        tmp.changes = __atomic_load_n(&gSnap.changes, __ATOMIC_RELAXED);
        tmp.errors = __atomic_load_n(&gSnap.errors, __ATOMIC_RELAXED);
        tmp.connection_generation = __atomic_load_n(&gSnap.connection_generation, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint32_t s2 = __atomic_load_n(&gSnapSeq, __ATOMIC_RELAXED);
        if (s1 == s2) {
            *out = tmp;
            return true;
        }
    }
    return false;
}

uint32_t qcom_ucsi_start(uint8_t *out) {
    if (!out) return 0u;
    const uint32_t n = ucsi_start(&gUcsi, out);
    if (n) __atomic_fetch_add(&gTxMsgs, 1u, __ATOMIC_RELAXED);
    ucsi_publish_snapshot();
    return n;
}

uint32_t qcom_ucsi_receive(const uint8_t *data, uint32_t length, uint8_t *out) {
    if (!data || !out) return 0u;
    __atomic_fetch_add(&gRxMsgs, 1u, __ATOMIC_RELAXED);
    if (length >= 12u && ucsi_get32(data) == QCOM_UCSI_OWNER && ucsi_get32(data + 8) == kUcsiOpNotify) {
        __atomic_fetch_add(&gNotifies, 1u, __ATOMIC_RELAXED);
    }
    const uint32_t n = ucsi_receive(&gUcsi, data, length, out);
    if (n) __atomic_fetch_add(&gTxMsgs, 1u, __ATOMIC_RELAXED);
    ucsi_publish_snapshot();
    return n;
}

uint32_t qcom_ucsi_tick(uint8_t *out) {
    if (!out) return 0u;
    __atomic_fetch_add(&gPollTicks, 1u, __ATOMIC_RELAXED);
    const uint32_t n = ucsi_tick(&gUcsi, out);
    if (n) __atomic_fetch_add(&gTxMsgs, 1u, __ATOMIC_RELAXED);
    ucsi_publish_snapshot();
    return n;
}

bool qcom_ucsi_polling(void) {
    return gUcsi.polling != 0u;
}

uint32_t qcom_ucsi_poll_delay_ms(void) {
    const uint32_t d = ucsi_poll_delay_ms(&gUcsi);
    __atomic_store_n(&gLastPollMs, d, __ATOMIC_RELAXED);
    return d;
}

uint32_t qcom_ucsi_request_data_host(uint8_t *out) {
    if (!out) return 0u;
    const uint32_t n = ucsi_request_data_host(&gUcsi, out);
    ucsi_publish_snapshot();
    return n;
}

int qcom_ucsi_data_host(void) {
    return ucsi_data_host(&gUcsi);
}

bool qcom_ucsi_connection(uint32_t *generation, uint32_t *status) {
    struct NuwaUcsiSnapshot snap;
    memset(&snap, 0, sizeof snap);
    if (!ucsi_load_snapshot(&snap)) return false;
    if (!snap.status_valid || !snap.ready || snap.state == kUcsiFailed) return false;
    if (generation) *generation = snap.connection_generation;
    if (status) *status = snap.status;
    return true;
}

void qcom_dwc3_vbus(int on) {
    __atomic_store_n(&gVbus, on ? 1 : 0, __ATOMIC_RELEASE);
}

void nuwa_ucsi_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    struct NuwaUcsiSnapshot s;
    memset(&s, 0, sizeof s);
    (void)ucsi_load_snapshot(&s);
    const int vbus = __atomic_load_n(&gVbus, __ATOMIC_ACQUIRE);
    snprintf(buf, cap,
             "UCSI st=%d ver=0x%04x ready=%d conn=%d pd=%d pdir=%d usb=%d part=%d cci=0x%08x sts=0x%08x chg=%u err=%u vbus=%d rx=%u tx=%u ntf=%u poll=%u/%ums",
             s.state,
             (unsigned)s.version,
             s.ready,
             s.connected,
             (int)s.power_op_mode,
             (int)s.power_dir,
             s.usb,
             s.partner,
             (unsigned)s.cci,
             (unsigned)s.status,
             (unsigned)s.changes,
             (unsigned)s.errors,
             vbus,
             (unsigned)__atomic_load_n(&gRxMsgs, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gTxMsgs, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gNotifies, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gPollTicks, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gLastPollMs, __ATOMIC_RELAXED));
}
