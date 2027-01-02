// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 core for ShengUfs + RamBlock cross-thread true async R/W concurrency (#33).
// Provides:
//   - Lockless CAS 31-slot bitmap allocator with single & multi-chunk write fairness cap
//     (<= 16 writes, >= 15 reads, slot 31 reserved for panic)
//   - Thread-agnostic WriteFlushGate state machine (replaces XNU thread-owned IORWLock flushRw
//     across cross-thread async write submit -> ufs-completion preCb -> flushStore barrier)
//   - Poisoned-slot isolation (timed-out/fatal slots never return to free_mask -> no late-DMA UAF)
//   - O(1) ISR async completion harvest (atomic clear from active_async_mask -> zero duplicate wakeups)
//   - Watchdog CAS timeout claim mutual exclusion
//   - Response validation matrix (OCS, UPIU type/tag, residual, SCSI CHECK/BUSY/TASK_SET_FULL)
//   - Bounded burst error log limiter
//   - Multi-chunk request group tracker (guarantees callback runs only after ALL in-flight chunks finish)

#ifndef NUWA_UFS_ASYNC_CORE_H
#define NUWA_UFS_ASYNC_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_UFS_POOL_SLOTS          31u
#define NUWA_UFS_PANIC_SLOT          31u
#define NUWA_UFS_POOL_MASK           0x7fffffffu
#define NUWA_UFS_WRITE_CAP           16u
#define NUWA_UFS_ADAPTIVE_SPIN_SLOTS 6u
#define NUWA_UFS_MAX_BUSY_RETRIES    6u
#define NUWA_UFS_LOG_BURST           16u
#define NUWA_UFS_ASYNC_MAX_REQS      32u
#define NUWA_UFS_ASYNC_CHUNK_BLOCKS  256u /* 1 MiB per UFSHCI slot (kXferMax) */
#define NUWA_UFS_ASYNC_MAX_CHUNKS    4u   /* 4 * 1 MiB = 4 MiB max per async bio */
#define NUWA_RB_MAX_RANGES           64u

/* 3-state IRQ policy for hostDescIssue() */
#define NUWA_UFS_IRQ_COALESCED       0
#define NUWA_UFS_IRQ_IMM             1
#define NUWA_UFS_IRQ_AUTO            (-1)

/* Shared-READ / Exclusive-WRITE page range lock table for RamBlock. */
struct nuwa_rb_range {
	uint64_t first;
	uint64_t last;
	uint8_t  used;
	uint8_t  is_write;
};

struct nuwa_rb_range_table {
	struct nuwa_rb_range slots[NUWA_RB_MAX_RANGES];
};

static inline void nuwa_rb_range_init(struct nuwa_rb_range_table *t) {
	if (!t) return;
	for (uint32_t k = 0u; k < NUWA_RB_MAX_RANGES; ++k) {
		t->slots[k].first = 0u;
		t->slots[k].last = 0u;
		t->slots[k].used = 0u;
		t->slots[k].is_write = 0u;
	}
}

/* Returns acquired slot in [0..NUWA_RB_MAX_RANGES-1], or -1 on conflict/full.
 * Caller serializes with rangeLock. */
static inline int nuwa_rb_range_try_acquire(struct nuwa_rb_range_table *t,
                                            uint64_t first,
                                            uint64_t last,
                                            bool is_write) {
	if (!t || first > last) return -1;
	int free_slot = -1;
	for (uint32_t k = 0u; k < NUWA_RB_MAX_RANGES; ++k) {
		const struct nuwa_rb_range *r = &t->slots[k];
		if (!r->used) {
			if (free_slot < 0) free_slot = (int)k;
			continue;
		}
		if (r->first <= last && first <= r->last) {
			if (is_write || r->is_write) {
				return -1;
			}
		}
	}
	if (free_slot < 0) return -1;
	t->slots[free_slot].first = first;
	t->slots[free_slot].last = last;
	t->slots[free_slot].used = 1u;
	t->slots[free_slot].is_write = is_write ? 1u : 0u;
	return free_slot;
}

static inline void nuwa_rb_range_release(struct nuwa_rb_range_table *t, int slot) {
	if (!t || slot < 0 || (uint32_t)slot >= NUWA_RB_MAX_RANGES) return;
	t->slots[slot].used = 0u;
	t->slots[slot].is_write = 0u;
}

static inline bool nuwa_ufs_want_imm_irq(int force_imm_irq,
                                         int iacr_enabled,
                                         uint32_t active_slots,
                                         uint32_t thresh) {
	if (force_imm_irq > 0) return true;
	if (force_imm_irq == 0) return false;
	return (!iacr_enabled) || (active_slots < thresh);
}

static inline bool nuwa_persist_block_is_blank(const uint8_t *block, uint32_t len) {
	if (!block || len == 0u) return false;
	const uint8_t first = block[0];
	if (first != 0x00u && first != 0xffu) return false;
	for (uint32_t i = 1u; i < len; ++i) {
		if (block[i] != first) return false;
	}
	return true;
}

enum nuwa_ufs_res {
	NUWA_UFS_RES_OK         = 0,
	NUWA_UFS_RES_RETRY_BUSY = 1,
	NUWA_UFS_RES_IO_ERR     = 2,
	NUWA_UFS_RES_FATAL      = 3,
};

struct nuwa_ufs_pool {
	volatile uint32_t free_mask;
	volatile uint32_t write_inflight;
	volatile uint32_t active_async_mask;
	volatile uint32_t pending_async_mask;
	volatile uint32_t poisoned_mask;
	volatile uint32_t quarantined_mask;
	volatile uint32_t host_poisoned;
	volatile uint32_t err_log_count;
	volatile uint32_t slot_gen[32];
};

struct nuwa_ufs_req_group {
	uint32_t          total_chunks;
	volatile uint32_t done_chunks;
	volatile int32_t  first_err;
	volatile uint32_t quarantined;
};

/* Thread-agnostic writer/flush drain gate replacing cross-thread IORWLock.
 * Callers serialize state transitions under a short mutex (never held across I/O):
 *   - Writers enter on submitting thread (blocked when flush_active or flush_waiters > 0)
 *     and leave on ufs-completion preCb thread AFTER UFS WRITE(10) + overlay.commitRun().
 *   - Flushers (SYNCHRONIZE_CACHE / timer / stop) increment flush_waiters, wait until
 *     active_writers == 0 && flush_active == 0, run overlay.flush(), then wake next
 *     flusher (wake mask bit 0) or all waiting writers (wake mask bit 1). */
#define NUWA_UFS_WFG_WAKE_FLUSHER (1u << 0)
#define NUWA_UFS_WFG_WAKE_WRITERS (1u << 1)

struct nuwa_ufs_write_flush_gate {
	uint32_t active_writers;
	uint32_t flush_waiters;
	uint32_t flush_active;
};

static inline void nuwa_ufs_wfg_init(struct nuwa_ufs_write_flush_gate *g) {
	if (!g) return;
	g->active_writers = 0u;
	g->flush_waiters = 0u;
	g->flush_active = 0u;
}

static inline bool nuwa_ufs_wfg_try_enter_write(struct nuwa_ufs_write_flush_gate *g) {
	if (!g) return false;
	if (g->flush_active != 0u || g->flush_waiters != 0u) return false;
	g->active_writers++;
	return true;
}

/* Returns true iff the last active writer just drained while a flush is waiting. */
static inline bool nuwa_ufs_wfg_leave_write(struct nuwa_ufs_write_flush_gate *g) {
	if (!g || g->active_writers == 0u) return false;
	g->active_writers--;
	return (g->active_writers == 0u) && (g->flush_waiters > 0u);
}

static inline void nuwa_ufs_wfg_begin_flush_wait(struct nuwa_ufs_write_flush_gate *g) {
	if (!g) return;
	g->flush_waiters++;
}

static inline bool nuwa_ufs_wfg_try_enter_flush(struct nuwa_ufs_write_flush_gate *g) {
	if (!g || g->flush_waiters == 0u) return false;
	if (g->active_writers != 0u || g->flush_active != 0u) return false;
	g->flush_waiters--;
	g->flush_active = 1u;
	return true;
}

static inline uint32_t nuwa_ufs_wfg_leave_flush(struct nuwa_ufs_write_flush_gate *g) {
	if (!g) return 0u;
	g->flush_active = 0u;
	if (g->flush_waiters > 0u) return NUWA_UFS_WFG_WAKE_FLUSHER;
	return NUWA_UFS_WFG_WAKE_WRITERS;
}

/* Compute chunk count in [1..NUWA_UFS_ASYNC_MAX_CHUNKS] for an async transfer, or 0 if unsupported. */
static inline uint32_t nuwa_ufs_calc_async_chunks(uint32_t blocks, uint32_t max_chunk_blocks) {
	if (blocks == 0u || max_chunk_blocks == 0u) return 0u;
	const uint64_t cap = (uint64_t)NUWA_UFS_ASYNC_MAX_CHUNKS * (uint64_t)max_chunk_blocks;
	if ((uint64_t)blocks > cap) return 0u;
	return (blocks + max_chunk_blocks - 1u) / max_chunk_blocks;
}

static inline void nuwa_ufs_pool_init(struct nuwa_ufs_pool *p, uint32_t usable_slots) {
	if (!p) return;
	if (usable_slots > NUWA_UFS_POOL_SLOTS) usable_slots = NUWA_UFS_POOL_SLOTS;
	const uint32_t mask = (usable_slots == 32u) ? 0xffffffffu : ((1u << usable_slots) - 1u);
	__atomic_store_n(&p->free_mask, mask & NUWA_UFS_POOL_MASK, __ATOMIC_RELEASE);
	__atomic_store_n(&p->write_inflight, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->active_async_mask, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->pending_async_mask, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->poisoned_mask, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->quarantined_mask, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->host_poisoned, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&p->err_log_count, 0u, __ATOMIC_RELEASE);
	for (uint32_t i = 0u; i < 32u; ++i) {
		__atomic_store_n(&p->slot_gen[i], 0u, __ATOMIC_RELEASE);
	}
}

static inline uint32_t nuwa_ufs_pool_bump_gen(struct nuwa_ufs_pool *p, int slot) {
	if (!p || slot < 0 || (uint32_t)slot >= 32u) return 0u;
	return __atomic_add_fetch(&p->slot_gen[(uint32_t)slot], 1u, __ATOMIC_ACQ_REL);
}

static inline bool nuwa_ufs_pool_try_reserve_writes(struct nuwa_ufs_pool *p, uint32_t count) {
	if (!p || count == 0u || count > NUWA_UFS_WRITE_CAP) return false;
	if (__atomic_load_n(&p->host_poisoned, __ATOMIC_ACQUIRE) != 0u) return false;
	uint32_t w = __atomic_load_n(&p->write_inflight, __ATOMIC_ACQUIRE);
	for (;;) {
		if (w > NUWA_UFS_WRITE_CAP - count) return false;
		if (__atomic_compare_exchange_n(&p->write_inflight, &w, w + count, false,
		                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			return true;
		}
	}
}

static inline void nuwa_ufs_pool_release_writes(struct nuwa_ufs_pool *p, uint32_t count) {
	if (!p || count == 0u) return;
	__atomic_fetch_sub(&p->write_inflight, count, __ATOMIC_ACQ_REL);
}

// Returns slot in [0..30], or -1 if host poisoned / pool empty / write cap reached.
static inline int nuwa_ufs_pool_try_take(struct nuwa_ufs_pool *p, bool is_write) {
	if (!p) return -1;
	if (__atomic_load_n(&p->host_poisoned, __ATOMIC_ACQUIRE) != 0u) return -1;

	if (is_write && !nuwa_ufs_pool_try_reserve_writes(p, 1u)) {
		return -1;
	}

	uint32_t avail = __atomic_load_n(&p->free_mask, __ATOMIC_ACQUIRE);
	for (;;) {
		const uint32_t pool_avail = avail & NUWA_UFS_POOL_MASK;
		if (pool_avail == 0u) {
			if (is_write) nuwa_ufs_pool_release_writes(p, 1u);
			return -1;
		}
		const int slot = __builtin_ctz(pool_avail);
		const uint32_t bit = 1u << (uint32_t)slot;
		if (__atomic_compare_exchange_n(&p->free_mask, &avail, avail & ~bit, false,
		                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			if (__atomic_load_n(&p->host_poisoned, __ATOMIC_ACQUIRE) != 0u) {
				__atomic_fetch_or(&p->free_mask, bit, __ATOMIC_RELEASE);
				if (is_write) nuwa_ufs_pool_release_writes(p, 1u);
				return -1;
			}
			return slot;
		}
	}
}

static inline void nuwa_ufs_pool_give(struct nuwa_ufs_pool *p, int slot, bool is_write) {
	if (!p || slot < 0 || (uint32_t)slot >= NUWA_UFS_POOL_SLOTS) return;
	const uint32_t bit = 1u << (uint32_t)slot;
	if ((__atomic_load_n(&p->poisoned_mask, __ATOMIC_ACQUIRE) & bit) == 0u) {
		__atomic_fetch_or(&p->free_mask, bit, __ATOMIC_RELEASE);
	}
	if (is_write) {
		nuwa_ufs_pool_release_writes(p, 1u);
	}
}

// Poison a timed-out or fatally stuck entry: NEVER return it to free_mask (prevents late-DMA UAF).
static inline void nuwa_ufs_pool_poison_slot(struct nuwa_ufs_pool *p, int slot, bool is_write) {
	if (!p || slot < 0 || (uint32_t)slot >= 32u) return;
	const uint32_t bit = 1u << (uint32_t)slot;
	__atomic_fetch_or(&p->poisoned_mask, bit, __ATOMIC_RELEASE);
	__atomic_fetch_and(&p->active_async_mask, ~bit, __ATOMIC_RELEASE);
	__atomic_fetch_and(&p->free_mask, ~bit, __ATOMIC_RELEASE);
	if (is_write) {
		nuwa_ufs_pool_release_writes(p, 1u);
	}
}

static inline void nuwa_ufs_pool_quarantine_slot(struct nuwa_ufs_pool *p, int slot, bool is_write) {
	if (!p || slot < 0 || (uint32_t)slot >= 32u) return;
	const uint32_t bit = 1u << (uint32_t)slot;
	__atomic_fetch_or(&p->quarantined_mask, bit, __ATOMIC_RELEASE);
	__atomic_fetch_or(&p->poisoned_mask, bit, __ATOMIC_RELEASE);
	__atomic_fetch_and(&p->active_async_mask, ~bit, __ATOMIC_RELEASE);
	__atomic_fetch_and(&p->free_mask, ~bit, __ATOMIC_RELEASE);
	__atomic_store_n(&p->host_poisoned, 1u, __ATOMIC_RELEASE);
	if (is_write) {
		nuwa_ufs_pool_release_writes(p, 1u);
	}
}

#define NUWA_UFS_OCS_BUDGET_US 500ULL

static inline uint32_t nuwa_ufs_pool_mark_async_active(struct nuwa_ufs_pool *p, int slot) {
	if (!p || slot < 0 || (uint32_t)slot >= 32u) return 0u;
	return __atomic_fetch_or(&p->active_async_mask, 1u << (uint32_t)slot, __ATOMIC_ACQ_REL);
}

static inline uint32_t nuwa_ufs_pool_mark_async_active_mask(struct nuwa_ufs_pool *p, uint32_t mask) {
	if (!p || mask == 0u) return 0u;
	return __atomic_fetch_or(&p->active_async_mask, mask, __ATOMIC_ACQ_REL);
}

static inline int nuwa_ufs_ocs_elapsed_expired(uint64_t start_us, uint64_t now_us, uint64_t budget_us) {
	if (start_us == 0ULL || now_us < start_us) return 0;
	return ((now_us - start_us) >= budget_us) ? 1 : 0;
}

// ISR/watchdog helper: only considers bits present in `eligible_mask` (snapshotted BEFORE reading
// UTRLDBR with a barrier). Guarantees newly submitted bits racing with a CAS retry are NEVER
// harvested against a stale doorbell snapshot.
static inline uint32_t nuwa_ufs_isr_harvest_async_eligible(struct nuwa_ufs_pool *p,
                                                           uint32_t eligible_mask,
                                                           uint32_t utrldbr) {
	if (!p) return 0u;
	const uint32_t target = eligible_mask & ~utrldbr;
	if (target == 0u) return 0u;
	uint32_t active = __atomic_load_n(&p->active_async_mask, __ATOMIC_ACQUIRE);
	for (;;) {
		const uint32_t done = active & target;
		if (done == 0u) return 0u;
		if (__atomic_compare_exchange_n(&p->active_async_mask, &active, active & ~done, false,
		                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			__atomic_fetch_or(&p->pending_async_mask, done, __ATOMIC_RELEASE);
			return done;
		}
	}
}

// Convenience wrapper; kernel callers with HW doorbell MUST snapshot eligible_mask before read32(0x58).
static inline uint32_t nuwa_ufs_isr_harvest_async(struct nuwa_ufs_pool *p, uint32_t utrldbr) {
	if (!p) return 0u;
	const uint32_t eligible = __atomic_load_n(&p->active_async_mask, __ATOMIC_ACQUIRE);
	return nuwa_ufs_isr_harvest_async_eligible(p, eligible, utrldbr);
}

static inline uint32_t nuwa_ufs_take_pending_async(struct nuwa_ufs_pool *p) {
	if (!p) return 0u;
	return __atomic_exchange_n(&p->pending_async_mask, 0u, __ATOMIC_ACQ_REL);
}

// Watchdog mutual-exclusion claim (P0-2): atomically clears active bit and returns true ONLY if
// watchdog won the race against hostInterrupt()/nuwa_ufs_isr_harvest_async().
static inline bool nuwa_ufs_pool_claim_timeout(struct nuwa_ufs_pool *p, int entry) {
	if (!p || entry < 0 || (uint32_t)entry >= 32u) return false;
	const uint32_t bit = 1u << (uint32_t)entry;
	return (__atomic_fetch_and(&p->active_async_mask, ~bit, __ATOMIC_ACQ_REL) & bit) != 0u;
}

// Generation-checked watchdog timeout claim (P0-1 ABA fix): refuses to cancel a slot whose
// generation counter changed because the original request completed and the slot was reused.
static inline bool nuwa_ufs_pool_claim_timeout_gen(struct nuwa_ufs_pool *p, int entry, uint32_t expected_gen) {
	if (!p || entry < 0 || (uint32_t)entry >= 32u) return false;
	const uint32_t bit = 1u << (uint32_t)entry;
	uint32_t active = __atomic_load_n(&p->active_async_mask, __ATOMIC_ACQUIRE);
	for (;;) {
		if ((active & bit) == 0u) return false;
		if (__atomic_load_n(&p->slot_gen[(uint32_t)entry], __ATOMIC_ACQUIRE) != expected_gen) {
			return false;
		}
		if (__atomic_compare_exchange_n(&p->active_async_mask, &active, active & ~bit, false,
		                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			if (__atomic_load_n(&p->slot_gen[(uint32_t)entry], __ATOMIC_ACQUIRE) != expected_gen) {
				return false;
			}
			return true;
		}
	}
}

/* Error code passed to preCb/cb when a timed-out slot is quarantined (hardware did not clear
 * UTRLDBR): upper layers must drain WriteFlushGate/rangeLock/inflight to avoid permanent deadlock,
 * while leaking/quarantining DMA bounce buffers so late DMA cannot corrupt reused memory. */
#define NUWA_UFS_ERR_QUARANTINED (-58) /* -ESHUTDOWN */

static inline enum nuwa_ufs_res nuwa_ufs_validate_response_ex(uint32_t ocs,
                                                              uint8_t upiu_type,
                                                              uint8_t upiu_flags,
                                                              uint8_t upiu_lun,
                                                              uint8_t upiu_tag,
                                                              uint8_t expected_tag,
                                                              uint8_t upiu_resp,
                                                              uint8_t scsi_status,
                                                              uint32_t residual) {
	if (ocs != 0u) {
		return NUWA_UFS_RES_IO_ERR;
	}
	if ((upiu_type & 0x3fu) != 0x21u) { /* UPIU_TRANSACTION_RESPONSE */
		return NUWA_UFS_RES_FATAL;
	}
	if (upiu_tag != expected_tag) {
		return NUWA_UFS_RES_FATAL;
	}
	if (upiu_lun != 0u) {
		return NUWA_UFS_RES_FATAL;
	}
	if (upiu_resp != 0u) {
		return NUWA_UFS_RES_IO_ERR;
	}
	if (scsi_status == 0x08u || scsi_status == 0x28u) { /* BUSY or TASK SET FULL */
		return NUWA_UFS_RES_RETRY_BUSY;
	}
	if (scsi_status == 0x02u) { /* CHECK CONDITION: do NOT poison host */
		return NUWA_UFS_RES_IO_ERR;
	}
	if (scsi_status != 0u || residual != 0u || (upiu_flags & 0x60u) != 0u) {
		return NUWA_UFS_RES_IO_ERR;
	}
	return NUWA_UFS_RES_OK;
}

static inline enum nuwa_ufs_res nuwa_ufs_validate_response(uint32_t ocs,
                                                           uint8_t upiu_type,
                                                           uint8_t upiu_tag,
                                                           uint8_t expected_tag,
                                                           uint8_t upiu_resp,
                                                           uint8_t scsi_status,
                                                           uint32_t residual) {
	return nuwa_ufs_validate_response_ex(ocs, upiu_type, 0u, 0u, upiu_tag, expected_tag,
	                                     upiu_resp, scsi_status, residual);
}

#define NUWA_UFS_CB_RING_CAP 128u
#define NUWA_UFS_CB_RING_MASK (NUWA_UFS_CB_RING_CAP - 1u)

struct nuwa_ufs_cb_item {
	void (*cb)(void *ctx, int status);
	void *ctx;
	int status;
};

struct nuwa_ufs_cb_ring {
	struct nuwa_ufs_cb_item items[NUWA_UFS_CB_RING_CAP];
	uint32_t head;
	uint32_t tail;
};

static inline void nuwa_ufs_cb_ring_init(struct nuwa_ufs_cb_ring *r) {
	if (!r) return;
	r->head = 0u;
	r->tail = 0u;
}

static inline bool nuwa_ufs_cb_ring_push(struct nuwa_ufs_cb_ring *r,
                                         void (*cb)(void *, int), void *ctx, int status) {
	if (!r || !cb) return false;
	const uint32_t next = (r->head + 1u) & NUWA_UFS_CB_RING_MASK;
	if (next == r->tail) return false;
	r->items[r->head].cb = cb;
	r->items[r->head].ctx = ctx;
	r->items[r->head].status = status;
	r->head = next;
	return true;
}

static inline bool nuwa_ufs_cb_ring_pop(struct nuwa_ufs_cb_ring *r, struct nuwa_ufs_cb_item *out) {
	if (!r || !out || r->head == r->tail) return false;
	*out = r->items[r->tail];
	r->tail = (r->tail + 1u) & NUWA_UFS_CB_RING_MASK;
	return true;
}

static inline bool nuwa_ufs_should_log_err(struct nuwa_ufs_pool *p) {
	if (!p) return false;
	uint32_t c = __atomic_load_n(&p->err_log_count, __ATOMIC_RELAXED);
	for (;;) {
		if (c >= NUWA_UFS_LOG_BURST) return false;
		if (__atomic_compare_exchange_n(&p->err_log_count, &c, c + 1u, false,
		                                __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
			return true;
		}
	}
}

static inline void nuwa_ufs_req_group_init(struct nuwa_ufs_req_group *g, uint32_t total_chunks) {
	if (!g) return;
	g->total_chunks = total_chunks;
	__atomic_store_n(&g->done_chunks, 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&g->first_err, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&g->quarantined, 0u, __ATOMIC_RELEASE);
}

static inline void nuwa_ufs_req_group_mark_quarantined(struct nuwa_ufs_req_group *g) {
	if (!g) return;
	__atomic_store_n(&g->quarantined, 1u, __ATOMIC_RELEASE);
}

// Returns true ONLY when the final chunk completes (ensuring caller never frees DMA buffers early).
static inline bool nuwa_ufs_req_group_chunk_done(struct nuwa_ufs_req_group *g, int32_t err) {
	if (!g) return true;
	if (err != 0) {
		int32_t expected = 0;
		__atomic_compare_exchange_n(&g->first_err, &expected, err, false,
		                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
	}
	const uint32_t done = __atomic_fetch_add(&g->done_chunks, 1u, __ATOMIC_ACQ_REL) + 1u;
	return done >= g->total_chunks;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_UFS_ASYNC_CORE_H */
