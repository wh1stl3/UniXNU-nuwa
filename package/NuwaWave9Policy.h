/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 policies for Wave 9 Batch A (#1-#5):
 *   #1 Audio IOA2 idle serve() wait policy (eliminates 5 ms idle wakeups).
 *   #2 CPU governor boost-time WI Rush/Overrun selective wake policy.
 *   #3 GPU DCVS real-time integration (48 ms) and peak-hold (256 ms) window.
 *   #4 Foreground-attributed 2-stage fixed-window (48 ms) LAUNCH boost.
 *   #5 Touch scroll release ordering helpers.
 * Zero IOKit/kernel headers; tested with ASan+UBSan on host. */
#ifndef NUWA_WAVE9_POLICY_H
#define NUWA_WAVE9_POLICY_H

#include <stdint.h>

/* ---------------- #1 Audio IOA2 idle wait policy ---------------- */
#define NUWA_AUDIO_ACTIVE_IOA2_WAIT_MS  5u
#define NUWA_AUDIO_ACTIVE_WAIT_MS     100u
#define NUWA_AUDIO_IDLE_WAIT_MS      1000u

static inline uint32_t nuwa_audio_serve_wait_ms(
    int running,
    int capturing,
    int ioa2_present,
    int ioa2_any_active,
    uint64_t pending_frames,
    int stop_pending)
{
    if (ioa2_present) {
        if (running || capturing || ioa2_any_active || pending_frames > 0ULL || stop_pending) {
            return NUWA_AUDIO_ACTIVE_IOA2_WAIT_MS;
        }
        return NUWA_AUDIO_IDLE_WAIT_MS;
    }
    return (running || capturing) ? NUWA_AUDIO_ACTIVE_WAIT_MS : NUWA_AUDIO_IDLE_WAIT_MS;
}

/* ---------------- #2 CPU governor boost-time WI wake policy ---------------- */
enum nuwa_cpufreq_wake_sev {
    NUWA_CPUFREQ_WAKE_NONE       = 0u,
    NUWA_CPUFREQ_WAKE_HID        = 1u,
    NUWA_CPUFREQ_WAKE_WI_RUSH    = 2u,
    NUWA_CPUFREQ_WAKE_WI_OVERRUN = 3u,
};

#define NUWA_CPUFREQ_WAKE_BIT_HID     (1u << 0)
#define NUWA_CPUFREQ_WAKE_BIT_RUSH    (1u << 1)
#define NUWA_CPUFREQ_WAKE_BIT_OVERRUN (1u << 2)
#define NUWA_WI_RUSH_THROTTLE_NS      8000000ULL
#define NUWA_WI_OVERRUN_THROTTLE_NS   4000000ULL

static inline uint32_t nuwa_cpufreq_wi_sev_bit(uint32_t sev) {
    if (sev >= NUWA_CPUFREQ_WAKE_WI_OVERRUN) return NUWA_CPUFREQ_WAKE_BIT_OVERRUN;
    if (sev == NUWA_CPUFREQ_WAKE_WI_RUSH)    return NUWA_CPUFREQ_WAKE_BIT_RUSH;
    if (sev == NUWA_CPUFREQ_WAKE_HID)        return NUWA_CPUFREQ_WAKE_BIT_HID;
    return 0u;
}

static inline uint32_t nuwa_cpufreq_wi_highest_sev(uint32_t mask) {
    if (mask & NUWA_CPUFREQ_WAKE_BIT_OVERRUN) return NUWA_CPUFREQ_WAKE_WI_OVERRUN;
    if (mask & NUWA_CPUFREQ_WAKE_BIT_RUSH)    return NUWA_CPUFREQ_WAKE_WI_RUSH;
    if (mask & NUWA_CPUFREQ_WAKE_BIT_HID)     return NUWA_CPUFREQ_WAKE_HID;
    return NUWA_CPUFREQ_WAKE_NONE;
}

static inline int nuwa_cpufreq_wi_rate_allow(
    uint64_t now_ns,
    uint64_t *last_rush_ns,
    uint64_t *last_ovr_ns,
    int is_overrun)
{
    if (is_overrun) {
        if (last_ovr_ns && (*last_ovr_ns == 0ULL || now_ns < *last_ovr_ns ||
                            (now_ns - *last_ovr_ns) >= NUWA_WI_OVERRUN_THROTTLE_NS)) {
            *last_ovr_ns = now_ns;
            return 1;
        }
        return 0;
    }
    if (last_rush_ns && (*last_rush_ns == 0ULL || now_ns < *last_rush_ns ||
                         (now_ns - *last_rush_ns) >= NUWA_WI_RUSH_THROTTLE_NS)) {
        *last_rush_ns = now_ns;
        return 1;
    }
    return 0;
}

static inline int nuwa_cpufreq_wi_should_wake_mask(uint32_t pending_mask, uint32_t active_sev) {
    if (pending_mask == 0u) return 0;
    if (pending_mask & NUWA_CPUFREQ_WAKE_BIT_OVERRUN) return 1;
    return (nuwa_cpufreq_wi_highest_sev(pending_mask) > active_sev) ? 1 : 0;
}

static inline int nuwa_cpufreq_gov_should_wake_boost(
    uint32_t seen_wi_seq,
    uint32_t now_wi_seq,
    uint32_t active_sev,
    uint32_t pending_sev)
{
    if (now_wi_seq == seen_wi_seq) return 0;
    if (pending_sev > active_sev || pending_sev >= NUWA_CPUFREQ_WAKE_WI_OVERRUN) {
        return 1;
    }
    return 0;
}

/* P1-5: anchor heavy-scroll rail/boost deadline to the TRUE event timestamp so delayed
 * consumer wakeups never extend the hold window past (event_ts_ns + duration_ns). */
static inline uint64_t nuwa_heavy_edge_deadline_ns(
    uint64_t event_ts_ns,
    uint64_t now_ns,
    uint64_t duration_ns)
{
    if (duration_ns == 0ULL) return 0ULL;
    const uint64_t anchor = (event_ts_ns != 0ULL && event_ts_ns <= now_ns) ? event_ts_ns : now_ns;
    const uint64_t until = anchor + duration_ns;
    return (until > now_ns) ? until : 0ULL;
}

/* ---------------- #3 GPU DCVS real-time window ---------------- */
#define NUWA_GPU_WIN_CAP         128u   /* 128 x 2 ms = 256 ms true coverage even at 2 ms cadence */
#define NUWA_GPU_PEAK_CAP        128u   /* Time-evicted monotonic decreasing peak deque */
#define NUWA_GPU_INT_WINDOW_NS    48000000ULL   /* 48 ms integration window */
#define NUWA_GPU_PEAK_HOLD_NS    256000000ULL   /* 256 ms peak hold */
#define NUWA_GPU_SLEEP_RESET_NS  100000000ULL   /* >= 100 ms gap resets stale history */

struct nuwa_gpu_win_sample {
    uint64_t start_ns;
    uint64_t end_ns;
    uint64_t dt_ns;
    uint64_t busy_ns;
    uint32_t mhz;
    uint8_t  active;
};

struct nuwa_gpu_peak_sample {
    uint64_t ts_ns;
    uint64_t need;
};

struct nuwa_gpu_time_window {
    struct nuwa_gpu_win_sample  samples[NUWA_GPU_WIN_CAP];
    struct nuwa_gpu_peak_sample peaks[NUWA_GPU_PEAK_CAP];
    uint32_t sample_head;
    uint32_t sample_count;
    uint32_t peak_head;  /* deque front (oldest / maximum) */
    uint32_t peak_count;
    uint64_t last_ns;
};

static inline void nuwa_gpu_win_reset(struct nuwa_gpu_time_window *w) {
    if (!w) return;
    w->sample_head = 0u;
    w->sample_count = 0u;
    w->peak_head = 0u;
    w->peak_count = 0u;
    w->last_ns = 0ULL;
}

/* Validates GPU busy counter delta (52.083 ns per XO tick = *625/12).
 * Returns 1 if baseline must be reset (read failure, counter wrap/regression, or anomalous span). */
static inline int nuwa_gpu_busy_delta_ns(
    uint64_t prev_ticks,
    uint64_t cur_ticks,
    int read_ok,
    uint64_t dt_ns,
    uint64_t *out_busy_ns)
{
    if (!read_ok || cur_ticks < prev_ticks || dt_ns == 0ULL || dt_ns >= NUWA_GPU_SLEEP_RESET_NS) {
        if (out_busy_ns) *out_busy_ns = 0ULL;
        return 1;
    }
    const uint64_t d_ticks = cur_ticks - prev_ticks;
    const __uint128_t raw_ns = ((__uint128_t)d_ticks * 625u) / 12u;
    /* Any raw delta > 2x elapsed wall time indicates counter glitch/reset; re-baseline cleanly. */
    if (raw_ns > ((__uint128_t)dt_ns * 2u)) {
        if (out_busy_ns) *out_busy_ns = 0ULL;
        return 1;
    }
    uint64_t busy_ns = (uint64_t)raw_ns;
    if (busy_ns > dt_ns) busy_ns = dt_ns;
    if (out_busy_ns) *out_busy_ns = busy_ns;
    return 0;
}

static inline void nuwa_gpu_win_push(
    struct nuwa_gpu_time_window *w,
    uint64_t now_ns,
    uint64_t dt_ns,
    uint64_t busy_ns,
    uint32_t mhz,
    int active,
    uint64_t *out_sum_busy,
    uint64_t *out_sum_ns,
    uint64_t *out_need,
    uint64_t *out_peak,
    int *out_any_active)
{
    if (!w) return;
    if (dt_ns >= NUWA_GPU_SLEEP_RESET_NS || (w->last_ns != 0ULL && now_ns < w->last_ns)) {
        nuwa_gpu_win_reset(w);
    }
    w->last_ns = now_ns;

    if (dt_ns == 0ULL) dt_ns = 1ULL;
    if (busy_ns > dt_ns) busy_ns = dt_ns;
    const uint64_t start_ns = (now_ns > dt_ns) ? (now_ns - dt_ns) : 0ULL;

    struct nuwa_gpu_win_sample *s = &w->samples[w->sample_head];
    s->start_ns = start_ns;
    s->end_ns = now_ns;
    s->dt_ns = dt_ns;
    s->busy_ns = busy_ns;
    s->mhz = mhz;
    s->active = active ? 1u : 0u;
    w->sample_head = (w->sample_head + 1u) % NUWA_GPU_WIN_CAP;
    if (w->sample_count < NUWA_GPU_WIN_CAP) w->sample_count++;

    /* Boundary-clipped 48 ms integration window using 128-bit proportional overlap. */
    const uint64_t win_start = (now_ns > NUWA_GPU_INT_WINDOW_NS) ? (now_ns - NUWA_GPU_INT_WINDOW_NS) : 0ULL;
    uint64_t sum_busy = 0ULL, sum_ns = 0ULL, sum_work = 0ULL;
    int any_active = 0;
    for (uint32_t i = 0u; i < w->sample_count; ++i) {
        const struct nuwa_gpu_win_sample *e = &w->samples[i];
        if (e->end_ns <= win_start || e->start_ns >= now_ns) continue;
        const uint64_t ov_start = (e->start_ns > win_start) ? e->start_ns : win_start;
        const uint64_t ov_end = (e->end_ns < now_ns) ? e->end_ns : now_ns;
        if (ov_end <= ov_start) continue;
        const uint64_t ov_ns = ov_end - ov_start;
        const uint64_t ov_busy = (ov_ns >= e->dt_ns)
            ? e->busy_ns
            : (uint64_t)(((__uint128_t)e->busy_ns * ov_ns) / e->dt_ns);
        sum_busy += ov_busy;
        sum_ns += ov_ns;
        sum_work += ov_busy * (uint64_t)e->mhz;
        if (e->active) any_active = 1;
    }
    if (sum_ns == 0ULL) {
        sum_ns = dt_ns;
        sum_busy = busy_ns;
        sum_work = busy_ns * (uint64_t)mhz;
        any_active = active ? 1 : 0;
    }
    const uint64_t need = (sum_work * 2ULL) / sum_ns;

    /* Evict expired peaks from front of monotonic deque. */
    while (w->peak_count > 0u) {
        const struct nuwa_gpu_peak_sample *front = &w->peaks[w->peak_head];
        if (now_ns >= front->ts_ns && (now_ns - front->ts_ns) <= NUWA_GPU_PEAK_HOLD_NS) {
            break;
        }
        w->peak_head = (w->peak_head + 1u) % NUWA_GPU_PEAK_CAP;
        w->peak_count--;
    }
    /* Pop smaller/equal older entries from back to keep deque strictly decreasing. */
    while (w->peak_count > 0u) {
        const uint32_t tail = (w->peak_head + w->peak_count - 1u) % NUWA_GPU_PEAK_CAP;
        if (w->peaks[tail].need <= need) {
            w->peak_count--;
        } else {
            break;
        }
    }
    if (w->peak_count < NUWA_GPU_PEAK_CAP) {
        const uint32_t ins = (w->peak_head + w->peak_count) % NUWA_GPU_PEAK_CAP;
        w->peaks[ins].ts_ns = now_ns;
        w->peaks[ins].need = need;
        w->peak_count++;
    }

    uint64_t peak = (w->peak_count > 0u) ? w->peaks[w->peak_head].need : need;
    if (peak < need) peak = need;

    if (out_sum_busy)   *out_sum_busy = sum_busy;
    if (out_sum_ns)     *out_sum_ns = sum_ns;
    if (out_need)       *out_need = need;
    if (out_peak)       *out_peak = peak;
    if (out_any_active) *out_any_active = any_active;
}

/* ---------------- #4 Foreground-attributed 2-stage rolling 48 ms LAUNCH boost (P1-8) ---------------- */
#define NUWA_LAUNCH_IO_BUCKET_NS     48000000ULL    /* Rolling 48 ms accumulation window */
#define NUWA_LAUNCH_RING_CAP               16u      /* Time-indexed rolling I/O ring */
#define NUWA_LAUNCH_TOUCH_DIRECT_NS 400000000ULL    /* 400 ms direct tap-to-launch edge */
#define NUWA_LAUNCH_TOUCH_WIN_NS   1500000000ULL    /* 1.5 s touch + UI commit combination */
#define NUWA_LAUNCH_STAGE1_NS       400000000ULL    /* Stage 1 quick start: 400 ms */
#define NUWA_LAUNCH_STAGE2_NS      2000000000ULL    /* Stage 2 confirmed launch: 2000 ms total */
#define NUWA_LAUNCH_BG_DDR_NS       400000000ULL    /* Background bulk I/O DDR-only: 400 ms */
#define NUWA_LAUNCH_FG_MIN_READS            8ULL
#define NUWA_LAUNCH_FG_MIN_BYTES      1048576ULL    /* 1 MiB */
#define NUWA_LAUNCH_S2_MIN_READS           24ULL
#define NUWA_LAUNCH_S2_MIN_BYTES      2097152ULL    /* 2 MiB */
#define NUWA_LAUNCH_BG_BURST_BYTES    4194304ULL    /* 4 MiB */

enum nuwa_launch_boost_level {
    NUWA_LAUNCH_NONE     = 0u,
    NUWA_LAUNCH_DDR_ONLY = 1u,
    NUWA_LAUNCH_STAGE1   = 2u,
    NUWA_LAUNCH_STAGE2   = 3u,
};

struct nuwa_launch_boost_state {
    uint64_t ring_ts_ns[NUWA_LAUNCH_RING_CAP];
    uint64_t ring_reads[NUWA_LAUNCH_RING_CAP];
    uint64_t ring_bytes[NUWA_LAUNCH_RING_CAP];
    uint32_t ring_idx;
    uint64_t last_ns;
    uint64_t launch_start_ns;
    uint64_t launch_until_ns;
    uint64_t launch_reads;
    uint64_t launch_bytes;
    uint64_t bg_ddr_until_ns;
    uint8_t  stage;
};

static inline void nuwa_launch_boost_reset(struct nuwa_launch_boost_state *st) {
    if (!st) return;
    for (unsigned i = 0u; i < NUWA_LAUNCH_RING_CAP; ++i) {
        st->ring_ts_ns[i] = 0ULL;
        st->ring_reads[i] = 0ULL;
        st->ring_bytes[i] = 0ULL;
    }
    st->ring_idx = 0u;
    st->last_ns = 0ULL;
    st->launch_start_ns = 0ULL;
    st->launch_until_ns = 0ULL;
    st->launch_reads = 0ULL;
    st->launch_bytes = 0ULL;
    st->bg_ddr_until_ns = 0ULL;
    st->stage = 0u;
}

static inline enum nuwa_launch_boost_level nuwa_cpufreq_launch_boost_step(
    struct nuwa_launch_boost_state *st,
    uint64_t now_ns,
    uint64_t last_touch_ns,
    int ui_active,
    uint64_t read_delta,
    uint64_t byte_delta,
    int display_on,
    uint32_t pressure_level)
{
    if (!st) return NUWA_LAUNCH_NONE;
    if (!display_on || pressure_level >= 2u) {
        nuwa_launch_boost_reset(st);
        return NUWA_LAUNCH_NONE;
    }
    if (st->last_ns != 0ULL && now_ns < st->last_ns) {
        nuwa_launch_boost_reset(st);
    }
    st->last_ns = now_ns;

    if (read_delta > 0ULL || byte_delta > 0ULL) {
        const uint32_t slot = st->ring_idx & (NUWA_LAUNCH_RING_CAP - 1u);
        st->ring_ts_ns[slot] = now_ns;
        st->ring_reads[slot] = read_delta;
        st->ring_bytes[slot] = byte_delta;
        st->ring_idx++;
    }
    uint64_t win_reads = 0ULL, win_bytes = 0ULL;
    for (unsigned i = 0u; i < NUWA_LAUNCH_RING_CAP; ++i) {
        if (st->ring_ts_ns[i] != 0ULL && now_ns >= st->ring_ts_ns[i] &&
            (now_ns - st->ring_ts_ns[i]) <= NUWA_LAUNCH_IO_BUCKET_NS) {
            win_reads += st->ring_reads[i];
            win_bytes += st->ring_bytes[i];
        }
    }

    const uint64_t touch_age = (last_touch_ns != 0ULL && now_ns >= last_touch_ns)
        ? (now_ns - last_touch_ns) : UINT64_MAX;
    const int direct_touch = (touch_age <= NUWA_LAUNCH_TOUCH_DIRECT_NS);
    const int recent_touch = (touch_age <= NUWA_LAUNCH_TOUCH_WIN_NS);
    const int is_fg = direct_touch || (recent_touch && (ui_active != 0));

    if (st->stage != 0u && now_ns >= st->launch_until_ns) {
        st->stage = 0u;
        st->launch_start_ns = 0ULL;
        st->launch_until_ns = 0ULL;
        st->launch_reads = 0ULL;
        st->launch_bytes = 0ULL;
    }

    if (st->stage == 0u) {
        if (is_fg && (win_reads >= NUWA_LAUNCH_FG_MIN_READS ||
                      win_bytes >= NUWA_LAUNCH_FG_MIN_BYTES)) {
            st->stage = 1u;
            st->launch_start_ns = now_ns;
            st->launch_until_ns = now_ns + NUWA_LAUNCH_STAGE1_NS;
            st->launch_reads = win_reads;
            st->launch_bytes = win_bytes;
        } else if (!is_fg && win_bytes >= NUWA_LAUNCH_BG_BURST_BYTES) {
            st->bg_ddr_until_ns = now_ns + NUWA_LAUNCH_BG_DDR_NS;
        }
    } else {
        st->launch_reads += read_delta;
        st->launch_bytes += byte_delta;
        if (st->stage == 1u &&
            (st->launch_reads >= NUWA_LAUNCH_S2_MIN_READS ||
             st->launch_bytes >= NUWA_LAUNCH_S2_MIN_BYTES)) {
            st->stage = 2u;
            /* Non-snowballing: 2000 ms total measured from launch_start_ns. */
            st->launch_until_ns = st->launch_start_ns + NUWA_LAUNCH_STAGE2_NS;
        }
    }

    if (st->stage == 2u && now_ns < st->launch_until_ns) return NUWA_LAUNCH_STAGE2;
    if (st->stage == 1u && now_ns < st->launch_until_ns) return NUWA_LAUNCH_STAGE1;
    if (st->bg_ddr_until_ns != 0ULL && now_ns < st->bg_ddr_until_ns) return NUWA_LAUNCH_DDR_ONLY;
    return NUWA_LAUNCH_NONE;
}

#endif /* NUWA_WAVE9_POLICY_H */
