// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C wake smooth brightness ramp policy for Xiaomi 13 Pro (nuwa) Samsung E6 OLED.
// Integer-only (no float, safe under -mgeneral-regs-only in XNU kernel and ASan+UBSan on host).
//
// Purpose (#41):
// After >= ~3 s screen-off, the panel enters MIPI DSI SLPIN. On wake, SLPOUT + 120 ms + DISPON
// blocks long enough that CoreBrightness's own fade curve can finish while the panel is still dark,
// causing a sudden jump to full DBV. When nuwa_panel_sleep(false) returns and the first target DBV
// is already past the start threshold, this state machine injects a short (~200 ms) quadratic
// ease-out ramp from 0/min_level up to the latest target DBV. Sleep (<3 s, never SLPIN) passes
// straight through untouched, and sleep (want == 0) or manual dim (want < target) interrupts
// immediately.

#ifndef NUWA_WAKE_RAMP_POLICY_H
#define NUWA_WAKE_RAMP_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_WAKE_RAMP_DURATION_MS         200u
#define NUWA_WAKE_RAMP_STEP_MS             12u
#define NUWA_WAKE_RAMP_MIN_LEVEL           8u
#define NUWA_WAKE_RAMP_MAX_LEVEL           2047u
#define NUWA_WAKE_RAMP_START_THRESHOLD     48u
#define NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS  1500u

struct nuwa_wake_ramp {
	uint8_t  pending_wake;
	uint8_t  active;
	uint32_t start_level;
	uint32_t target_level;
	uint32_t last_output;
	uint64_t wake_done_ms;
	uint64_t start_ms;
	uint32_t duration_ms;
	uint32_t step_ms;
	uint32_t min_level;
	uint32_t start_threshold;
};

static inline void nuwa_wake_ramp_init(struct nuwa_wake_ramp *r) {
	if (!r) return;
	r->pending_wake = 0u;
	r->active = 0u;
	r->start_level = NUWA_WAKE_RAMP_MIN_LEVEL;
	r->target_level = 0u;
	r->last_output = 0u;
	r->wake_done_ms = 0u;
	r->start_ms = 0u;
	r->duration_ms = NUWA_WAKE_RAMP_DURATION_MS;
	r->step_ms = NUWA_WAKE_RAMP_STEP_MS;
	r->min_level = NUWA_WAKE_RAMP_MIN_LEVEL;
	r->start_threshold = NUWA_WAKE_RAMP_START_THRESHOLD;
}

static inline void nuwa_wake_ramp_on_panel_sleep(struct nuwa_wake_ramp *r) {
	if (!r) return;
	r->pending_wake = 0u;
	r->active = 0u;
	r->target_level = 0u;
	r->last_output = 0u;
	r->wake_done_ms = 0u;
	r->start_ms = 0u;
}

static inline void nuwa_wake_ramp_on_panel_wake(struct nuwa_wake_ramp *r, uint64_t now_ms) {
	if (!r) return;
	r->pending_wake = 1u;
	r->active = 0u;
	r->last_output = 0u;
	r->wake_done_ms = now_ms;
}

// Quadratic ease-out in Q16: f(u) = 1 - (1 - u)^2, u = elapsed_ms / duration_ms in [0, 1].
static inline uint32_t nuwa_wake_ramp_ease_out_q16(uint32_t elapsed_ms, uint32_t duration_ms) {
	if (duration_ms == 0u || elapsed_ms >= duration_ms) return 65536u;
	const uint64_t u_q16 = ((uint64_t)elapsed_ms * 65536ull) / (uint64_t)duration_ms;
	const uint64_t inv_q16 = (u_q16 >= 65536ull) ? 0ull : (65536ull - u_q16);
	const uint64_t inv_sq_q16 = (inv_q16 * inv_q16 + 32768ull) >> 16;
	if (inv_sq_q16 >= 65536ull) return 0u;
	return (uint32_t)(65536ull - inv_sq_q16);
}

static inline uint32_t nuwa_wake_ramp_step(struct nuwa_wake_ramp *r,
                                           uint32_t want_level,
                                           uint64_t now_ms,
                                           uint32_t *next_delay_ms_out) {
	if (next_delay_ms_out) *next_delay_ms_out = 0u;
	if (want_level > NUWA_WAKE_RAMP_MAX_LEVEL) want_level = NUWA_WAKE_RAMP_MAX_LEVEL;
	if (!r) return want_level;

	if (!r->pending_wake && !r->active) {
		return want_level;
	}

	if (r->pending_wake) {
		if (want_level == 0u) {
			return 0u;
		}
		const uint64_t age_ms = (now_ms >= r->wake_done_ms) ? (now_ms - r->wake_done_ms) : (NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS + 1u);
		if (age_ms > NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS || want_level <= r->start_threshold) {
			r->pending_wake = 0u;
			r->last_output = want_level;
			return want_level;
		}
		const uint32_t start = (r->min_level < want_level) ? r->min_level : want_level;
		r->pending_wake = 0u;
		r->active = 1u;
		r->start_level = start;
		r->target_level = want_level;
		r->last_output = start;
		r->start_ms = now_ms;
		if (next_delay_ms_out) *next_delay_ms_out = r->step_ms;
		return start;
	}

	/* active == 1 */
	if (want_level == 0u) {
		r->active = 0u;
		r->last_output = 0u;
		return 0u;
	}
	if (want_level < r->target_level) {
		/* Immediate dim / manual slider pull-down interrupt. */
		r->active = 0u;
		r->target_level = want_level;
		r->last_output = want_level;
		return want_level;
	}
	if (want_level > r->target_level) {
		r->target_level = want_level;
	}

	const uint64_t elapsed_u64 = (now_ms >= r->start_ms) ? (now_ms - r->start_ms) : 0ull;
	if (elapsed_u64 >= (uint64_t)r->duration_ms) {
		r->active = 0u;
		r->last_output = r->target_level;
		return r->target_level;
	}

	const uint32_t elapsed_ms = (uint32_t)elapsed_u64;
	const uint32_t f_q16 = nuwa_wake_ramp_ease_out_q16(elapsed_ms, r->duration_ms);
	const uint64_t span = (r->target_level > r->start_level) ? (uint64_t)(r->target_level - r->start_level) : 0ull;
	uint32_t out = r->start_level + (uint32_t)((span * (uint64_t)f_q16 + 32768ull) >> 16);
	if (out < r->last_output) out = r->last_output;
	if (out > r->target_level) out = r->target_level;
	r->last_output = out;

	const uint32_t rem_ms = r->duration_ms - elapsed_ms;
	if (next_delay_ms_out) {
		*next_delay_ms_out = (rem_ms < r->step_ms) ? rem_ms : r->step_ms;
	}
	return out;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_WAKE_RAMP_POLICY_H */
