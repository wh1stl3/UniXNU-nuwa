// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan+pthread unit test for NuwaUfsAsyncCore.h (#33 Stage 1).
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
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

	/* Verify write cap strictly reserves >= 15 slots for reads. */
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

static void test_isr_harvest_dedup_and_ooo(void) {
	struct nuwa_ufs_pool p;
	nuwa_ufs_pool_init(&p, NUWA_UFS_POOL_SLOTS);
	nuwa_ufs_pool_mark_async_active(&p, 2);
	nuwa_ufs_pool_mark_async_active(&p, 7);
	nuwa_ufs_pool_mark_async_active(&p, 19);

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

int main(void) {
	test_concurrent_slots_and_write_fairness();
	test_isr_harvest_dedup_and_ooo();
	test_multi_chunk_group_failure_barrier();
	test_response_matrix_and_log_limit();
	test_poison_isolation();
	test_watchdog_race_and_validate_ex();
	printf("test_nuwa_ufs_async_host: PASS\n");
	return 0;
}
