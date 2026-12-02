/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_WAITCHAIN_CORE_H
#define NUWA_WAITCHAIN_CORE_H

#include <stdint.h>

/*
 * Fixed storage and scalar-only recorder.  A thread is the sole writer of its
 * pending slot; the process worker is the sole target publisher and event
 * consumer.  Readers do not wait for a writer.  The caller must not retain a
 * port, task, proc or thread pointer in this structure.  All uid fields are
 * task_uniqueid generations, not proc_uniqueid values.
 *
 * Every shared payload word is atomic, including the sequence bracket.  SC is
 * intentional: merely making the sequence atomic does not make concurrently
 * read, ordinary C payload fields safe.
 */
enum {
	WC_THREADS = 64,
	WC_PROBES = 8,
	WC_GROUPS = 128,
	WC_EVENTS = 256,
	WC_TARGETS = 3,
	WC_INACTIVE = 0,
	WC_ACTIVE = 1,
	WC_FINISHED = 2,
	WC_HAVE_PEER = 1u << 0,
	WC_SEND_OK = 1u << 1,
	WC_RECV_ENTER = 1u << 2,
	WC_RECV_ARMED = 1u << 3,
	WC_WANT_RECV = 1u << 4,
	WC_RETURNED = 1u << 5,
	WC_EV_BEGIN = 1,
	WC_EV_PEER,
	WC_EV_SEND,
	WC_EV_RECV,
	WC_EV_ARM,
	WC_EV_END,
};

struct wc_pending {
	uint64_t owner, version;
	uint64_t source_uid, started, armed, peer_uid, pids, detail, nested, port_name;
};

struct wc_event {
	uint64_t state, tid, when, source_uid, peer_uid, pids, detail, result;
};

struct wc_group {
	uint64_t uid, pid;
};

struct wc_target {
	uint64_t version, uid, pid;
};

struct wc_core {
	struct wc_pending pending[WC_THREADS];
	struct wc_event events[WC_EVENTS];
	struct wc_group groups[WC_GROUPS];
	struct wc_target targets[WC_TARGETS];
	uint64_t enabled, cursor, drops, drop_count_lost;
};

struct wc_snapshot {
	uint64_t tid, source_uid, started, armed, peer_uid;
	uint32_t source_pid, flags, message_id, port_name;
};

_Static_assert(sizeof(struct wc_core) <= 24u * 1024u, "wait-chain storage exceeds 24 KiB");

#define WC_LOAD(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define WC_STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)

/* A failed weak CAS never retries.  If concurrent drops also collide on the
 * counter, drop_count_lost makes the visible total explicitly a lower bound. */
static inline void
wc_drop(struct wc_core *c)
{
	uint64_t n = WC_LOAD(&c->drops);
	if (!__atomic_compare_exchange_n(&c->drops, &n, n + 1, 1,
	    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
		WC_STORE(&c->drop_count_lost, 1);
	}
}

static inline void
wc_target_set(struct wc_core *c, unsigned role, uint32_t pid, uint64_t uid)
{
	if (role >= WC_TARGETS) {
		return;
	}
	struct wc_target *t = &c->targets[role];
	uint64_t seq = WC_LOAD(&t->version);
	WC_STORE(&t->version, seq + 1);
	WC_STORE(&t->pid, pid);
	WC_STORE(&t->uid, uid);
	WC_STORE(&t->version, seq + 2);
}

static inline int
wc_target_pid_matches(struct wc_core *c, uint32_t pid)
{
	if (WC_LOAD(&c->enabled) != WC_ACTIVE || !pid) {
		return 0;
	}
	for (unsigned i = 0; i < WC_TARGETS; ++i) {
		struct wc_target *t = &c->targets[i];
		uint64_t seq = WC_LOAD(&t->version);
		if (!(seq & 1) && WC_LOAD(&t->pid) == pid &&
		    seq == WC_LOAD(&t->version)) {
			return 1;
		}
	}
	return 0;
}

static inline int
wc_target_matches(struct wc_core *c, uint32_t pid, uint64_t uid)
{
	if (WC_LOAD(&c->enabled) != WC_ACTIVE || !pid || !uid || uid == UINT64_MAX) {
		return 0;
	}
	for (unsigned i = 0; i < WC_TARGETS; ++i) {
		struct wc_target *t = &c->targets[i];
		uint64_t seq = WC_LOAD(&t->version);
		if (seq & 1) {
			continue;
		}
		uint64_t p = WC_LOAD(&t->pid), u = WC_LOAD(&t->uid);
		if (seq == WC_LOAD(&t->version) && p == pid && u == uid) {
			return 1;
		}
	}
	return 0;
}

static inline struct wc_pending *
wc_find(struct wc_core *c, uint64_t tid)
{
	for (unsigned i = 0; i < WC_PROBES; ++i) {
		struct wc_pending *p = &c->pending[(tid + i) % WC_THREADS];
		if (WC_LOAD(&p->owner) == tid) {
			return p;
		}
	}
	return 0;
}

static inline void
wc_event(struct wc_core *c, uint64_t tid, uint64_t when, uint64_t uid,
    uint64_t peer_uid, uint64_t pids, uint64_t detail, uint64_t result)
{
	uint64_t cursor = WC_LOAD(&c->cursor);
	if (!__atomic_compare_exchange_n(&c->cursor, &cursor, cursor + 1, 1,
	    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
		wc_drop(c);
		return;
	}
	struct wc_event *e = &c->events[cursor % WC_EVENTS];
	uint64_t empty = 0;
	if (!__atomic_compare_exchange_n(&e->state, &empty, 1, 1,
	    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
		wc_drop(c);
		return;
	}
	WC_STORE(&e->tid, tid);
	WC_STORE(&e->when, when);
	WC_STORE(&e->source_uid, uid);
	WC_STORE(&e->peer_uid, peer_uid);
	WC_STORE(&e->pids, pids);
	WC_STORE(&e->detail, detail);
	WC_STORE(&e->result, result);
	WC_STORE(&e->state, 2);
}

static inline void
wc_event_drain(struct wc_core *c)
{
	for (unsigned i = 0; i < WC_EVENTS; ++i) {
		if (WC_LOAD(&c->events[i].state) == 2) {
			WC_STORE(&c->events[i].state, 0);
		}
	}
}

static inline int
wc_begin(struct wc_core *c, uint64_t tid, uint32_t pid, uint64_t uid,
    uint64_t now, int wants_receive, uint32_t port_name)
{
	if (!tid || tid == UINT64_MAX) {
		return 0;
	}
	struct wc_pending *existing = wc_find(c, tid);
	if (existing) {
		uint64_t seq = WC_LOAD(&existing->version);
		if (seq & 1) {
			wc_drop(c);
			return 0;
		}
		WC_STORE(&existing->version, seq + 1);
		WC_STORE(&existing->nested, WC_LOAD(&existing->nested) + 1);
		WC_STORE(&existing->version, seq + 2);
		wc_drop(c);
		return 0;
	}
	if (!wc_target_matches(c, pid, uid)) {
		return 0;
	}
	for (unsigned i = 0; i < WC_PROBES; ++i) {
		uint64_t owner = WC_LOAD(&c->pending[(tid + i) % WC_THREADS].owner);
		if (owner == tid || owner == UINT64_MAX) {
			wc_drop(c);
			return 0;
		}
	}
	for (unsigned i = 0; i < WC_PROBES; ++i) {
		struct wc_pending *p = &c->pending[(tid + i) % WC_THREADS];
		uint64_t empty = 0;
		if (!__atomic_compare_exchange_n(&p->owner, &empty, UINT64_MAX, 1,
		    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
			continue;
		}
		/* A same-thread nested begin may have completed after our first scan. */
		if (wc_find(c, tid)) {
			WC_STORE(&p->owner, 0);
			wc_drop(c);
			return 0;
		}
		uint64_t seq = WC_LOAD(&p->version);
		WC_STORE(&p->version, seq + 1);
		WC_STORE(&p->source_uid, uid);
		WC_STORE(&p->started, now);
		WC_STORE(&p->armed, 0);
		WC_STORE(&p->peer_uid, 0);
		WC_STORE(&p->pids, (uint64_t)pid << 32);
		WC_STORE(&p->detail, wants_receive ? WC_WANT_RECV : 0);
		WC_STORE(&p->nested, 0);
		WC_STORE(&p->port_name, port_name);
		WC_STORE(&p->owner, tid);
		WC_STORE(&p->version, seq + 2);
		wc_event(c, tid, now, uid, 0, (uint64_t)pid << 32, WC_EV_BEGIN, port_name);
		return 1;
	}
	wc_drop(c);
	return 0;
}

/* Single current-thread writer; no scheduler/IPC objects are stored. */
static inline void
wc_peer(struct wc_core *c, uint64_t tid, uint64_t peer_uid,
    uint32_t message_id, uint64_t now)
{
	struct wc_pending *p = wc_find(c, tid);
	if (!p || WC_LOAD(&p->nested) || !peer_uid || peer_uid == UINT64_MAX) {
		return;
	}
	uint64_t seq = WC_LOAD(&p->version);
	if (seq & 1) {
		wc_drop(c);
		return;
	}
	uint64_t detail = WC_LOAD(&p->detail);
	if (detail & WC_HAVE_PEER) {
		return;
	}
	uint64_t pids = WC_LOAD(&p->pids);
	WC_STORE(&p->version, seq + 1);
	WC_STORE(&p->peer_uid, peer_uid);
	WC_STORE(&p->pids, pids);
	WC_STORE(&p->detail, ((uint64_t)message_id << 32) | detail | WC_HAVE_PEER);
	WC_STORE(&p->version, seq + 2);
	wc_event(c, tid, now, WC_LOAD(&p->source_uid), peer_uid, pids, WC_EV_PEER, message_id);
}

static inline void
wc_mark(struct wc_core *c, uint64_t tid, unsigned flag, unsigned event,
    uint64_t now, uint32_t result)
{
	struct wc_pending *p = wc_find(c, tid);
	if (!p || WC_LOAD(&p->nested)) {
		return;
	}
	uint64_t seq = WC_LOAD(&p->version), detail = WC_LOAD(&p->detail);
	if (seq & 1) {
		wc_drop(c);
		return;
	}
	WC_STORE(&p->version, seq + 1);
	if (flag == WC_RECV_ARMED) {
		WC_STORE(&p->armed, now);
	}
	WC_STORE(&p->detail, detail | flag);
	WC_STORE(&p->version, seq + 2);
	wc_event(c, tid, now, WC_LOAD(&p->source_uid), WC_LOAD(&p->peer_uid),
	    WC_LOAD(&p->pids), event, result);
}

static inline void
wc_end(struct wc_core *c, uint64_t tid, uint64_t now, uint32_t result)
{
	struct wc_pending *p = wc_find(c, tid);
	if (!p) {
		return;
	}
	uint64_t seq = WC_LOAD(&p->version);
	if (seq & 1) {
		wc_drop(c);
		return;
	}
	WC_STORE(&p->version, seq + 1);
	uint64_t nested = WC_LOAD(&p->nested);
	if (nested) {
		WC_STORE(&p->nested, nested - 1);
		WC_STORE(&p->version, seq + 2);
		return;
	}
	WC_STORE(&p->detail, WC_LOAD(&p->detail) | WC_RETURNED);
	wc_event(c, tid, now, WC_LOAD(&p->source_uid), WC_LOAD(&p->peer_uid),
	    WC_LOAD(&p->pids), WC_EV_END, result);
	WC_STORE(&p->version, seq + 2);
	WC_STORE(&p->owner, 0);
}

static inline int
wc_read(struct wc_core *c, uint64_t tid, struct wc_snapshot *out)
{
	struct wc_pending *p = wc_find(c, tid);
	if (!p) {
		return 0;
	}
	uint64_t seq = WC_LOAD(&p->version);
	if ((seq & 1) || WC_LOAD(&p->owner) != tid) {
		return 0;
	}
	uint64_t uid = WC_LOAD(&p->source_uid), start = WC_LOAD(&p->started);
	uint64_t armed = WC_LOAD(&p->armed), peer = WC_LOAD(&p->peer_uid);
	uint64_t pids = WC_LOAD(&p->pids), detail = WC_LOAD(&p->detail);
	uint64_t nested = WC_LOAD(&p->nested);
	uint64_t port_name = WC_LOAD(&p->port_name);
	if (nested || (detail & WC_RETURNED) || WC_LOAD(&p->owner) != tid ||
	    seq != WC_LOAD(&p->version)) {
		return 0;
	}
	*out = (struct wc_snapshot){tid, uid, start, armed, peer,
	    (uint32_t)(pids >> 32), (uint32_t)detail, (uint32_t)(detail >> 32),
	    (uint32_t)port_name};
	return 1;
}

/* Called only by the process worker, outside the IPC lock. */
static inline int
wc_group_add(struct wc_core *c, uint32_t pid, uint64_t uid)
{
	if (!pid || !uid || uid == UINT64_MAX) {
		return 0;
	}
	for (unsigned i = 0; i < WC_GROUPS; ++i) {
		struct wc_group *g = &c->groups[i];
		uint64_t have = WC_LOAD(&g->uid);
		if (have == uid) {
			return WC_LOAD(&g->pid) == pid;
		}
		if (!have) {
			WC_STORE(&g->pid, pid);
			WC_STORE(&g->uid, uid);
			return 1;
		}
	}
	wc_drop(c);
	return 0;
}

#undef WC_LOAD
#undef WC_STORE
#endif
