// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C wake & sleep smooth brightness ramp policy for Xiaomi 13 Pro (nuwa) Samsung E6 OLED.
// Integer-only (no float, safe under -mgeneral-regs-only in XNU kernel and ASan+UBSan on host).
//
// Purpose (#41 + #47):
// 1. After screen-off (whether shallow <3 s or deep SLPIN), CoreBrightness may finish its own fade
//    curve while DSI is waking or send brightness-nits with FadePeriod=0. On every 0->lit wake
//    transition with target > min_level, this state machine injects a 200 ms quadratic ease-out
//    fade-in ramp from min_level (or current last_output on mid-fade reversal) up to target.
// 2. On every lit->0 screen-off transition, if last_output > min_level, this state machine injects
//    a 180 ms quadratic ease-out fade-out ramp down to 0 so locking never hard-cuts to black.
// 3. Telemetry counters (wake_ramps, sleep_ramps, bypass_skips, last_steps) let COM5 verify
//    continuous smooth ramps across lock/wake cycles.

#ifndef NUWA_WAKE_RAMP_POLICY_H
#define NUWA_WAKE_RAMP_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_WAKE_RAMP_DURATION_MS         200u
#define NUWA_SLEEP_RAMP_DURATION_MS        180u
#define NUWA_WAKE_RAMP_STEP_MS             8u
#define NUWA_WAKE_RAMP_MIN_LEVEL           8u
#define NUWA_WAKE_RAMP_MAX_LEVEL           2047u
#define NUWA_WAKE_RAMP_START_THRESHOLD     NUWA_WAKE_RAMP_MIN_LEVEL
#define NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS  3000u

#define NUWA_RAMP_MODE_IDLE   0u
#define NUWA_RAMP_MODE_WAKE   1u
#define NUWA_RAMP_MODE_SLEEP  2u

struct nuwa_wake_ramp {
	uint8_t  pending_wake;
	uint8_t  active;           /* NUWA_RAMP_MODE_IDLE / WAKE / SLEEP */
	uint32_t start_level;
	uint32_t target_level;
	uint32_t last_output;
	uint64_t wake_done_ms;
	uint64_t start_ms;
	uint32_t duration_ms;
	uint32_t sleep_duration_ms;
	uint32_t active_duration_ms;
	uint32_t step_ms;
	uint32_t min_level;
	uint32_t start_threshold;
	/* Telemetry (#47) */
	uint32_t wake_ramps;
	uint32_t sleep_ramps;
	uint32_t bypass_skips;
	uint32_t cur_steps;
	uint32_t last_steps;
};

static inline void nuwa_wake_ramp_init(struct nuwa_wake_ramp *r) {
	if (!r) return;
	r->pending_wake = 0u;
	r->active = NUWA_RAMP_MODE_IDLE;
	r->start_level = NUWA_WAKE_RAMP_MIN_LEVEL;
	r->target_level = 0u;
	r->last_output = 0u;
	r->wake_done_ms = 0u;
	r->start_ms = 0u;
	r->duration_ms = NUWA_WAKE_RAMP_DURATION_MS;
	r->sleep_duration_ms = NUWA_SLEEP_RAMP_DURATION_MS;
	r->active_duration_ms = 0u;
	r->step_ms = NUWA_WAKE_RAMP_STEP_MS;
	r->min_level = NUWA_WAKE_RAMP_MIN_LEVEL;
	r->start_threshold = NUWA_WAKE_RAMP_START_THRESHOLD;
	r->wake_ramps = 0u;
	r->sleep_ramps = 0u;
	r->bypass_skips = 0u;
	r->cur_steps = 0u;
	r->last_steps = 0u;
}

static inline void nuwa_wake_ramp_on_panel_sleep(struct nuwa_wake_ramp *r) {
	if (!r) return;
	r->pending_wake = 0u;
	r->active = NUWA_RAMP_MODE_IDLE;
	r->target_level = 0u;
	r->last_output = 0u;
	r->wake_done_ms = 0u;
	r->start_ms = 0u;
	r->active_duration_ms = 0u;
	r->cur_steps = 0u;
}

static inline void nuwa_wake_ramp_on_panel_wake(struct nuwa_wake_ramp *r, uint64_t now_ms) {
	if (!r) return;
	r->pending_wake = 1u;
	r->active = NUWA_RAMP_MODE_IDLE;
	r->last_output = 0u;
	r->wake_done_ms = now_ms;
	r->cur_steps = 0u;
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

static inline uint32_t nuwa_wake_ramp_scaled_dur(uint32_t span, uint32_t base_dur, uint32_t min_dur) {
	if (base_dur == 0u || span >= 256u) return base_dur;
	const uint32_t dur = (uint32_t)(((uint64_t)span * (uint64_t)base_dur) / 256ull);
	if (dur < min_dur) return (min_dur < base_dur) ? min_dur : base_dur;
	return (dur > base_dur) ? base_dur : dur;
}

static inline uint32_t nuwa_wake_ramp_step(struct nuwa_wake_ramp *r,
                                           uint32_t want_level,
                                           uint64_t now_ms,
                                           uint32_t *next_delay_ms_out) {
	if (next_delay_ms_out) *next_delay_ms_out = 0u;
	if (want_level > NUWA_WAKE_RAMP_MAX_LEVEL) want_level = NUWA_WAKE_RAMP_MAX_LEVEL;
	if (!r) return want_level;

	/* Begin fade-out when turning off from a visible level (#47). */
	if (want_level == 0u) {
		if (r->pending_wake) {
			r->pending_wake = 0u;
			r->last_output = 0u;
			return 0u;
		}
		if (r->active == NUWA_RAMP_MODE_IDLE || r->active == NUWA_RAMP_MODE_WAKE) {
			if (r->last_output > r->min_level && r->sleep_duration_ms > 0u) {
				r->active = NUWA_RAMP_MODE_SLEEP;
				r->start_level = r->last_output;
				r->target_level = 0u;
				r->start_ms = now_ms;
				r->active_duration_ms = nuwa_wake_ramp_scaled_dur(r->last_output, r->sleep_duration_ms, 24u);
				r->sleep_ramps++;
				r->cur_steps = 1u;
				if (next_delay_ms_out) *next_delay_ms_out = r->step_ms;
				return r->last_output;
			}
			r->active = NUWA_RAMP_MODE_IDLE;
			r->target_level = 0u;
			r->last_output = 0u;
			r->active_duration_ms = 0u;
			return 0u;
		}
		/* active == NUWA_RAMP_MODE_SLEEP */
		const uint32_t eff_sleep_dur = (r->active_duration_ms > 0u) ? r->active_duration_ms : r->sleep_duration_ms;
		const uint64_t elapsed_u64 = (now_ms >= r->start_ms) ? (now_ms - r->start_ms) : 0ull;
		if (elapsed_u64 >= (uint64_t)eff_sleep_dur) {
			r->active = NUWA_RAMP_MODE_IDLE;
			r->last_output = 0u;
			r->active_duration_ms = 0u;
			r->last_steps = r->cur_steps + 1u;
			r->cur_steps = 0u;
			return 0u;
		}
		const uint32_t elapsed_ms = (uint32_t)elapsed_u64;
		const uint32_t f_q16 = nuwa_wake_ramp_ease_out_q16(elapsed_ms, eff_sleep_dur);
		const uint32_t drop = (uint32_t)(((uint64_t)r->start_level * (uint64_t)f_q16 + 32768ull) >> 16);
		uint32_t out = (drop >= r->start_level) ? 0u : (r->start_level - drop);
		if (out > r->last_output) out = r->last_output;
		r->last_output = out;
		r->cur_steps++;
		const uint32_t rem_ms = eff_sleep_dur - elapsed_ms;
		if (next_delay_ms_out) {
			*next_delay_ms_out = (rem_ms < r->step_ms) ? rem_ms : r->step_ms;
		}
		return out;
	}

	/* want_level > 0 */
	if (r->active == NUWA_RAMP_MODE_SLEEP) {
		/* Reversal during fade-out: seamlessly fade back up from last_output (#47). */
		const uint32_t start = (r->last_output > r->min_level) ? r->last_output :
		                       (r->min_level < want_level ? r->min_level : want_level);
		if (want_level <= start) {
			r->active = NUWA_RAMP_MODE_IDLE;
			r->target_level = want_level;
			r->last_output = want_level;
			return want_level;
		}
		r->active = NUWA_RAMP_MODE_WAKE;
		r->start_level = start;
		r->target_level = want_level;
		r->last_output = start;
		r->start_ms = now_ms;
		r->active_duration_ms = nuwa_wake_ramp_scaled_dur(want_level - start, r->duration_ms, 32u);
		r->wake_ramps++;
		r->cur_steps = 1u;
		if (next_delay_ms_out) *next_delay_ms_out = r->step_ms;
		return start;
	}

	if (r->pending_wake) {
		const uint64_t age_ms = (now_ms >= r->wake_done_ms) ? (now_ms - r->wake_done_ms) : (NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS + 1u);
		if (age_ms > NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS || want_level <= r->start_threshold) {
			r->pending_wake = 0u;
			r->bypass_skips++;
			r->last_output = want_level;
			return want_level;
		}
		const uint32_t start = (r->min_level < want_level) ? r->min_level : want_level;
		r->pending_wake = 0u;
		r->active = NUWA_RAMP_MODE_WAKE;
		r->start_level = start;
		r->target_level = want_level;
		r->last_output = start;
		r->start_ms = now_ms;
		r->active_duration_ms = nuwa_wake_ramp_scaled_dur(want_level - start, r->duration_ms, 32u);
		r->wake_ramps++;
		r->cur_steps = 1u;
		if (next_delay_ms_out) *next_delay_ms_out = r->step_ms;
		return start;
	}

	if (r->active == NUWA_RAMP_MODE_IDLE) {
		/* Track last_output so any subsequent screen-off knows where to fade out from. */
		r->last_output = want_level;
		return want_level;
	}

	/* active == NUWA_RAMP_MODE_WAKE */
	if (want_level < r->target_level) {
		if (want_level <= r->last_output) {
			/* Immediate dim / manual slider pull-down below current output. */
			r->active = NUWA_RAMP_MODE_IDLE;
			r->target_level = want_level;
			r->last_output = want_level;
			r->active_duration_ms = 0u;
			r->last_steps = r->cur_steps;
			r->cur_steps = 0u;
			return want_level;
		}
		/* Lower target still above current output: keep ramping smoothly (no snap). */
		r->target_level = want_level;
	} else if (want_level > r->target_level) {
		/* Re-anchor from current output to avoid instantaneous mid-wake jump (#47). */
		r->start_level = r->last_output;
		r->target_level = want_level;
		r->start_ms = now_ms;
		r->active_duration_ms = nuwa_wake_ramp_scaled_dur(want_level - r->last_output, r->duration_ms, 32u);
	}

	const uint32_t eff_wake_dur = (r->active_duration_ms > 0u) ? r->active_duration_ms : r->duration_ms;
	const uint64_t elapsed_u64 = (now_ms >= r->start_ms) ? (now_ms - r->start_ms) : 0ull;
	if (elapsed_u64 >= (uint64_t)eff_wake_dur) {
		r->active = NUWA_RAMP_MODE_IDLE;
		r->last_output = r->target_level;
		r->active_duration_ms = 0u;
		r->last_steps = r->cur_steps + 1u;
		r->cur_steps = 0u;
		return r->target_level;
	}

	const uint32_t elapsed_ms = (uint32_t)elapsed_u64;
	const uint32_t f_q16 = nuwa_wake_ramp_ease_out_q16(elapsed_ms, eff_wake_dur);
	const uint64_t span = (r->target_level > r->start_level) ? (uint64_t)(r->target_level - r->start_level) : 0ull;
	uint32_t out = r->start_level + (uint32_t)((span * (uint64_t)f_q16 + 32768ull) >> 16);
	if (out < r->last_output) out = r->last_output;
	if (out > r->target_level) out = r->target_level;
	r->last_output = out;
	r->cur_steps++;

	const uint32_t rem_ms = eff_wake_dur - elapsed_ms;
	if (next_delay_ms_out) {
		*next_delay_ms_out = (rem_ms < r->step_ms) ? rem_ms : r->step_ms;
	}
	return out;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_WAKE_RAMP_POLICY_H */
