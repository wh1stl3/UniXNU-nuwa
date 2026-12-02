/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_WAITCHAIN_WORKER_H
#define NUWA_WAITCHAIN_WORKER_H

#include "NuwaWaitchain.h"
#include "NuwaWaitchainFormat.h"

enum { NUWA_WC_ROWS = 4, NUWA_WC_WORDS = 15, NUWA_WC_WINDOW_MS = 600000 };
enum { NUWA_SBT_LIMIT = 32 };

struct nuwa_sbt_capture {
	uint32_t total, count, truncated, lower_bound;
	struct nuwa_wc_thread_sample entry[NUWA_SBT_LIMIT];
};

struct nuwa_wc_process {
	uint32_t pid;
	uint64_t uid, tid;
	char name[13];
	struct nuwa_wc_thread_sample thread;
};

/* One non-waiting publication gate; no process or thread pointer is retained. */
static unsigned nuwa_wc_worker_busy, nuwa_wc_configured, nuwa_wc_requested;
static unsigned nuwa_wc_started, nuwa_wc_done, nuwa_wc_error;
/* Protected by the existing worker gate; no thread/task pointer is retained. */
static unsigned nuwa_sbt_collect;
static struct nuwa_sbt_capture nuwa_sbt_capture;
static struct {
	uint64_t seq, stamp, total, count, flags, turn, main_pc, main_lr, main_fp, main_valid;
	uint64_t main_pid, main_uid, main_tid;
	uint64_t pc[NUWA_SBT_LIMIT], state[NUWA_SBT_LIMIT];
} nuwa_sbt_public;
static uint64_t nuwa_sbt_turn, nuwa_sbt_last_uid, nuwa_sbt_last_tid;
static uint64_t nuwa_wc_window_start, nuwa_wc_last_uid, nuwa_wc_heartbeat;
static uint32_t nuwa_wc_last_pid;
/* Only the worker touches these already-formatted rows under its existing gate. */
static char nuwa_wc_last_rows[3][120];
static unsigned nuwa_wc_last_count;
static struct {
	uint64_t seq, stamp, count, frozen, words[NUWA_WC_ROWS][NUWA_WC_WORDS];
} nuwa_wc_published;
volatile uint64_t nuwa_wc_epoch;
volatile uint32_t nuwa_wc_banner_visible;

static uint64_t
nuwa_wc_millis(uint64_t start, uint64_t now)
{
	uint64_t ns = 0;
	if (now < start) {
		return 0;
	}
	absolutetime_to_nanoseconds(now - start, &ns);
	return ns / 1000000ull;
}

/* proc_find and the existing task/thread enumeration helpers can wait for
 * their own locks.  A late sample is marked stale by the renderer. */
static int
nuwa_wc_resolve(uint32_t pid, uint64_t expected_uid, struct nuwa_wc_process *out)
{
	if (pid <= 1 || pid > 0x7fffffffu) {
		return 0;
	}
	proc_t proc = proc_find((int)pid);
	if (proc == PROC_NULL) {
		return 0;
	}
	uint64_t proc_uid = proc_uniqueid(proc);
	task_t task = proc_task(proc);
	if (!proc_uid || proc_uid == UINT64_MAX || task == TASK_NULL) {
		proc_rele(proc);
		return 0;
	}
	task_reference(task);
	if (get_task_uniqueid(task) != proc_uid) {
		task_deallocate(task);
		proc_rele(proc);
		return 0;
	}
	uint64_t uid = nuwa_wc_task_id(task);
	if (!uid || uid == UINT64_MAX || (expected_uid && uid != expected_uid)) {
		task_deallocate(task);
		proc_rele(proc);
		return 0;
	}
	struct nuwa_wc_process local = { .pid = pid, .uid = uid };
	for (unsigned i = 0; i < 12; ++i) {
		unsigned char ch = (unsigned char)__atomic_load_n(&proc->p_comm[i], __ATOMIC_RELAXED);
		if (!ch) {
			break;
		}
		local.name[i] = ch >= 33 && ch <= 126 ? (char)ch : '_';
	}
	proc_rele(proc);
	uint64_t ids[WC_THREADS + 1];
	int bytes = fill_taskthreadlist(task, ids, WC_THREADS + 1, true);
	unsigned found = 0;
	unsigned main_index = NUWA_SBT_LIMIT;
	if (bytes > 0 && bytes % (int)sizeof(ids[0]) == 0 &&
	    bytes / (int)sizeof(ids[0]) <= WC_THREADS + 1) {
		unsigned total = (unsigned)bytes / sizeof(ids[0]);
		/* Do not add task_findtid calls to the formerly rejected >64 case. */
		unsigned walk = total > WC_THREADS ? 0 : total;
		if (nuwa_sbt_collect) {
			nuwa_sbt_capture.total = total;
			nuwa_sbt_capture.truncated = total > NUWA_SBT_LIMIT;
			nuwa_sbt_capture.lower_bound = total > WC_THREADS;
		}
		for (unsigned i = 0; i < walk; ++i) {
			thread_t thread = task_findtid(task, ids[i]);
			if (thread == THREAD_NULL) {
				found = 0;
				if (nuwa_sbt_collect) {
					nuwa_sbt_capture.truncated = 1;
				}
				break;
			}
			struct nuwa_wc_thread_sample sample = {0};
			int captured = nuwa_sbt_collect && i < NUWA_SBT_LIMIT;
			if (captured) {
				nuwa_wc_thread_sample(thread, &sample);
				nuwa_sbt_capture.entry[nuwa_sbt_capture.count++] = sample;
			}
			if (thread_get_tag(thread) & THREAD_TAG_MAINTHREAD) {
				++found;
				if (found == 1) {
					local.tid = ids[i];
					if (captured) {
						local.thread = sample;
						main_index = nuwa_sbt_capture.count - 1;
					} else {
						nuwa_wc_thread_sample(thread, &local.thread);
					}
				}
			}
			thread_deallocate(thread);
		}
		if (total > WC_THREADS) {
			found = 0; /* The full list was not checked for a unique main tag. */
		}
	}
	if (nuwa_wc_task_id(task) != uid) {
		task_deallocate(task);
		return 0;
	}
	task_deallocate(task);
	if (found != 1) {
		local.tid = 0;
		local.thread = (struct nuwa_wc_thread_sample){0};
	} else if (nuwa_sbt_collect && nuwa_sbt_capture.count) {
		/* t0 is the uniquely tagged main thread, not enumeration slot zero.
		 * If it fell beyond the 32-entry census, retain it and 31 others. */
		unsigned index = main_index < nuwa_sbt_capture.count ?
		    main_index : nuwa_sbt_capture.count - 1;
		memmove(&nuwa_sbt_capture.entry[1], &nuwa_sbt_capture.entry[0],
		    index * sizeof(nuwa_sbt_capture.entry[0]));
		nuwa_sbt_capture.entry[0] = local.thread;
	}
	*out = local;
	return 1;
}

/* The worker is the only publisher; every word is atomic and readers do not
 * retry. Registers, scheduler state and the user stack are not a snapshot. */
static void
nuwa_sbt_publish(const struct nuwa_wc_process *source, uint64_t stamp)
{
	uint64_t seq = __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST);
	if (!source->tid || source->uid != nuwa_sbt_last_uid ||
	    source->tid != nuwa_sbt_last_tid) {
		nuwa_sbt_turn = 0;
	} else {
		++nuwa_sbt_turn;
	}
	nuwa_sbt_last_uid = source->tid ? source->uid : 0;
	nuwa_sbt_last_tid = source->tid;
	__atomic_store_n(&nuwa_sbt_public.seq, seq + 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.stamp, stamp, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.total, nuwa_sbt_capture.total, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.count, nuwa_sbt_capture.count, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.flags,
	    nuwa_sbt_capture.truncated | (nuwa_sbt_capture.lower_bound << 1), __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.turn, nuwa_sbt_turn, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_valid,
	    source->tid && source->thread.pc_valid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_pc, source->thread.pc, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_lr, source->thread.lr, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_fp, source->thread.fp, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_pid, source->pid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_uid, source->uid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbt_public.main_tid, source->tid, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < nuwa_sbt_capture.count; ++i) {
		const struct nuwa_wc_thread_sample *s = &nuwa_sbt_capture.entry[i];
		uint64_t bits = s->state | ((uint64_t)s->state_valid << 32) |
		    ((uint64_t)s->pc_valid << 33) | ((uint64_t)s->running << 34) |
		    ((uint64_t)s->receiving << 35) | ((uint64_t)s->sending << 36) |
		    ((uint64_t)s->waiting << 37);
		__atomic_store_n(&nuwa_sbt_public.pc[i], s->pc, __ATOMIC_SEQ_CST);
		__atomic_store_n(&nuwa_sbt_public.state[i], bits, __ATOMIC_SEQ_CST);
	}
	__atomic_store_n(&nuwa_sbt_public.seq, seq + 2, __ATOMIC_SEQ_CST);
}

unsigned nuwa_sbf_row(char *, unsigned);
unsigned nuwa_sbt_row(char *, unsigned, unsigned);

unsigned
nuwa_sbf_row(char *row, unsigned cols)
{
	uint64_t seq = __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST);
	uint64_t stamp = __atomic_load_n(&nuwa_sbt_public.stamp, __ATOMIC_SEQ_CST);
	uint64_t valid = __atomic_load_n(&nuwa_sbt_public.main_valid, __ATOMIC_SEQ_CST);
	uint64_t pc = __atomic_load_n(&nuwa_sbt_public.main_pc, __ATOMIC_SEQ_CST);
	uint64_t lr = __atomic_load_n(&nuwa_sbt_public.main_lr, __ATOMIC_SEQ_CST);
	uint64_t fp = __atomic_load_n(&nuwa_sbt_public.main_fp, __ATOMIC_SEQ_CST);
	if (!seq || (seq & 1) ||
	    seq != __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST)) {
		return 0;
	}
	if (nuwa_wc_millis(stamp, mach_absolute_time()) > 6000) {
		snprintf(row, 120, "SBF stale");
	} else if (!valid) {
		snprintf(row, 120, "SBF chain=? img=?");
	} else {
		snprintf(row, 120, "SBF pc=%llx lr=%llx fp=%llx img=? chain=?",
		    (unsigned long long)pc, (unsigned long long)lr, (unsigned long long)fp);
	}
	if (strlen(row) > cols) {
		snprintf(row, 120, "SBF trunc");
	}
	return 1;
}

unsigned
nuwa_sbt_row(char *row, unsigned cols, unsigned now)
{
	(void)now; /* Page advances on publication, not on banner repaint. */
	if (cols < 9) {
		return 0;
	}
	if (cols > 119) {
		cols = 119;
	}
	uint64_t seq = __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST);
	uint64_t stamp = __atomic_load_n(&nuwa_sbt_public.stamp, __ATOMIC_SEQ_CST);
	uint64_t total = __atomic_load_n(&nuwa_sbt_public.total, __ATOMIC_SEQ_CST);
	uint64_t count = __atomic_load_n(&nuwa_sbt_public.count, __ATOMIC_SEQ_CST);
	uint64_t flags = __atomic_load_n(&nuwa_sbt_public.flags, __ATOMIC_SEQ_CST);
	uint64_t turn = __atomic_load_n(&nuwa_sbt_public.turn, __ATOMIC_SEQ_CST);
	uint64_t main_tid = __atomic_load_n(&nuwa_sbt_public.main_tid, __ATOMIC_SEQ_CST);
	if (!seq || (seq & 1) || count > NUWA_SBT_LIMIT) {
		return 0;
	}
	uint64_t pc[NUWA_SBT_LIMIT], bits[NUWA_SBT_LIMIT];
	for (unsigned i = 0; i < count; ++i) {
		pc[i] = __atomic_load_n(&nuwa_sbt_public.pc[i], __ATOMIC_SEQ_CST);
		bits[i] = __atomic_load_n(&nuwa_sbt_public.state[i], __ATOMIC_SEQ_CST);
	}
	if (seq != __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST)) {
		return 0;
	}
	unsigned stale = nuwa_wc_millis(stamp, mach_absolute_time()) > 6000;
	if (!count || !main_tid) {
		int len = snprintf(row, 120, "SBT n=%llu%s main=?%s%s",
		    (unsigned long long)total, flags & 2 ? "+" : "",
		    flags & 1 ? " trunc" : "", stale ? " ~" : "");
		if (len < 0 || (unsigned)len > cols) {
			snprintf(row, 120, stale && cols >= 11 ? "SBT trunc ~" :
			    stale ? "SBT ~" : "SBT trunc");
		}
		return 1;
	}
	char items[NUWA_SBT_LIMIT][40];
	for (unsigned i = 0; i < count; ++i) {
		char mode = !(bits[i] & (1ull << 32)) ? '?' :
		    bits[i] & (1ull << 34) ? 'R' : bits[i] & (1ull << 35) ? 'C' :
		    bits[i] & (1ull << 36) ? 'S' : bits[i] & (1ull << 37) ? 'W' : '?';
		if (bits[i] & (1ull << 33)) {
			snprintf(items[i], sizeof(items[i]), " t%u=%c pc=%llx", i, mode,
			    (unsigned long long)pc[i]);
		} else {
			snprintf(items[i], sizeof(items[i]), " t%u=%c pc=?", i, mode);
		}
	}
	char head[120];
	int head_len = snprintf(head, sizeof(head), "SBT n=%llu%s%s",
	    (unsigned long long)total, flags & 2 ? "+" : "", items[0]);
	if (head_len < 0 || (unsigned)head_len >= sizeof(head)) {
		return 0;
	}
	unsigned starts[NUWA_SBT_LIMIT], sizes[NUWA_SBT_LIMIT], pages = 0, next = 1;
	while (next < count) {
		unsigned start = next, length = (unsigned)head_len;
		while (next < count && next - start < 4) {
			unsigned shown = next - start + 1;
			uint64_t omitted = total > 1 + shown ? total - 1 - shown : 0;
			char tail[48];
			int tail_len = snprintf(tail, sizeof(tail), "%s%llu%s%s",
			    omitted ? " +" : "", (unsigned long long)omitted,
			    flags & 1 ? " trunc" : "", "  ");
			/* Omit the number as well as the separator when nothing is hidden. */
			if (!omitted) {
				tail_len = snprintf(tail, sizeof(tail), "%s%s",
				    flags & 1 ? " trunc" : "", "  ");
			}
			unsigned item_len = (unsigned)strlen(items[next]);
			if (tail_len < 0 || length + item_len + (unsigned)tail_len > cols) {
				break;
			}
			length += item_len;
			++next;
		}
		if (next == start) {
			break;
		}
		starts[pages] = start;
		sizes[pages++] = next - start;
	}
	if (next < count) {
		flags |= 1; /* At this width some complete item cannot fit. */
	}
	unsigned selected = pages ? (unsigned)(turn % pages) : 0;
	unsigned shown = pages ? sizes[selected] : 0;
	int len = snprintf(row, 120, "%s", head);
	for (unsigned i = 0; i < shown && len >= 0 && len < 120; ++i) {
		int added = snprintf(row + len, 120 - (unsigned)len, "%s",
		    items[starts[selected] + i]);
		len = added < 0 ? -1 : len + added;
	}
	uint64_t omitted = total > 1 + shown ? total - 1 - shown : 0;
	if (len >= 0 && len < 120) {
		int added = omitted ?
		    snprintf(row + len, 120 - (unsigned)len, " +%llu%s%s",
		    (unsigned long long)omitted, flags & 1 ? " trunc" : "", stale ? " ~" : "") :
		    snprintf(row + len, 120 - (unsigned)len, "%s%s",
		    flags & 1 ? " trunc" : "", stale ? " ~" : "");
		len = added < 0 ? -1 : len + added;
	}
	if (len < 0 || (unsigned)len > cols || len >= 120) {
		snprintf(row, 120, stale && cols >= 11 ? "SBT trunc ~" :
		    stale ? "SBT ~" : "SBT trunc");
	}
	return 1;
}

struct nuwa_wc_peer_search {
	uint64_t uid;
	uint32_t pid;
};

/* proc_iterate holds a proc reference during this callback; take a task
 * reference before reading its generation.  This walk can itself wait. */
static int
nuwa_wc_peer_cb(proc_t proc, void *opaque)
{
	struct nuwa_wc_peer_search *search = opaque;
	task_t task = proc_task(proc);
	if (task == TASK_NULL) {
		return PROC_RETURNED;
	}
	task_reference(task);
	uint64_t uid = nuwa_wc_task_id(task);
	task_deallocate(task);
	if (uid == search->uid) {
		search->pid = (uint32_t)proc->p_pid;
		return PROC_RETURNED_DONE;
	}
	return PROC_RETURNED;
}

static int
nuwa_wc_resolve_peer(uint64_t uid, struct nuwa_wc_process *out)
{
	if (!uid || uid == UINT64_MAX) {
		return 0;
	}
	struct nuwa_wc_peer_search search = { .uid = uid };
	proc_iterate(PROC_ALLPROCLIST | PROC_NOWAITTRANS,
	    nuwa_wc_peer_cb, &search, NULL, NULL);
	return search.pid && nuwa_wc_resolve(search.pid, uid, out);
}

static void
nuwa_wc_publish_rows(char rows[][120], unsigned count, uint64_t stamp, unsigned frozen)
{
	uint64_t seq = __atomic_load_n(&nuwa_wc_published.seq, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_wc_published.seq, seq + 1, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < NUWA_WC_ROWS; ++i) {
		for (unsigned j = 0; j < NUWA_WC_WORDS; ++j) {
			uint64_t word = 0;
			if (i < count) {
				memcpy(&word, &rows[i][j * sizeof(word)], sizeof(word));
			}
			__atomic_store_n(&nuwa_wc_published.words[i][j], word, __ATOMIC_SEQ_CST);
		}
	}
	__atomic_store_n(&nuwa_wc_published.stamp, stamp, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_wc_published.count, count, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_wc_published.frozen, frozen, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_wc_published.seq, seq + 2, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_wc_epoch, seq + 2, __ATOMIC_RELEASE);
}

static void
nuwa_wc_publish(const struct wc_view *view, uint64_t stamp, unsigned frozen)
{
	char rows[NUWA_WC_ROWS][120] = {{0}};
	unsigned count = wc_format_rows(rows, NUWA_WC_ROWS, view, 79);
	nuwa_wc_publish_rows(rows, count, stamp, frozen);
}

static void
nuwa_wc_remember(const struct wc_view *view)
{
	struct wc_view last = *view;
	last.last = 1;
	memset(nuwa_wc_last_rows, 0, sizeof(nuwa_wc_last_rows));
	nuwa_wc_last_count = wc_format_rows(nuwa_wc_last_rows, 3, &last, 79);
}

static void
nuwa_wc_complete(uint64_t now)
{
	nuwa_wc_done = 1;
	nuwa_wc_finish();
	if (nuwa_wc_last_count) {
		nuwa_wc_publish_rows(nuwa_wc_last_rows, nuwa_wc_last_count, now, 1);
	} else {
		char row[1][120] = {{0}};
		snprintf(row[0], 120, "SBW none done");
		nuwa_wc_publish_rows(row, 1, now, 1);
	}
}

unsigned nuwa_waitchain_rows(char (*)[120], unsigned, unsigned);

unsigned
nuwa_waitchain_rows(char (*rows)[120], unsigned limit, unsigned cols)
{
	if (!limit || cols < 10) {
		return 0;
	}
	uint64_t seq = __atomic_load_n(&nuwa_wc_published.seq, __ATOMIC_SEQ_CST);
	uint64_t stamp = __atomic_load_n(&nuwa_wc_published.stamp, __ATOMIC_SEQ_CST);
	uint64_t count = __atomic_load_n(&nuwa_wc_published.count, __ATOMIC_SEQ_CST);
	uint64_t frozen = __atomic_load_n(&nuwa_wc_published.frozen, __ATOMIC_SEQ_CST);
	unsigned clipped = count > limit;
	if (count > NUWA_WC_ROWS) {
		count = NUWA_WC_ROWS;
	}
	if (count > limit) {
		count = limit;
	}
	for (unsigned i = 0; i < count; ++i) {
		for (unsigned j = 0; j < NUWA_WC_WORDS; ++j) {
			uint64_t word = __atomic_load_n(&nuwa_wc_published.words[i][j], __ATOMIC_SEQ_CST);
			memcpy(&rows[i][j * sizeof(word)], &word, sizeof(word));
		}
		rows[i][119] = 0;
	}
	if ((seq & 1) || seq != __atomic_load_n(&nuwa_wc_published.seq, __ATOMIC_SEQ_CST)) {
		snprintf(rows[0], 120, "SBW busy");
		return 1;
	}
	if (!seq || !count) {
		snprintf(rows[0], 120, "SBW pending");
		return 1;
	}
	unsigned stale = !frozen && nuwa_wc_millis(stamp, mach_absolute_time()) > 6000;
	if (clipped) {
		snprintf(rows[count - 1], 120, "SBW trunc");
	}
	for (unsigned i = 0; i < count; ++i) {
		size_t len = strlen(rows[i]);
		if (len + (stale ? 2 : 0) > cols || len + (stale ? 2 : 0) >= 120) {
			snprintf(rows[0], 120, stale && cols >= 11 ? "SBW trunc ~" :
			    stale ? "SBW ~" : "SBW trunc");
			return 1;
		}
		if (stale) {
			rows[i][len] = ' ';
			rows[i][len + 1] = '~';
			rows[i][len + 2] = 0;
		}
	}
	return (unsigned)count;
}

static void
nuwa_wc_edge(struct wc_edge_view *edge, const struct nuwa_wc_process *peer,
    const struct wc_snapshot *source, uint64_t now)
{
	edge->present = 1;
	edge->pid = peer->pid;
	memcpy(edge->name, peer->name, sizeof(edge->name));
	if (source->armed && (source->flags & WC_RECV_ARMED)) {
		edge->age_valid = 1;
		edge->age_ms = nuwa_wc_millis(source->armed, now);
	}
}

/* The process monitor owns this call.  Contending/reentrant calls are dropped
 * once rather than waiting; a stuck helper leaves the last sample STALE. */
static void
nuwa_wc_worker(uint32_t sb_pid)
{
	unsigned idle = 0;
	if (!__atomic_compare_exchange_n(&nuwa_wc_worker_busy, &idle, 1, 1,
	    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		nuwa_wc_note_drop();
		return;
	}
	if (nuwa_wc_done || nuwa_wc_error) {
		goto unlock;
	}
	if (!nuwa_wc_configured) {
		unsigned requested = 0;
		nuwa_wc_requested = PE_parse_boot_argn("nuwa-waitchain", &requested,
		    sizeof(requested)) && requested == 1;
		nuwa_wc_configured = 1;
	}
	uint64_t now = mach_absolute_time();
	int sample_in_window = nuwa_wc_started;
	struct wc_view view = { .sample_ms = nuwa_wc_millis(0, now),
	    .heartbeat = ++nuwa_wc_heartbeat };
	if (!nuwa_wc_requested) {
		view.status = WC_VIEW_OFF;
		goto publish;
	}
	if (nuwa_wc_started && nuwa_wc_millis(nuwa_wc_window_start, now) >= NUWA_WC_WINDOW_MS) {
		nuwa_wc_complete(now);
		goto unlock;
	}
	if (!nuwa_wc_started &&
	    !__atomic_load_n(&nuwa_wc_banner_visible, __ATOMIC_ACQUIRE)) {
		view.status = WC_VIEW_PENDING;
		goto publish;
	}
	struct nuwa_wc_process source, first, second;
	memset(&nuwa_sbt_capture, 0, sizeof(nuwa_sbt_capture));
	nuwa_sbt_collect = 1;
	int resolved = nuwa_wc_resolve(sb_pid, 0, &source);
	nuwa_sbt_collect = 0;
	if (!resolved || strcmp(source.name, "SpringBoard")) {
		struct nuwa_wc_process empty = {0};
		memset(&nuwa_sbt_capture, 0, sizeof(nuwa_sbt_capture));
		nuwa_sbt_publish(&empty, now);
		for (unsigned i = 0; i < WC_TARGETS; ++i) {
			nuwa_wc_target(i, 0, 0);
		}
		nuwa_wc_last_pid = 0;
		nuwa_wc_last_uid = 0;
		view.status = nuwa_wc_started && !nuwa_wc_last_count ? WC_VIEW_NONE : WC_VIEW_PENDING;
		goto publish;
	}
	nuwa_sbt_publish(&source, now);
	if (!source.tid) {
		for (unsigned i = 0; i < WC_TARGETS; ++i) {
			nuwa_wc_target(i, 0, 0);
		}
		view.status = nuwa_wc_started && !nuwa_wc_last_count ? WC_VIEW_NONE : WC_VIEW_BUSY;
		goto publish;
	}
	int fresh = source.pid != nuwa_wc_last_pid || source.uid != nuwa_wc_last_uid;
	nuwa_wc_last_pid = source.pid;
	nuwa_wc_last_uid = source.uid;
	nuwa_wc_target(0, source.pid, source.uid);
	if (!nuwa_wc_started) {
		nuwa_wc_window_start = mach_absolute_time();
		if (!nuwa_wc_start()) {
			nuwa_wc_error = 1;
			nuwa_wc_finish();
			view.status = WC_VIEW_ERROR;
			goto publish;
		}
		nuwa_wc_started = 1;
	}
	struct wc_snapshot a, b;
	if (!nuwa_wc_pending(source.tid, &a) || a.source_uid != source.uid ||
	    a.source_pid != source.pid) {
		nuwa_wc_target(1, 0, 0);
		nuwa_wc_target(2, 0, 0);
		view.drops = nuwa_wc_drops(&view.count_lost);
		view.status = fresh ? WC_VIEW_PENDING :
		    !source.thread.state_valid ? WC_VIEW_BUSY :
		    view.drops || view.count_lost ? WC_VIEW_LOST : WC_VIEW_IDLE;
		if (sample_in_window && (source.thread.state_valid || source.thread.pc_valid) &&
		    nuwa_wc_millis(nuwa_wc_window_start, mach_absolute_time()) < NUWA_WC_WINDOW_MS) {
			struct wc_view last = view;
			last.status = !source.thread.state_valid ? WC_VIEW_ACTIVE :
			    view.drops || view.count_lost ? WC_VIEW_LOST : WC_VIEW_IDLE;
			last.pid = source.pid;
			last.pc = source.thread.pc;
			last.pc_valid = source.thread.pc_valid;
			nuwa_wc_remember(&last);
		}
		if (!nuwa_wc_last_count) {
			view.status = WC_VIEW_NONE;
		}
		goto publish;
	}
	view.status = WC_VIEW_ACTIVE;
	view.pid = source.pid;
	view.pc = source.thread.pc;
	view.pc_valid = source.thread.pc_valid;
	if (source.thread.state_valid) {
		view.mode = source.thread.running ? WC_MODE_RUN :
		    source.thread.receiving && (a.flags & WC_RECV_ARMED) ? WC_MODE_RECV :
		    source.thread.waiting ? WC_MODE_WAIT : WC_MODE_UNKNOWN;
	}
	if (a.armed && (a.flags & WC_RECV_ARMED)) {
		view.age_valid = 1;
		view.age_ms = nuwa_wc_millis(a.armed, now);
	}
	nuwa_wc_target(1, 0, 0);
	nuwa_wc_target(2, 0, 0);
	if ((a.flags & (WC_HAVE_PEER | WC_SEND_OK | WC_RECV_ARMED)) !=
	    (WC_HAVE_PEER | WC_SEND_OK | WC_RECV_ARMED) ||
	    !nuwa_wc_resolve_peer(a.peer_uid, &first) ||
	    !nuwa_wc_group(first.pid, first.uid)) {
		goto publish;
	}
	nuwa_wc_edge(&view.edge[0], &first, &a, now);
	if (first.pid == source.pid && first.uid == source.uid) {
		goto publish;
	}
	nuwa_wc_target(1, first.pid, first.uid);
	if (!first.tid) {
		goto publish;
	}
	if (!nuwa_wc_pending(first.tid, &b) || b.source_uid != first.uid ||
	    b.source_pid != first.pid ||
	    (b.flags & (WC_HAVE_PEER | WC_SEND_OK | WC_RECV_ARMED)) !=
	    (WC_HAVE_PEER | WC_SEND_OK | WC_RECV_ARMED) ||
	    !nuwa_wc_resolve_peer(b.peer_uid, &second) ||
	    !nuwa_wc_group(second.pid, second.uid)) {
		goto publish;
	}
	nuwa_wc_edge(&view.edge[1], &second, &b, now);
	nuwa_wc_target(2, second.pid, second.uid);

publish:
	/* A helper can return after the deadline; never latch that partial result. */
	if (nuwa_wc_started &&
	    nuwa_wc_millis(nuwa_wc_window_start, mach_absolute_time()) >= NUWA_WC_WINDOW_MS) {
		nuwa_wc_complete(mach_absolute_time());
		goto unlock;
	}
	if (sample_in_window && view.status == WC_VIEW_ACTIVE) {
		nuwa_wc_remember(&view);
	}
	if (nuwa_wc_started && !nuwa_wc_done) {
		view.drops = nuwa_wc_drops(&view.count_lost);
		nuwa_wc_drain();
	}
	nuwa_wc_publish(&view, now, nuwa_wc_error);
unlock:
	__atomic_store_n(&nuwa_wc_worker_busy, 0, __ATOMIC_RELEASE);
}
#endif
