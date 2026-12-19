/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host-testable screen-off sleep and wake policy for nuwa (SM8550). */
#ifndef NUWA_SLEEP_POLICY_H
#define NUWA_SLEEP_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum NuwaSleepPhase {
	NUWA_SLEEP_OFF = 0,
	NUWA_SLEEP_ARMED = 1,
	NUWA_SLEEP_ASLEEP = 2,
};

struct NuwaSleepState {
	uint32_t enabled;
	uint32_t phase;
	uint32_t entries;
	uint32_t pwr_wakes;
	uint32_t usb_inhibited;
	uint32_t wifi_m3_entries;
	uint64_t sleep_enter_ns;
	uint64_t total_asleep_ms;
};

static inline void nuwa_sleep_policy_init(struct NuwaSleepState *st, uint32_t enabled) {
	if (!st) return;
	st->enabled = enabled ? 1u : 0u;
	st->phase = st->enabled ? NUWA_SLEEP_ARMED : NUWA_SLEEP_OFF;
	st->entries = 0u;
	st->pwr_wakes = 0u;
	st->usb_inhibited = 0u;
	st->wifi_m3_entries = 0u;
	st->sleep_enter_ns = 0ULL;
	st->total_asleep_ms = 0ULL;
}

/* Transition to screen-off sleep. Returns true if caller should quiesce Wi-Fi (M3).
 * On USB-connected hosts (COM3 / charging), display/CPU/GPU/Wi-Fi still drop power
 * and usb_inhibited increments so serial & charging stay responsive. */
static inline bool nuwa_sleep_policy_enter(struct NuwaSleepState *st, bool usb_connected, uint64_t now_ns) {
	if (!st || !st->enabled || st->phase == NUWA_SLEEP_ASLEEP) return false;
	st->phase = NUWA_SLEEP_ASLEEP;
	st->entries += 1u;
	if (usb_connected) st->usb_inhibited += 1u;
	st->sleep_enter_ns = now_ns;
	return true;
}

/* Transition back to awake. Returns true if the system was in screen-off sleep. */
static inline bool nuwa_sleep_policy_wake(struct NuwaSleepState *st, bool from_power_key, uint64_t now_ns) {
	if (!st || !st->enabled || st->phase != NUWA_SLEEP_ASLEEP) return false;
	st->phase = NUWA_SLEEP_ARMED;
	if (from_power_key) st->pwr_wakes += 1u;
	if (now_ns >= st->sleep_enter_ns && st->sleep_enter_ns != 0ULL) {
		st->total_asleep_ms += (now_ns - st->sleep_enter_ns) / 1000000ULL;
	}
	st->sleep_enter_ns = 0ULL;
	return true;
}

#ifdef __cplusplus
}
#endif

#endif
