/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Pure-C11 static PID 1 [exec:launchd, exec:SpringBoard] wait_event / kernel stack /
 * user syscall + cs_native4k_* progress tracer (#9).
 *
 * Lifecycle:
 *   NUWA_PID1_IDLE (0) -> NUWA_PID1_ACTIVE (1) at exec:launchd
 *                      -> NUWA_PID1_STOPPED (2) at exec:SpringBoard (auto-off, zero steady-state cost)
 */
#ifndef NUWA_PID1_TRACE_CORE_H
#define NUWA_PID1_TRACE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_PID1_MAX_SAMPLES 96u
#define NUWA_PID1_KFRAMES     8u

#define NUWA_PID1_IDLE    0u
#define NUWA_PID1_ACTIVE  1u
#define NUWA_PID1_STOPPED 2u

#define NUWA_PID1_SRC_WAIT    1u /* 250ms worker TH_WAIT scan */
#define NUWA_PID1_SRC_IRQ_EL1 2u /* 250ms rate-limited IRQ landing on PID 1 in EL1 */
#define NUWA_PID1_SRC_IRQ_EL0 3u /* 250ms rate-limited IRQ landing on PID 1 in EL0 */

struct nuwa_pid1_cs4k_point {
	uint64_t ready_blobs;
	uint64_t parallel_blobs;
	uint64_t full_blocks;
	uint64_t bytes;
	uint64_t read_ticks;
	uint64_t hash_ticks;
	uint64_t wall_ticks;
};

struct nuwa_pid1_sample {
	uint64_t cntpct;
	uint8_t  source;
	uint8_t  block_hint;
	int16_t  sched_pri;
	uint16_t thread_count;
	uint8_t  running_count;
	uint8_t  waiting_count;
	uint32_t th_state;
	uint64_t wait_event;
	uint64_t user_pc;
	uint64_t user_lr;
	int64_t  syscall_x16;
	uint64_t kframes[NUWA_PID1_KFRAMES];
	uint32_t cs_blobs;
	uint32_t cs_blocks;
	uint64_t cs_bytes;
};

struct nuwa_pid1_trace_table {
	uint32_t phase; /* NUWA_PID1_{IDLE,ACTIVE,STOPPED} */
	uint32_t count;
	uint32_t dropped;
	uint64_t cntfrq;
	uint64_t tb_hz;
	uint64_t epoch_cntpct;
	uint64_t start_cntpct;
	uint64_t stop_cntpct;
	uint64_t last_irq_cntpct;
	struct nuwa_pid1_cs4k_point cs_start;
	struct nuwa_pid1_cs4k_point cs_stop;
	struct nuwa_pid1_sample samples[NUWA_PID1_MAX_SAMPLES];
};

static inline uint64_t nuwa_pid1_ticks_to_ms(uint64_t ticks, uint64_t hz) {
	if (hz == 0ULL) {
		return 0ULL;
	}
	unsigned __int128 num = (unsigned __int128)ticks * 1000u + (hz / 2ULL);
	return (uint64_t)(num / (unsigned __int128)hz);
}

/*
 * Safe bounded AArch64 frame-pointer unwinder for a kernel stack [stack_low, stack_low + stack_size).
 * Enforces:
 *   1. Non-zero stack_low and stack_size >= 16, no uintptr_t wrap.
 *   2. 16-byte frame alignment (!(fp & 15)).
 *   3. Full 16-byte [next_fp, lr] frame inside [stack_low, stack_low + stack_size - 16].
 *   4. Strictly increasing next_fp > fp (guarantees termination in finite steps, no cycles).
 */
typedef int (*nuwa_pid1_read_frame_fn)(void *ctx, uint64_t fp, uint64_t out_pair[2]);

static inline unsigned nuwa_pid1_unwind_fp_bounded(uint64_t initial_pc_or_lr,
                                                   uint64_t initial_fp,
                                                   uintptr_t stack_low,
                                                   size_t stack_size,
                                                   nuwa_pid1_read_frame_fn read_fn,
                                                   void *ctx,
                                                   uint64_t *out_frames,
                                                   unsigned max_frames) {
	if (!out_frames || max_frames == 0u) {
		return 0u;
	}
	memset(out_frames, 0, (size_t)max_frames * sizeof(uint64_t));
	unsigned n = 0u;
	if (initial_pc_or_lr != 0ULL) {
		out_frames[n++] = initial_pc_or_lr;
	}
	if (!read_fn || stack_low == 0u || stack_size < 16u ||
	    (uint64_t)stack_low > UINT64_MAX - (uint64_t)stack_size) {
		return n;
	}
	const uint64_t low = (uint64_t)stack_low;
	const uint64_t max_fp = low + (uint64_t)stack_size - 16ULL;
	uint64_t fp = initial_fp;
	while (n < max_frames) {
		if (fp < low || fp > max_fp || (fp & 15ULL) != 0ULL) {
			break;
		}
		uint64_t pair[2] = {0ULL, 0ULL};
		if (read_fn(ctx, fp, pair) != 0) {
			break;
		}
		if (pair[1] == 0ULL) {
			break;
		}
		out_frames[n++] = pair[1];
		if (pair[0] <= fp) {
			break;
		}
		fp = pair[0];
	}
	return n;
}

static inline bool nuwa_pid1_arm(struct nuwa_pid1_trace_table *t,
                                 uint64_t now_cntpct,
                                 uint64_t epoch_cntpct,
                                 uint64_t cntfrq,
                                 uint64_t tb_hz,
                                 const struct nuwa_pid1_cs4k_point *cs0) {
	if (!t) {
		return false;
	}
	uint32_t expected = NUWA_PID1_IDLE;
	if (!__atomic_compare_exchange_n(&t->phase, &expected, NUWA_PID1_MAX_SAMPLES /* transient init */,
	                                 false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		return false;
	}
	t->count = 0u;
	t->dropped = 0u;
	t->cntfrq = cntfrq;
	t->tb_hz = tb_hz ? tb_hz : cntfrq;
	t->epoch_cntpct = epoch_cntpct;
	t->start_cntpct = now_cntpct;
	t->stop_cntpct = 0ULL;
	t->last_irq_cntpct = 0ULL;
	if (cs0) {
		t->cs_start = *cs0;
	} else {
		memset(&t->cs_start, 0, sizeof(t->cs_start));
	}
	memset(&t->cs_stop, 0, sizeof(t->cs_stop));
	__atomic_store_n(&t->phase, NUWA_PID1_ACTIVE, __ATOMIC_RELEASE);
	return true;
}

static inline bool nuwa_pid1_stop(struct nuwa_pid1_trace_table *t,
                                  uint64_t now_cntpct,
                                  const struct nuwa_pid1_cs4k_point *cs1) {
	if (!t) {
		return false;
	}
	uint32_t expected = NUWA_PID1_ACTIVE;
	if (!__atomic_compare_exchange_n(&t->phase, &expected, NUWA_PID1_STOPPED,
	                                 false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		return false;
	}
	t->stop_cntpct = now_cntpct;
	if (cs1) {
		t->cs_stop = *cs1;
	}
	return true;
}

/* Rate-limit gate for IRQ-side TH_RUN sampling (e.g. min_delta_ticks = cntfrq / 4 for 250ms). */
static inline bool nuwa_pid1_irq_claim_slot_time(struct nuwa_pid1_trace_table *t,
                                                 uint64_t now_cntpct,
                                                 uint64_t min_delta_ticks) {
	if (!t || __atomic_load_n(&t->phase, __ATOMIC_RELAXED) != NUWA_PID1_ACTIVE) {
		return false;
	}
	uint64_t prev = __atomic_load_n(&t->last_irq_cntpct, __ATOMIC_RELAXED);
	if (prev != 0ULL && now_cntpct < prev + min_delta_ticks) {
		return false;
	}
	return __atomic_compare_exchange_n(&t->last_irq_cntpct, &prev, now_cntpct,
	                                   false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static inline bool nuwa_pid1_record(struct nuwa_pid1_trace_table *t,
                                    const struct nuwa_pid1_sample *s) {
	if (!t || !s) {
		return false;
	}
	if (__atomic_load_n(&t->phase, __ATOMIC_ACQUIRE) != NUWA_PID1_ACTIVE) {
		return false;
	}
	uint32_t idx = __atomic_fetch_add(&t->count, 1u, __ATOMIC_RELAXED);
	if (idx >= NUWA_PID1_MAX_SAMPLES) {
		__atomic_store_n(&t->count, NUWA_PID1_MAX_SAMPLES, __ATOMIC_RELAXED);
		__atomic_fetch_add(&t->dropped, 1u, __ATOMIC_RELAXED);
		return false;
	}
	t->samples[idx] = *s;
	return true;
}

static inline int nuwa_pid1_format(const struct nuwa_pid1_trace_table *t,
                                   char *buf,
                                   size_t cap) {
	if (!t || !buf || cap == 0u) {
		return 0;
	}
	const uint32_t ph = __atomic_load_n(&t->phase, __ATOMIC_ACQUIRE);
	uint32_t n = __atomic_load_n(&t->count, __ATOMIC_ACQUIRE);
	if (n > NUWA_PID1_MAX_SAMPLES) {
		n = NUWA_PID1_MAX_SAMPLES;
	}
	const uint64_t start_ms = nuwa_pid1_ticks_to_ms(t->start_cntpct, t->cntfrq);
	const uint64_t stop_ms = t->stop_cntpct ? nuwa_pid1_ticks_to_ms(t->stop_cntpct, t->cntfrq) : 0ULL;
	const uint64_t win_ms = (stop_ms >= start_ms && t->stop_cntpct) ? (stop_ms - start_ms) : 0ULL;

	size_t off = 0u;
	int w = snprintf(buf + off, cap - off,
	                 "=== PID1 TRACE (phase=%u samples=%u drop=%u start=%llums stop=%llums win=%llums) ===\r\n",
	                 (unsigned)ph, (unsigned)n,
	                 (unsigned)__atomic_load_n(&t->dropped, __ATOMIC_RELAXED),
	                 (unsigned long long)start_ms,
	                 (unsigned long long)stop_ms,
	                 (unsigned long long)win_ms);
	if (w < 0) {
		buf[0] = '\0';
		return 0;
	}
	off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);

	if (off + 1u < cap) {
		const uint64_t d_blobs = (t->cs_stop.ready_blobs >= t->cs_start.ready_blobs)
		                             ? (t->cs_stop.ready_blobs - t->cs_start.ready_blobs) : 0ULL;
		const uint64_t d_par = (t->cs_stop.parallel_blobs >= t->cs_start.parallel_blobs)
		                           ? (t->cs_stop.parallel_blobs - t->cs_start.parallel_blobs) : 0ULL;
		const uint64_t d_blocks = (t->cs_stop.full_blocks >= t->cs_start.full_blocks)
		                              ? (t->cs_stop.full_blocks - t->cs_start.full_blocks) : 0ULL;
		const uint64_t d_bytes = (t->cs_stop.bytes >= t->cs_start.bytes)
		                             ? (t->cs_stop.bytes - t->cs_start.bytes) : 0ULL;
		const uint64_t d_rt = (t->cs_stop.read_ticks >= t->cs_start.read_ticks)
		                          ? (t->cs_stop.read_ticks - t->cs_start.read_ticks) : 0ULL;
		const uint64_t d_ht = (t->cs_stop.hash_ticks >= t->cs_start.hash_ticks)
		                          ? (t->cs_stop.hash_ticks - t->cs_start.hash_ticks) : 0ULL;
		const uint64_t d_wt = (t->cs_stop.wall_ticks >= t->cs_start.wall_ticks)
		                          ? (t->cs_stop.wall_ticks - t->cs_start.wall_ticks) : 0ULL;
		w = snprintf(buf + off, cap - off,
		             "PID1_CS4K blobs=+%llu(par=+%llu) blocks=+%llu MiB=+%llu "
		             "wall=%llums cpu_read=%llums cpu_hash=%llums\r\n",
		             (unsigned long long)d_blobs,
		             (unsigned long long)d_par,
		             (unsigned long long)d_blocks,
		             (unsigned long long)(d_bytes >> 20),
		             (unsigned long long)nuwa_pid1_ticks_to_ms(d_wt, t->tb_hz),
		             (unsigned long long)nuwa_pid1_ticks_to_ms(d_rt, t->tb_hz),
		             (unsigned long long)nuwa_pid1_ticks_to_ms(d_ht, t->tb_hz));
		if (w > 0) {
			off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
		}
	}

	for (uint32_t i = 0u; i < n && off + 1u < cap; ++i) {
		const struct nuwa_pid1_sample *s = &t->samples[i];
		const uint64_t soc_ms = nuwa_pid1_ticks_to_ms(s->cntpct, t->cntfrq);
		const char *src = (s->source == NUWA_PID1_SRC_WAIT) ? "WAIT" :
		                  (s->source == NUWA_PID1_SRC_IRQ_EL1) ? "IRQK" :
		                  (s->source == NUWA_PID1_SRC_IRQ_EL0) ? "IRQU" : "UNK ";
		w = snprintf(buf + off, cap - off,
		             "[%02u] %5llums %s th=%u(r%u/w%u) st=0x%x h=0x%x pri=%d "
		             "ev=0x%llx x16=%lld upc=0x%llx cs=%u/%lluM k:",
		             (unsigned)i,
		             (unsigned long long)soc_ms,
		             src,
		             (unsigned)s->thread_count,
		             (unsigned)s->running_count,
		             (unsigned)s->waiting_count,
		             (unsigned)s->th_state,
		             (unsigned)s->block_hint,
		             (int)s->sched_pri,
		             (unsigned long long)s->wait_event,
		             (long long)s->syscall_x16,
		             (unsigned long long)s->user_pc,
		             (unsigned)s->cs_blobs,
		             (unsigned long long)(s->cs_bytes >> 20));
		if (w < 0) {
			break;
		}
		off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
		for (unsigned k = 0u; k < NUWA_PID1_KFRAMES && s->kframes[k] != 0ULL && off + 1u < cap; ++k) {
			w = snprintf(buf + off, cap - off, " %llx", (unsigned long long)s->kframes[k]);
			if (w < 0) {
				break;
			}
			off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
		}
		if (off + 2u < cap) {
			buf[off++] = '\r';
			buf[off++] = '\n';
			buf[off] = '\0';
		}
	}

	if (off + 1u < cap) {
		w = snprintf(buf + off, cap - off, "=== END PID1 TRACE ===\r\n");
		if (w > 0) {
			off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
		}
	}
	return (int)off;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PID1_TRACE_CORE_H */
