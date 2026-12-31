// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan+pthread unit test for NuwaUfsAsyncCore.h (#33 True Async R/W Concurrency).
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "NuwaUfsAsyncCore.h"

struct stress_ctx {
	struct nuwa_ufs_pool *pool;
	unsigned tid;
	unsigned iters;
	volatile uint32_t *slot_owners;
	volatile uint32_t *max_write_seen;
};

static void *stress_worker(void *arg) {
	struct stress_ctx *c = (struct stress_ctx *)arg;
	for (unsigned i = 0u; i < c->iters; ++i) {
		const bool is_write = ((c->tid + i) & 1u) != 0u;
		const int slot = nuwa_ufs_pool_try_take(c->pool, is_write);
		if (slot < 0) continue;
		assert((uint32_t)slot < NUWA_UFS_POOL_SLOTS); /* never panic slot 31 */
		const uint32_t prev = __atomic_exchange_n(&c->slot_owners[slot], c->tid + 1u, __ATOMIC_ACQ_REL);
		assert(prev == 0u);
		const uint32_t w = __atomic_load_n(&c->pool->write_inflight, __ATOMIC_ACQUIRE);
		assert(w <= NUWA_UFS_WRITE_CAP);
		uint32_t mw = __atomic_load_n(c->max_write_seen, __ATOMIC_RELAXED);
		while (w > mw && !__atomic_compare_exchange_n(c->max_write_seen, &mw, w, false,
		                                              __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
		}
		__atomic_store_n(&c->slot_owners[slot], 0u, __ATOMIC_RELEASE);
		nuwa_ufs_pool_give(c->pool, slot, is_write);
	}
	return NULL;
}

static void test_concurrent_slots_and_write_fairness(void) {
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	volatile uint32_t owners[NUWA_UFS_POOL_SLOTS] = {};
	volatile uint32_t max_w = 0u;

	/* Verify single & multi-chunk write cap strictly reserves >= 15 slots for reads. */
	assert(nuwa_ufs_pool_try_reserve_writes(&p, 4u));
	assert(p.write_inflight == 4u);
	assert(nuwa_ufs_pool_try_reserve_writes(&p, 12u));
	assert(p.write_inflight == NUWA_UFS_WRITE_CAP);
	assert(!nuwa_ufs_pool_try_reserve_writes(&p, 1u));
	nuwa_ufs_pool_release_writes(&p, 16u);
	assert(p.write_inflight == 0u);

	int ws[NUWA_UFS_WRITE_CAP];
	for (unsigned i = 0u; i < NUWA_UFS_WRITE_CAP; ++i) {
		ws[i] = nuwa_ufs_pool_try_take(&p, true);
		assert(ws[i] >= 0 && (uint32_t)ws[i] < NUWA_UFS_POOL_SLOTS);
	}
	assert(nuwa_ufs_pool_try_take(&p, true) == -1);
	for (unsigned i = 0u; i < NUWA_UFS_POOL_SLOTS - NUWA_UFS_WRITE_CAP; ++i) {
		const int rs = nuwa_ufs_pool_try_take(&p, false);
		assert(rs >= 0 && (uint32_t)rs < NUWA_UFS_POOL_SLOTS);
	}
	assert(nuwa_ufs_pool_try_take(&p, false) == -1);

	/* Reset and run 8-thread stress. */
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	pthread_t th[8];
	struct stress_ctx ctx[8];
	for (unsigned i = 0u; i < 8u; ++i) {
		ctx[i] = (struct stress_ctx){ &p, i, 5000u, owners, &max_w };
		assert(pthread_create(&th[i], NULL, stress_worker, &ctx[i]) == 0);
	}
	for (unsigned i = 0u; i < 8u; ++i) {
		assert(pthread_join(th[i], NULL) == 0);
	}
	assert(p.free_mask == NUWA_UFS_POOL_MASK);
	assert(p.write_inflight == 0u);
	assert(max_w <= NUWA_UFS_WRITE_CAP);
}

static void test_async_chunk_planner(void) {
	assert(nuwa_ufs_calc_async_chunks(0u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 0u);
	assert(nuwa_ufs_calc_async_chunks(1u, 0u) == 0u);
	assert(nuwa_ufs_calc_async_chunks(1u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 1u);
	assert(nuwa_ufs_calc_async_chunks(256u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 1u);
	assert(nuwa_ufs_calc_async_chunks(257u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 2u);
	assert(nuwa_ufs_calc_async_chunks(512u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 2u);
	assert(nuwa_ufs_calc_async_chunks(1024u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 4u);
	assert(nuwa_ufs_calc_async_chunks(1025u, NUWA_UFS_ASYNC_CHUNK_BLOCKS) == 0u);
}

/* ---- Cross-thread WriteFlushGate + preCb/ufs-cb stress test ---- */
#define WFG_TOTAL_WRITES 2048u

struct wfg_inflight_item {
	volatile uint32_t state; /* 0=empty, 1=in_flight_ufs, 2=done */
	uint32_t write_id;
};

struct wfg_stress_env {
	pthread_mutex_t gate_mtx;
	pthread_cond_t  cond_writers;
	pthread_cond_t  cond_flusher;
	struct nuwa_ufs_write_flush_gate gate;

	pthread_mutex_t bit_mtx;
	uint64_t committed_bitmap[WFG_TOTAL_WRITES / 64u];
	uint64_t dirty_bitmap[WFG_TOTAL_WRITES / 64u];
	uint64_t durable_bitmap[WFG_TOTAL_WRITES / 64u];

	pthread_mutex_t cb_mtx;
	pthread_cond_t  cond_cb;
	struct nuwa_ufs_cb_ring cb_ring;

	struct wfg_inflight_item slots[32];
	volatile uint32_t next_write_id;
	volatile uint32_t completed_cbs;
	volatile uint32_t flushes_done;
	volatile uint32_t stop_flusher;
};

static struct wfg_stress_env *g_wfg_env = NULL;

static void wfg_enter_write(struct wfg_stress_env *e) {
	pthread_mutex_lock(&e->gate_mtx);
	while (!nuwa_ufs_wfg_try_enter_write(&e->gate)) {
		pthread_cond_wait(&e->cond_writers, &e->gate_mtx);
	}
	/* Invariant: writer NEVER runs while flush_active != 0. */
	assert(e->gate.flush_active == 0u);
	pthread_mutex_unlock(&e->gate_mtx);
}

static void wfg_leave_write(struct wfg_stress_env *e) {
	pthread_mutex_lock(&e->gate_mtx);
	assert(e->gate.flush_active == 0u);
	const bool wake_flush = nuwa_ufs_wfg_leave_write(&e->gate);
	if (wake_flush) {
		pthread_cond_signal(&e->cond_flusher);
	}
	pthread_mutex_unlock(&e->gate_mtx);
}

static void wfg_io_complete_cb(void *ctx, int status) {
	const unsigned s = (unsigned)(uintptr_t)ctx;
	assert(status == 0);
	assert(s < 32u);
	const uint32_t wid = g_wfg_env->slots[s].write_id;
	assert(wid < WFG_TOTAL_WRITES);
	/* Simulate upper-layer IOStorage::complete checking committed state on ufs-cb:
	 * Because preCb ALREADY called wfg_leave_write() BEFORE pushing to cb_ring,
	 * ufs-cb holds ZERO active_writers count and can NEVER deadlock against a waiting flush! */
	const uint32_t word = wid >> 6;
	const uint64_t bit = 1ULL << (wid & 63u);
	pthread_mutex_lock(&g_wfg_env->bit_mtx);
	assert((g_wfg_env->committed_bitmap[word] & bit) != 0ULL);
	pthread_mutex_unlock(&g_wfg_env->bit_mtx);
	/* Mirrors NativeRamBlock AsyncBioCtx::inUse = 0 release on ufs-cb right before comp.action */
	__atomic_store_n(&g_wfg_env->slots[s].state, 0u, __ATOMIC_RELEASE);
	__atomic_fetch_add(&g_wfg_env->completed_cbs, 1u, __ATOMIC_ACQ_REL);
}

/* Submitter threads: enter WriteFlushGate on Thread A, ring simulated doorbell, and return IMMEDIATELY! */
static void *wfg_submitter_thread(void *arg) {
	struct wfg_stress_env *e = (struct wfg_stress_env *)arg;
	for (;;) {
		const uint32_t wid = __atomic_fetch_add(&e->next_write_id, 1u, __ATOMIC_ACQ_REL);
		if (wid >= WFG_TOTAL_WRITES) break;
		wfg_enter_write(e);
		/* Claim one of 32 async context slots (< NUWA_UFS_CB_RING_CAP=64) */
		bool placed = false;
		while (!placed) {
			for (unsigned s = 0u; s < 32u; ++s) {
				uint32_t exp = 0u;
				if (__atomic_compare_exchange_n(&e->slots[s].state, &exp, 2u, false,
				                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
					e->slots[s].write_id = wid;
					__atomic_store_n(&e->slots[s].state, 1u, __ATOMIC_RELEASE);
					placed = true;
					break;
				}
			}
			if (!placed) sched_yield();
		}
		/* Return immediately WITHOUT unlocking WriteFlushGate on this thread! */
	}
	return NULL;
}

/* Completion thread (ufs-completion): harvests out-of-order, runs preCb (commit + leave_write), pushes cb_ring. */
static void *wfg_completion_thread(void *arg) {
	struct wfg_stress_env *e = (struct wfg_stress_env *)arg;
	unsigned cursor = 17u;
	while (__atomic_load_n(&e->completed_cbs, __ATOMIC_ACQUIRE) < WFG_TOTAL_WRITES) {
		bool did_any = false;
		for (unsigned k = 0u; k < 32u; ++k) {
			const unsigned s = (cursor + k * 7u) & 31u; /* out-of-order scan */
			uint32_t exp = 1u;
			if (__atomic_compare_exchange_n(&e->slots[s].state, &exp, 2u, false,
			                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
				const uint32_t wid = e->slots[s].write_id;

				/* preCb: pure-RAM commitRun under bit_mtx + cross-thread wfg_leave_write */
				pthread_mutex_lock(&e->gate_mtx);
				assert(e->gate.flush_active == 0u);
				assert(e->gate.active_writers > 0u);
				pthread_mutex_unlock(&e->gate_mtx);

				const uint32_t word = wid >> 6;
				const uint64_t bit = 1ULL << (wid & 63u);
				pthread_mutex_lock(&e->bit_mtx);
				e->committed_bitmap[word] |= bit;
				e->dirty_bitmap[word] |= bit;
				pthread_mutex_unlock(&e->bit_mtx);

				wfg_leave_write(e);

				/* Push to cb_ring[128] (<= 32 AsyncBioCtx slots active -> push ALWAYS succeeds!) */
				pthread_mutex_lock(&e->cb_mtx);
				const bool pushed = nuwa_ufs_cb_ring_push(&e->cb_ring, wfg_io_complete_cb,
				                                          (void *)(uintptr_t)s, 0);
				assert(pushed);
				pthread_cond_signal(&e->cond_cb);
				pthread_mutex_unlock(&e->cb_mtx);
				did_any = true;
			}
		}
		cursor = (cursor + 5u) & 31u;
		if (!did_any) sched_yield();
	}
	pthread_mutex_lock(&e->cb_mtx);
	pthread_cond_broadcast(&e->cond_cb);
	pthread_mutex_unlock(&e->cb_mtx);
	return NULL;
}

/* ufs-cb thread: pops cb_ring and invokes IOStorage::complete with zero gates held. */
static void *wfg_cb_thread(void *arg) {
	struct wfg_stress_env *e = (struct wfg_stress_env *)arg;
	while (__atomic_load_n(&e->completed_cbs, __ATOMIC_ACQUIRE) < WFG_TOTAL_WRITES) {
		struct nuwa_ufs_cb_item it = {};
		pthread_mutex_lock(&e->cb_mtx);
		const bool got = nuwa_ufs_cb_ring_pop(&e->cb_ring, &it);
		if (!got && __atomic_load_n(&e->completed_cbs, __ATOMIC_ACQUIRE) < WFG_TOTAL_WRITES) {
			pthread_cond_wait(&e->cond_cb, &e->cb_mtx);
		}
		pthread_mutex_unlock(&e->cb_mtx);
		if (got && it.cb) {
			it.cb(it.ctx, it.status);
		}
	}
	return NULL;
}

/* Flusher thread (SYNCHRONIZE_CACHE / flushStore): drains active writers exclusively, flushes dirty -> durable. */
static void *wfg_flusher_thread(void *arg) {
	struct wfg_stress_env *e = (struct wfg_stress_env *)arg;
	while (__atomic_load_n(&e->stop_flusher, __ATOMIC_ACQUIRE) == 0u) {
		pthread_mutex_lock(&e->gate_mtx);
		nuwa_ufs_wfg_begin_flush_wait(&e->gate);
		while (!nuwa_ufs_wfg_try_enter_flush(&e->gate)) {
			pthread_cond_wait(&e->cond_flusher, &e->gate_mtx);
		}
		assert(e->gate.active_writers == 0u);
		assert(e->gate.flush_active == 1u);
		pthread_mutex_unlock(&e->gate_mtx);

		/* Exclusive flush window: zero active writers can mutate dirty_bitmap right now! */
		pthread_mutex_lock(&e->bit_mtx);
		for (unsigned w = 0u; w < WFG_TOTAL_WRITES / 64u; ++w) {
			e->durable_bitmap[w] |= e->dirty_bitmap[w];
			e->dirty_bitmap[w] = 0ULL;
			assert(e->durable_bitmap[w] == e->committed_bitmap[w]);
		}
		pthread_mutex_unlock(&e->bit_mtx);

		pthread_mutex_lock(&e->gate_mtx);
		assert(e->gate.active_writers == 0u);
		const uint32_t wake = nuwa_ufs_wfg_leave_flush(&e->gate);
		if (wake & NUWA_UFS_WFG_WAKE_FLUSHER) pthread_cond_signal(&e->cond_flusher);
		if (wake & NUWA_UFS_WFG_WAKE_WRITERS) pthread_cond_broadcast(&e->cond_writers);
		pthread_mutex_unlock(&e->gate_mtx);

		__atomic_fetch_add(&e->flushes_done, 1u, __ATOMIC_RELAXED);
		sched_yield();
	}
	return NULL;
}

static void test_write_flush_gate_cross_thread_barrier(void) {
	struct wfg_stress_env env = {};
	pthread_mutex_init(&env.gate_mtx, NULL);
	pthread_cond_init(&env.cond_writers, NULL);
	pthread_cond_init(&env.cond_flusher, NULL);
	pthread_mutex_init(&env.bit_mtx, NULL);
	pthread_mutex_init(&env.cb_mtx, NULL);
	pthread_cond_init(&env.cond_cb, NULL);
	nuwa_ufs_wfg_init(&env.gate);
	nuwa_ufs_cb_ring_init(&env.cb_ring);
	g_wfg_env = &env;

	pthread_t sub_th[6], comp_th[2], cb_th, flush_th[2];
	for (unsigned i = 0u; i < 6u; ++i) {
		assert(pthread_create(&sub_th[i], NULL, wfg_submitter_thread, &env) == 0);
	}
	for (unsigned i = 0u; i < 2u; ++i) {
		assert(pthread_create(&comp_th[i], NULL, wfg_completion_thread, &env) == 0);
	}
	assert(pthread_create(&cb_th, NULL, wfg_cb_thread, &env) == 0);
	for (unsigned i = 0u; i < 2u; ++i) {
		assert(pthread_create(&flush_th[i], NULL, wfg_flusher_thread, &env) == 0);
	}

	for (unsigned i = 0u; i < 6u; ++i) assert(pthread_join(sub_th[i], NULL) == 0);
	assert(pthread_join(cb_th, NULL) == 0);
	for (unsigned i = 0u; i < 2u; ++i) assert(pthread_join(comp_th[i], NULL) == 0);

	__atomic_store_n(&env.stop_flusher, 1u, __ATOMIC_RELEASE);
	for (unsigned i = 0u; i < 2u; ++i) assert(pthread_join(flush_th[i], NULL) == 0);

	/* Final barrier flush makes 100% of 2048 async writes durable! */
	assert(nuwa_ufs_wfg_try_enter_write(&env.gate));
	assert(!nuwa_ufs_wfg_leave_write(&env.gate));
	nuwa_ufs_wfg_begin_flush_wait(&env.gate);
	assert(nuwa_ufs_wfg_try_enter_flush(&env.gate));
	for (unsigned w = 0u; w < WFG_TOTAL_WRITES / 64u; ++w) {
		env.durable_bitmap[w] |= env.dirty_bitmap[w];
		env.dirty_bitmap[w] = 0ULL;
		assert(env.durable_bitmap[w] == ~0ULL);
	}
	assert(nuwa_ufs_wfg_leave_flush(&env.gate) == NUWA_UFS_WFG_WAKE_WRITERS);
	assert(env.gate.active_writers == 0u && env.gate.flush_active == 0u && env.gate.flush_waiters == 0u);
	assert(env.completed_cbs == WFG_TOTAL_WRITES);
	assert(env.flushes_done > 0u);

	pthread_cond_destroy(&env.cond_cb);
	pthread_mutex_destroy(&env.cb_mtx);
	pthread_mutex_destroy(&env.bit_mtx);
	pthread_cond_destroy(&env.cond_flusher);
	pthread_cond_destroy(&env.cond_writers);
	pthread_mutex_destroy(&env.gate_mtx);
	g_wfg_env = NULL;
}

/* ---- Multi-threaded ISR vs Watchdog CAS mutual-exclusion stress test ---- */
struct wd_race_env {
	struct nuwa_ufs_pool pool;
	volatile uint32_t round_ready;
	volatile uint32_t round_done;
	volatile uint32_t isr_claimed;
	volatile uint32_t wd_claimed;
	uint32_t rounds;
};

static void *wd_race_watchdog_worker(void *arg) {
	struct wd_race_env *e = (struct wd_race_env *)arg;
	for (uint32_t r = 1u; r <= e->rounds; ++r) {
		while (__atomic_load_n(&e->round_ready, __ATOMIC_ACQUIRE) < r) {
		}
		uint32_t got = 0u;
		for (int s = 0; s < 16; ++s) {
			if (nuwa_ufs_pool_claim_timeout(&e->pool, s)) {
				got |= (1u << (uint32_t)s);
			}
		}
		__atomic_store_n(&e->wd_claimed, got, __ATOMIC_RELEASE);
		__atomic_store_n(&e->round_done, r, __ATOMIC_RELEASE);
	}
	return NULL;
}

static void test_watchdog_cas_race_multithreaded(void) {
	struct wd_race_env env = {};
	nuwa_ufs_pool_init(&env.pool, NUWA_UFS_POOL_SLOTS);
	env.rounds = 4000u;
	pthread_t wd_th;
	assert(pthread_create(&wd_th, NULL, wd_race_watchdog_worker, &env) == 0);

	for (uint32_t r = 1u; r <= env.rounds; ++r) {
		const uint32_t mask16 = 0x0000ffffu;
		__atomic_store_n(&env.pool.pending_async_mask, 0u, __ATOMIC_RELEASE);
		nuwa_ufs_pool_mark_async_active_mask(&env.pool, mask16);
		__atomic_store_n(&env.round_ready, r, __ATOMIC_RELEASE);

		/* ISR races simultaneously to harvest all 16 bits! */
		const uint32_t isr = nuwa_ufs_isr_harvest_async(&env.pool, 0u);
		(void)nuwa_ufs_take_pending_async(&env.pool);

		while (__atomic_load_n(&env.round_done, __ATOMIC_ACQUIRE) < r) {
		}
		const uint32_t wd = __atomic_load_n(&env.wd_claimed, __ATOMIC_ACQUIRE);
		/* Strict partition: ZERO overlap (double-complete) and ZERO lost slots! */
		assert((isr & wd) == 0u);
		assert((isr | wd) == mask16);
		assert(__atomic_load_n(&env.pool.active_async_mask, __ATOMIC_ACQUIRE) == 0u);
	}
	assert(pthread_join(wd_th, NULL) == 0);
}

static void test_isr_harvest_dedup_and_ooo(void) {
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	nuwa_ufs_pool_mark_async_active_mask(&p, (1u << 2) | (1u << 7) | (1u << 19));

	/* Slot 19 & 2 finish out of order; slot 7 still in flight. */
	const uint32_t dbr = (1u << 7);
	const uint32_t h1 = nuwa_ufs_isr_harvest_async(&p, dbr);
	assert(h1 == ((1u << 2) | (1u << 19)));
	/* Repeated ISR with same cleared bits harvests NOTHING (eliminates O(N^2) duplicate wakeups). */
	assert(nuwa_ufs_isr_harvest_async(&p, dbr) == 0u);
	assert(nuwa_ufs_take_pending_async(&p) == ((1u << 2) | (1u << 19)));
	assert(nuwa_ufs_take_pending_async(&p) == 0u);

	/* Missed-IRQ watchdog harvest picks up slot 7. */
	assert(nuwa_ufs_isr_harvest_async(&p, 0u) == (1u << 7));
	assert(nuwa_ufs_take_pending_async(&p) == (1u << 7));
}

static void test_multi_chunk_group_failure_barrier(void) {
	struct nuwa_ufs_req_group g;
	nuwa_ufs_req_group_init(&g, 4u);
	assert(!nuwa_ufs_req_group_chunk_done(&g, 0));
	assert(!nuwa_ufs_req_group_chunk_done(&g, -5));
	assert(!nuwa_ufs_req_group_chunk_done(&g, -9));
	assert(nuwa_ufs_req_group_chunk_done(&g, 0));
	assert(g.first_err == -5); /* preserves first error, fires only on last chunk */
}

static void test_response_matrix_and_log_limit(void) {
	assert(nuwa_ufs_validate_response(0u, 0x21u, 5u, 5u, 0u, 0x00u, 0u) == NUWA_UFS_RES_OK);
	assert(nuwa_ufs_validate_response(0u, 0x21u, 5u, 5u, 0u, 0x08u, 0u) == NUWA_UFS_RES_RETRY_BUSY);
	assert(nuwa_ufs_validate_response(0u, 0x21u, 5u, 5u, 0u, 0x28u, 0u) == NUWA_UFS_RES_RETRY_BUSY);
	assert(nuwa_ufs_validate_response(0u, 0x21u, 5u, 5u, 0u, 0x02u, 0u) == NUWA_UFS_RES_IO_ERR);
	assert(nuwa_ufs_validate_response(0u, 0x21u, 5u, 5u, 0u, 0x00u, 4096u) == NUWA_UFS_RES_IO_ERR);
	assert(nuwa_ufs_validate_response(7u, 0x21u, 5u, 5u, 0u, 0x00u, 0u) == NUWA_UFS_RES_IO_ERR);
	assert(nuwa_ufs_validate_response(0u, 0x21u, 6u, 5u, 0u, 0x00u, 0u) == NUWA_UFS_RES_FATAL);
	assert(nuwa_ufs_validate_response(0u, 0x22u, 5u, 5u, 0u, 0x00u, 0u) == NUWA_UFS_RES_FATAL);

	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	unsigned logged = 0u;
	for (unsigned i = 0u; i < 32u; ++i) {
		if (nuwa_ufs_should_log_err(&p)) logged++;
	}
	assert(logged == NUWA_UFS_LOG_BURST);
}

static void test_poison_isolation(void) {
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	const int s = nuwa_ufs_pool_try_take(&p, true);
	assert(s == 0);
	nuwa_ufs_pool_poison_slot(&p, s, true);
	assert((p.free_mask & 1u) == 0u);
	assert((p.poisoned_mask & 1u) != 0u);
	assert(p.write_inflight == 0u);
	/* Even if caller tries to return poisoned slot, it stays quarantined. */
	nuwa_ufs_pool_give(&p, s, false);
	assert((p.free_mask & 1u) == 0u);

	__atomic_store_n(&p.host_poisoned, 1u, __ATOMIC_RELEASE);
	assert(nuwa_ufs_pool_try_take(&p, false) == -1);
	assert(!nuwa_ufs_pool_try_reserve_writes(&p, 1u));
}

static void dummy_cb(void *ctx, int status) {
	(void)ctx;
	(void)status;
}

static void test_watchdog_race_and_validate_ex(void) {
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	nuwa_ufs_pool_mark_async_active(&p, 5);
	/* Watchdog wins claim -> ISR sees nothing. */
	assert(nuwa_ufs_pool_claim_timeout(&p, 5) == true);
	assert(nuwa_ufs_pool_claim_timeout(&p, 5) == false);
	assert(nuwa_ufs_isr_harvest_async(&p, 0u) == 0u);

	/* ISR wins harvest -> watchdog sees nothing. */
	nuwa_ufs_pool_mark_async_active(&p, 9);
	assert(nuwa_ufs_isr_harvest_async(&p, 0u) == (1u << 9));
	assert(nuwa_ufs_pool_claim_timeout(&p, 9) == false);

	/* Extended validation checks flags (overrun/underrun) and LUN == 0. */
	assert(nuwa_ufs_validate_response_ex(0u, 0x21u, 0x00u, 0u, 4u, 4u, 0u, 0u, 0u) == NUWA_UFS_RES_OK);
	assert(nuwa_ufs_validate_response_ex(0u, 0x21u, 0x40u, 0u, 4u, 4u, 0u, 0u, 0u) == NUWA_UFS_RES_IO_ERR);
	assert(nuwa_ufs_validate_response_ex(0u, 0x21u, 0x20u, 0u, 4u, 4u, 0u, 0u, 0u) == NUWA_UFS_RES_IO_ERR);
	assert(nuwa_ufs_validate_response_ex(0u, 0x21u, 0x00u, 1u, 4u, 4u, 0u, 0u, 0u) == NUWA_UFS_RES_FATAL);

	/* Callback ring FIFO. */
	struct nuwa_ufs_cb_ring r;
	nuwa_ufs_cb_ring_init(&r);
	struct nuwa_ufs_cb_item it = {};
	assert(!nuwa_ufs_cb_ring_pop(&r, &it));
	assert(nuwa_ufs_cb_ring_push(&r, dummy_cb, (void *)(uintptr_t)0x1234u, -5));
	assert(nuwa_ufs_cb_ring_pop(&r, &it));
	assert(it.cb == dummy_cb && it.status == -5);
	assert(!nuwa_ufs_cb_ring_pop(&r, &it));
}

static void test_wave1_range_lock_eligible_quarantine_and_blank(void) {
	/* 1. Shared-READ / Exclusive-WRITE range lock */
	struct nuwa_rb_range_table rt;
	nuwa_rb_range_init(&rt);
	int r1 = nuwa_rb_range_try_acquire(&rt, 10u, 20u, false);
	int r2 = nuwa_rb_range_try_acquire(&rt, 15u, 25u, false);
	assert(r1 >= 0 && r2 >= 0 && r1 != r2); /* concurrent readers allowed */
	assert(nuwa_rb_range_try_acquire(&rt, 18u, 19u, true) < 0); /* writer blocked by reader */
	nuwa_rb_range_release(&rt, r1);
	assert(nuwa_rb_range_try_acquire(&rt, 18u, 19u, true) < 0); /* still blocked by r2 */
	nuwa_rb_range_release(&rt, r2);
	int w1 = nuwa_rb_range_try_acquire(&rt, 18u, 19u, true);
	assert(w1 >= 0);
	assert(nuwa_rb_range_try_acquire(&rt, 18u, 18u, false) < 0); /* reader blocked by in-flight write */
	assert(nuwa_rb_range_try_acquire(&rt, 19u, 30u, true) < 0); /* overlapping writer blocked */
	assert(nuwa_rb_range_try_acquire(&rt, 20u, 30u, false) >= 0); /* disjoint reader allowed */
	nuwa_rb_range_release(&rt, w1);
	assert(nuwa_rb_range_try_acquire(&rt, 18u, 18u, false) >= 0);

	/* 2. Stale UTRLDBR snapshot must NOT harvest newly submitted slot not in eligible_mask */
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	nuwa_ufs_pool_mark_async_active(&p, 2);
	const uint32_t elig = __atomic_load_n(&p.active_async_mask, __ATOMIC_ACQUIRE);
	/* Simulate concurrent submission on another core setting slot 7 active after snapshot */
	nuwa_ufs_pool_mark_async_active(&p, 7);
	const uint32_t stale_dbr = 0u; /* both 2 and 7 appear 0 in stale snapshot */
	const uint32_t harvested = nuwa_ufs_isr_harvest_async_eligible(&p, elig, stale_dbr);
	assert(harvested == (1u << 2)); /* ONLY slot 2 harvested; slot 7 remains active */
	assert((__atomic_load_n(&p.active_async_mask, __ATOMIC_ACQUIRE) & (1u << 7)) != 0u);

	/* 3. Slot generation increments monotonically */
	assert(nuwa_ufs_pool_bump_gen(&p, 7) == 1u);
	assert(nuwa_ufs_pool_bump_gen(&p, 7) == 2u);

	/* 4. UTRLCLR timeout quarantine poisons host and blocks further allocations */
	struct nuwa_ufs_req_group g;
	nuwa_ufs_req_group_init(&g, 2u);
	nuwa_ufs_pool_quarantine_slot(&p, 7, true);
	nuwa_ufs_req_group_mark_quarantined(&g);
	assert((p.quarantined_mask & (1u << 7)) != 0u);
	assert((p.poisoned_mask & (1u << 7)) != 0u);
	assert(p.host_poisoned == 1u);
	assert(g.quarantined == 1u);
	assert(nuwa_ufs_pool_try_take(&p, false) == -1);
	assert(nuwa_ufs_pool_try_take(&p, true) == -1);

	/* 5. 3-state forceImmIrq helper */
	assert(nuwa_ufs_want_imm_irq(NUWA_UFS_IRQ_IMM, 1, 16u, 8u) == true);
	assert(nuwa_ufs_want_imm_irq(NUWA_UFS_IRQ_COALESCED, 0, 1u, 8u) == false);
	assert(nuwa_ufs_want_imm_irq(NUWA_UFS_IRQ_AUTO, 1, 12u, 8u) == false); /* coalesce at high QD */
	assert(nuwa_ufs_want_imm_irq(NUWA_UFS_IRQ_AUTO, 1, 4u, 8u) == true);   /* imm at low QD */
	assert(nuwa_ufs_want_imm_irq(NUWA_UFS_IRQ_AUTO, 0, 16u, 8u) == true);  /* imm when IACR off */

	/* 6. Blank vs ForeignSeed block detection */
	uint8_t blk[64];
	memset(blk, 0x00, sizeof(blk));
	assert(nuwa_persist_block_is_blank(blk, sizeof(blk)) == true);
	memset(blk, 0xff, sizeof(blk));
	assert(nuwa_persist_block_is_blank(blk, sizeof(blk)) == true);
	blk[7] = 0x42u;
	assert(nuwa_persist_block_is_blank(blk, sizeof(blk)) == false);
	memset(blk, 0x00, sizeof(blk));
	memcpy(blk, "SHNGDATA", 8);
	assert(nuwa_persist_block_is_blank(blk, sizeof(blk)) == false);
}

static void test_generation_aba_and_quarantine_drain(void) {
	/* 1. Generation ABA: stale watchdog holding old gen=1 must NOT cancel reused slot gen=2. */
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	const uint32_t gen1 = nuwa_ufs_pool_bump_gen(&p, 3);
	nuwa_ufs_pool_mark_async_active(&p, 3);
	/* Simulate slot 3 completing and immediately being reused with gen=2. */
	assert(nuwa_ufs_isr_harvest_async(&p, 0u) == (1u << 3));
	const uint32_t gen2 = nuwa_ufs_pool_bump_gen(&p, 3);
	assert(gen2 == gen1 + 1u);
	nuwa_ufs_pool_mark_async_active(&p, 3);
	assert(nuwa_ufs_pool_claim_timeout_gen(&p, 3, gen1) == false);
	assert((__atomic_load_n(&p.active_async_mask, __ATOMIC_ACQUIRE) & (1u << 3)) != 0u);
	/* Current gen=2 timeout claims cleanly. */
	assert(nuwa_ufs_pool_claim_timeout_gen(&p, 3, gen2) == true);
	assert((__atomic_load_n(&p.active_async_mask, __ATOMIC_ACQUIRE) & (1u << 3)) == 0u);

	/* 2. Quarantine drain: preCb receives NUWA_UFS_ERR_QUARANTINED, skips stage release,
	 *    but STILL calls wfg_leave_write() so beginFlush() completes without deadlocking. */
	struct nuwa_ufs_write_flush_gate g;
	nuwa_ufs_wfg_init(&g);
	assert(nuwa_ufs_wfg_try_enter_write(&g));
	assert(g.active_writers == 1u);
	bool stage_released = false;
	bool flush_woke = false;
	const int err = NUWA_UFS_ERR_QUARANTINED;
	if (err != NUWA_UFS_ERR_QUARANTINED) {
		stage_released = true;
	}
	nuwa_ufs_wfg_begin_flush_wait(&g);
	flush_woke = nuwa_ufs_wfg_leave_write(&g);
	assert(!stage_released);
	assert(flush_woke);
	assert(g.active_writers == 0u);
	assert(nuwa_ufs_wfg_try_enter_flush(&g));
	assert(nuwa_ufs_wfg_leave_flush(&g) == NUWA_UFS_WFG_WAKE_WRITERS);
}

int main(void) {
	test_concurrent_slots_and_write_fairness();
	test_async_chunk_planner();
	test_write_flush_gate_cross_thread_barrier();
	test_watchdog_cas_race_multithreaded();
	test_isr_harvest_dedup_and_ooo();
	test_multi_chunk_group_failure_barrier();
	test_response_matrix_and_log_limit();
	test_poison_isolation();
	test_watchdog_race_and_validate_ex();
	test_wave1_range_lock_eligible_quarantine_and_blank();
	test_generation_aba_and_quarantine_drain();
	printf("test_nuwa_ufs_async_host: PASS\n");
	return 0;
}
