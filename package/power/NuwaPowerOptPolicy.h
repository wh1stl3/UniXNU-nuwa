// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 integer-only power optimization policy for nuwa (SM8550 / iOS 18.6.2).
// Safe under -mgeneral-regs-only in XNU kernel and ASan+UBSan on host.
//
// Targets (< 1-2% FPS impact, zero added jank):
//  1. Eliminate WI/Prime touch boost snowballing (fixed cap relative to edge, no per-tick drift).
//  2. Step-down boost/cooldown/DDR Tier 2 tails earlier on verified static frames while preserving
//     instant touch-edge ramp-up.
//  3. Detect active VPU 60fps video playback (vt_host_frames_out window) to avoid Prime X3 &
//     LPDDR5X Tier 2 pinning, lock LTPO to 60Hz (div=2), and allow GPU IFPC between light frames.

#ifndef NUWA_POWER_OPT_POLICY_H
#define NUWA_POWER_OPT_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_PWR_TOUCH_BOOST_MAX_NS   580000000ULL  /* Hard cap from touch edge (prevents 1080ms snowball) */
#define NUWA_PWR_STATIC_CUT_NS        120000000ULL  /* Flip age >= 120ms & low busy -> release boost early */
#define NUWA_PWR_STATIC_BUSY_PM       250u          /* Busy threshold (< 25%) for early static tail release */
#define NUWA_PWR_MEM_DOWN_ACTIVE_NS   320000000ULL  /* Active DDR Tier 2->1 down-hold (vs 960ms legacy) */
#define NUWA_PWR_MEM_DOWN_STATIC_NS   160000000ULL  /* Static DDR Tier 2->1 down-hold */
#define NUWA_PWR_MEM_DOWN_T0_NS       240000000ULL  /* Static DDR Tier 1->0 down-hold */
#define NUWA_PWR_GPU_EARLY_MIN_NS     180000000ULL  /* Min GPU touch boost before idle-frame early cut */
#define NUWA_PWR_GPU_IDLE_WINDOWS     6u            /* Consecutive idle 16ms windows (~96ms) */
#define NUWA_PWR_VIDEO_ACTIVE_NS      500000000ULL  /* VPU frames_out activity sliding window */
#define NUWA_PWR_IFPC_LIGHT_DISP_NS   250000000ULL  /* Tightened interactive display window for IFPC */
#define NUWA_PWR_USB_IDLE_AWAKE_MS    20u
#define NUWA_PWR_USB_IDLE_DARK_MS     150u

struct nuwa_video_tracker {
    uint32_t last_frames;
    uint32_t last_sessions;
    uint64_t last_adv_ns;
};

static inline void nuwa_video_tracker_init(struct nuwa_video_tracker *vt) {
    if (!vt) return;
    vt->last_frames = 0u;
    vt->last_sessions = 0u;
    vt->last_adv_ns = 0ULL;
}

static inline uint32_t nuwa_video_active_step(struct nuwa_video_tracker *vt,
                                              uint32_t sessions,
                                              uint32_t frames_out,
                                              uint64_t now_ns) {
    if (!vt) return 0u;
    if (sessions > 0u && frames_out != vt->last_frames) {
        vt->last_frames = frames_out;
        vt->last_sessions = sessions;
        vt->last_adv_ns = now_ns;
        return 1u;
    }
    vt->last_sessions = sessions;
    if (sessions == 0u || vt->last_adv_ns == 0ULL || now_ns < vt->last_adv_ns) {
        return 0u;
    }
    return ((now_ns - vt->last_adv_ns) <= NUWA_PWR_VIDEO_ACTIVE_NS) ? 1u : 0u;
}

/* Compute next WI/Prime boost deadline strictly anchored to the touch/overrun edge (never snowballs). */
static inline uint64_t nuwa_pwr_sched_boost_edge(uint64_t cur_until_ns,
                                                 uint64_t now_ns,
                                                 uint32_t is_edge,
                                                 uint32_t is_static_cut) {
    if (is_edge) {
        const uint64_t next = now_ns + NUWA_PWR_TOUCH_BOOST_MAX_NS;
        return (next > cur_until_ns) ? next : cur_until_ns;
    }
    if (is_static_cut && cur_until_ns > now_ns) {
        return now_ns;
    }
    return cur_until_ns;
}

/* Decide early release of CPU/GPU touch boost tail when gesture has clearly stopped. */
static inline uint32_t nuwa_pwr_should_cut_boost(uint64_t elapsed_since_touch_ns,
                                                 uint64_t flip_age_ns,
                                                 uint32_t busy_pm,
                                                 uint32_t idle_windows) {
    if (elapsed_since_touch_ns < NUWA_PWR_GPU_EARLY_MIN_NS) return 0u;
    if (flip_age_ns < NUWA_PWR_STATIC_CUT_NS) return 0u;
    if (busy_pm >= NUWA_PWR_STATIC_BUSY_PM) return 0u;
    return (idle_windows >= NUWA_PWR_GPU_IDLE_WINDOWS) ? 1u : 0u;
}

/* LPDDR5X BCM tier cap & graded down-hold duration (ns). */
static inline uint32_t nuwa_pwr_mem_tier_cap(uint32_t want_tier,
                                             uint32_t video_active,
                                             uint32_t boost_active) {
    if (video_active && !boost_active && want_tier > 1u) {
        return 1u;
    }
    return want_tier;
}

static inline uint64_t nuwa_pwr_mem_down_hold_ns(uint32_t display_on,
                                                 uint32_t cur_tier,
                                                 uint32_t frame_idle) {
    if (!display_on) return 0ULL;
    if (cur_tier >= 2u) {
        return frame_idle ? NUWA_PWR_MEM_DOWN_STATIC_NS : NUWA_PWR_MEM_DOWN_ACTIVE_NS;
    }
    return frame_idle ? NUWA_PWR_MEM_DOWN_T0_NS : NUWA_PWR_MEM_DOWN_ACTIVE_NS;
}

/* LTPO autorefresh divider choice (1=120Hz, 2=60Hz, 4=30Hz) with video 60Hz lock. */
static inline uint32_t nuwa_pwr_ltpo_target_div(uint32_t display_on,
                                                uint32_t boost_active,
                                                uint32_t video_active,
                                                uint32_t quiet_idle,
                                                uint64_t static_idle_ns) {
    if (!display_on || boost_active) return 1u;
    if (video_active) return 2u;
    if (quiet_idle) {
        if (static_idle_ns >= 5000000000ULL) return 4u;
        if (static_idle_ns >= 2000000000ULL) return 2u;
    }
    return 1u;
}

/* Decouple low-load display refresh / 60fps video from heavy 3D rendering so IFPC can engage. */
static inline uint32_t nuwa_pwr_gpu_interactive(uint32_t active_ring,
                                                uint32_t disp_on,
                                                uint32_t touch_or_wake,
                                                uint32_t cur_opp,
                                                uint32_t busy_pm,
                                                uint32_t light_active,
                                                uint32_t video_active,
                                                uint64_t disp_age_ns) {
    if (!disp_on) return 0u;
    if (active_ring || touch_or_wake || cur_opp >= 5u || busy_pm >= 250u) return 1u;
    if (light_active && !video_active && disp_age_ns <= NUWA_PWR_IFPC_LIGHT_DISP_NS) return 1u;
    return 0u;
}

/* Adaptive usbDebugThread sleep interval (ms) when no RX/TX command is active. */
static inline uint32_t nuwa_pwr_usb_poll_ms(uint32_t active_io,
                                            uint32_t display_on,
                                            uint32_t host_connected) {
    if (active_io) return 4u;
    if (!display_on) return NUWA_PWR_USB_IDLE_DARK_MS;
    return host_connected ? NUWA_PWR_USB_IDLE_AWAKE_MS : 50u;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_POWER_OPT_POLICY_H */
