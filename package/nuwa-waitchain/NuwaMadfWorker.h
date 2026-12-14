/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_MADF_WORKER_H
#define NUWA_MADF_WORKER_H

/* Reuses NuwaSbuCore.h and its referenced-map reader. No new lock primitive:
 * the existing proc/task/thread/map helpers may themselves wait or lock. */
enum { NUWA_MADF_FRAMES = 16 };
enum { NUWA_MADF_ABSENT, NUWA_MADF_UNKNOWN, NUWA_MADF_SAMPLE };
static const char nuwa_madf_tag[] __attribute__((used)) = "NUWA-MADF-20261130";

static struct {
	uint64_t seq, stamp, census_seq, census_pid, status, state, pc, count, error, more;
	uint64_t tidx, tcount;
	uint64_t frame[NUWA_MADF_FRAMES];
} nuwa_madf_public;
static uint64_t nuwa_madf_last_start;
static unsigned nuwa_madf_attempted;

static int
nuwa_madf_census(uint32_t *pid, uint64_t *sequence)
{
	uint64_t seq = __atomic_load_n(&nuwa_dsv_epoch, __ATOMIC_SEQ_CST);
	uint32_t observed = __atomic_load_n(&nuwa_dsv_pid[3], __ATOMIC_SEQ_CST);
	if (!seq || (seq & 1) ||
	    seq != __atomic_load_n(&nuwa_dsv_epoch, __ATOMIC_SEQ_CST)) {
		return 0;
	}
	*pid = observed;
	*sequence = seq;
	return 1;
}

static int
nuwa_madf_name(proc_t proc)
{
	/* p_comm is truncated to 16 bytes; confirm the available long name too. */
	const char short_name[] = "lsd";
	const char full_name[] = "lsd";
	for (unsigned i = 0; i < sizeof(short_name); ++i) {
		if (__atomic_load_n(&proc->p_comm[i], __ATOMIC_RELAXED) != short_name[i]) {
			return 0;
		}
	}
	const char *best = proc_best_name(proc);
	for (unsigned i = 0; i < sizeof(full_name); ++i) {
		if (__atomic_load_n(&best[i], __ATOMIC_RELAXED) != full_name[i]) {
			return 0;
		}
	}
	return 1;
}

static void
nuwa_madf_publish(uint32_t pid, uint64_t census_seq, unsigned status, uint64_t stamp,
    uint32_t state, uint64_t pc, uint32_t tidx, uint32_t tcount,
    const struct nuwa_sbu_sample *sample)
{
	uint64_t seq = __atomic_load_n(&nuwa_madf_public.seq, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.seq, seq + 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.stamp, stamp, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.census_seq, census_seq, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.census_pid, pid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.status, status, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.state, state, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.pc, pc, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.tidx, tidx, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.tcount, tcount, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.count, sample->count, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.error, sample->error, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_madf_public.more, sample->more, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < sample->count && i < NUWA_MADF_FRAMES; ++i) {
		__atomic_store_n(&nuwa_madf_public.frame[i], sample->pc[i], __ATOMIC_SEQ_CST);
	}
	__atomic_store_n(&nuwa_madf_public.seq, seq + 2, __ATOMIC_SEQ_CST);
}

/* Called only by process_monitor after the existing census, before SBU.
 * No process, task, map or thread pointer escapes this call. */
void nuwa_madf_worker(void);
void
nuwa_madf_worker(void)
{
	uint32_t pid;
	uint64_t census_seq;
	if (!nuwa_madf_census(&pid, &census_seq)) {
		return;
	}
	uint64_t now = mach_absolute_time();
	struct nuwa_sbu_sample sample = {0};
	if (!pid) {
		nuwa_madf_publish(0, census_seq, NUWA_MADF_ABSENT, now, 0, 0, 0, 0, &sample);
		return;
	}
	if (nuwa_madf_attempted &&
	    nuwa_wc_millis(nuwa_madf_last_start, now) < 2000) {
		return;
	}
	nuwa_madf_attempted = 1;
	nuwa_madf_last_start = now;
	unsigned status = NUWA_MADF_UNKNOWN;
	uint32_t state = '?', tidx = 0, tcount = 0;
	uint64_t pc = 0, proc_uid = 0, task_uid = 0;
	task_t task = TASK_NULL;
	vm_map_t map = VM_MAP_NULL;
	proc_t proc = pid <= 0x7fffffffu ? proc_find((int)pid) : PROC_NULL;
	if (proc == PROC_NULL) {
		status = NUWA_MADF_ABSENT;
		goto done;
	}
	if (!nuwa_madf_name(proc)) {
		proc_rele(proc);
		goto done;
	}
	proc_uid = proc_uniqueid(proc);
	task = proc_task(proc);
	if (task != TASK_NULL) {
		task_reference(task);
	}
	if (task == TASK_NULL || !proc_uid || proc_uid == UINT64_MAX ||
	    get_task_uniqueid(task) != proc_uid) {
		proc_rele(proc);
		goto done;
	}
	task_uid = nuwa_wc_task_id(task);
	proc_rele(proc);
	if (!task_uid || task_uid == UINT64_MAX) {
		goto done;
	}
	uint64_t ids[WC_THREADS + 1];
	int bytes = fill_taskthreadlist(task, ids, WC_THREADS + 1, true);
	if (bytes <= 0 || bytes % (int)sizeof(ids[0]) ||
	    bytes / (int)sizeof(ids[0]) > WC_THREADS) {
		goto done;
	}
	tcount = (uint32_t)((unsigned)bytes / sizeof(ids[0]));
	unsigned found = 0;
	struct {
		uint32_t tidx, state;
		uint64_t pc;
		struct nuwa_sbu_sample sample;
	} best = {0};
	map = get_task_map_reference(task);
	if (map == VM_MAP_NULL || nuwa_wc_task_id(task) != task_uid) {
		goto done;
	}
	struct nuwa_sbu_reader reader = {
		.read = nuwa_sbu_map_read, .context = map,
		.min = get_map_min(map), .max = get_map_max(map)
	};
	for (unsigned i = 0; i < tcount; ++i) {
		thread_t thread = task_findtid(task, ids[i]);
		if (thread == THREAD_NULL) {
			found = 0;
			break;
		}
		if (tcount > 1 && (thread_get_tag(thread) & THREAD_TAG_MAINTHREAD)) {
			thread_deallocate(thread);
			continue;
		}
		struct nuwa_wc_thread_sample regs = {0};
		uint32_t st = (uint32_t)nuwa_wc_approx_mode(thread);
		nuwa_wc_user_registers(thread, &regs);
		thread_deallocate(thread);
		if (!regs.pc_valid) {
			continue;
		}
		struct nuwa_sbu_sample cur = {0};
		reader.attempts = 0;
		nuwa_sbu_walk_limited(&reader, regs.fp, &cur, NUWA_MADF_FRAMES);
		if (!found || cur.count > best.sample.count) {
			found = 1;
			best.tidx = i;
			best.state = st;
			best.pc = regs.pc;
			best.sample = cur;
		}
	}
	if (!found || nuwa_wc_task_id(task) != task_uid) {
		goto done;
	}
	tidx = best.tidx;
	state = best.state;
	pc = best.pc;
	sample = best.sample;
	status = NUWA_MADF_SAMPLE;
	vm_map_t current = get_task_map_reference(task);
	if (current != map || nuwa_wc_task_id(task) != task_uid) {
		status = NUWA_MADF_UNKNOWN;
		sample = (struct nuwa_sbu_sample){0};
	}
	if (current != VM_MAP_NULL) {
		vm_map_deallocate(current);
	}
done:
	/* If the process vanished or PID was recycled during any helper, never
	 * publish the old sample as belonging to the current census candidate. */
	if (task != TASK_NULL) {
		proc = proc_find((int)pid);
		if (proc == PROC_NULL) {
			status = NUWA_MADF_ABSENT;
			sample = (struct nuwa_sbu_sample){0};
		} else {
			if (!nuwa_madf_name(proc) || proc_uniqueid(proc) != proc_uid ||
			    proc_task(proc) != task || get_task_uniqueid(task) != proc_uid ||
			    nuwa_wc_task_id(task) != task_uid) {
				status = NUWA_MADF_UNKNOWN;
				sample = (struct nuwa_sbu_sample){0};
			}
			proc_rele(proc);
		}
	}
	if (map != VM_MAP_NULL) {
		vm_map_deallocate(map);
	}
	if (task != TASK_NULL) {
		task_deallocate(task);
	}
	/* Discard if the process monitor's census epoch advanced while sampling. */
	if (census_seq == __atomic_load_n(&nuwa_dsv_epoch, __ATOMIC_SEQ_CST)) {
		nuwa_madf_publish(pid, census_seq, status, now, state, pc, tidx, tcount, &sample);
	}
}

static void
nuwa_madf_unknown(char *row, unsigned cols, uint32_t pid)
{
	int len = snprintf(row, 120, "LSD p%u ?", pid);
	if (len < 0 || (unsigned)len > cols) {
		snprintf(row, 120, "LSD ?");
	}
}

unsigned nuwa_madf_row(char *, unsigned, unsigned);
unsigned
nuwa_madf_row(char *row, unsigned cols, unsigned now)
{
	if (cols < 6) {
		return 0;
	}
	if (cols > 119) {
		cols = 119;
	}
	uint32_t pid;
	uint64_t census_seq;
	if (!nuwa_madf_census(&pid, &census_seq)) {
		snprintf(row, 120, "LSD ?");
		return 1;
	}
	if (!pid) {
		snprintf(row, 120, "LSD -");
		return 1;
	}
	uint64_t seq = __atomic_load_n(&nuwa_madf_public.seq, __ATOMIC_SEQ_CST);
	uint64_t stamp = __atomic_load_n(&nuwa_madf_public.stamp, __ATOMIC_SEQ_CST);
	uint64_t sample_census = __atomic_load_n(&nuwa_madf_public.census_seq, __ATOMIC_SEQ_CST);
	uint64_t sample_pid = __atomic_load_n(&nuwa_madf_public.census_pid, __ATOMIC_SEQ_CST);
	uint64_t status = __atomic_load_n(&nuwa_madf_public.status, __ATOMIC_SEQ_CST);
	uint64_t state = __atomic_load_n(&nuwa_madf_public.state, __ATOMIC_SEQ_CST);
	uint64_t pc = __atomic_load_n(&nuwa_madf_public.pc, __ATOMIC_SEQ_CST);
	uint64_t tidx = __atomic_load_n(&nuwa_madf_public.tidx, __ATOMIC_SEQ_CST);
	uint64_t tcount = __atomic_load_n(&nuwa_madf_public.tcount, __ATOMIC_SEQ_CST);
	uint64_t count = __atomic_load_n(&nuwa_madf_public.count, __ATOMIC_SEQ_CST);
	uint64_t error = __atomic_load_n(&nuwa_madf_public.error, __ATOMIC_SEQ_CST);
	uint64_t more = __atomic_load_n(&nuwa_madf_public.more, __ATOMIC_SEQ_CST);
	uint64_t frames[NUWA_MADF_FRAMES];
	if (!seq || (seq & 1) || count > NUWA_MADF_FRAMES) {
		nuwa_madf_unknown(row, cols, pid);
		return 1;
	}
	for (unsigned i = 0; i < count; ++i) {
		frames[i] = __atomic_load_n(&nuwa_madf_public.frame[i], __ATOMIC_SEQ_CST);
	}
	if (census_seq != __atomic_load_n(&nuwa_dsv_epoch, __ATOMIC_SEQ_CST)) {
		snprintf(row, 120, "LSD ?");
		return 1;
	}
	if (seq != __atomic_load_n(&nuwa_madf_public.seq, __ATOMIC_SEQ_CST) ||
	    nuwa_wc_millis(stamp, mach_absolute_time()) > 6000) {
		nuwa_madf_unknown(row, cols, pid);
		return 1;
	}
	if (sample_census != census_seq || sample_pid != pid || status == NUWA_MADF_UNKNOWN) {
		nuwa_madf_unknown(row, cols, pid);
		return 1;
	}
	if (status == NUWA_MADF_ABSENT) {
		snprintf(row, 120, "LSD -");
		return 1;
	}
	int len = snprintf(row, 120, "LSD p%u t%llu/%llu %c pc=%llx", pid,
	    (unsigned long long)tidx, (unsigned long long)tcount, (char)state,
	    (unsigned long long)pc);
	if (error && len >= 0 && len < 120) {
		int added = snprintf(row + len, 120 - (unsigned)len, " err=%llu",
		    (unsigned long long)error);
		len = added < 0 ? -1 : len + added;
	}
	if (len < 0 || (unsigned)len > cols || len >= 120) {
		nuwa_madf_unknown(row, cols, pid);
		return 1;
	}
	/* Reserve enough space for an omitted-count marker and full 64-bit PCs. */
	unsigned room = cols - (unsigned)len;
	unsigned per = room > 6 ? (room - 6) / 13 : 0;
	if (per > count) {
		per = (unsigned)count;
	}
	unsigned start = 0, end = 0;
	if (per) {
		unsigned pages = ((unsigned)count + per - 1) / per;
		start = ((now / 2) % pages) * per;
		end = start + per;
		if (end > count) {
			end = (unsigned)count;
		}
		for (unsigned i = start; i < end; ++i) {
			int added = snprintf(row + len, 120 - (unsigned)len, " %u:%llx",
			    i, (unsigned long long)frames[i]);
			len = added < 0 ? -1 : len + added;
			if (len < 0 || (unsigned)len > cols || len >= 120) {
				snprintf(row, 120, "LSD ?");
				return 1;
			}
		}
	}
	unsigned omitted = (unsigned)count - (end - start);
	if ((omitted || more) && len >= 0 && (unsigned)len + 6 <= cols) {
		snprintf(row + len, 120 - (unsigned)len, " +%u%s", omitted, more ? "+" : "");
	}
	return 1;
}
#endif
