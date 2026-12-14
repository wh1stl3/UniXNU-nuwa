/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_SBU_WORKER_H
#define NUWA_SBU_WORKER_H

#include "NuwaSbuCore.h"

struct nuwa_sbu_source {
	uint64_t pid, uid, tid, fp, stamp;
};

/* The process monitor is the only writer. No task, map or FP is published. */
static struct {
	uint64_t seq, stamp, pid, uid, tid, count, error, more, main_mask;
	uint64_t pc[NUWA_SBU_FRAMES];
} nuwa_sbu_public;
static uint64_t nuwa_sbu_last_end, nuwa_sbu_last_uid, nuwa_sbu_last_tid;
static unsigned nuwa_sbu_attempted;

static int
nuwa_sbu_source(struct nuwa_sbu_source *out)
{
	uint64_t seq = __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST);
	uint64_t valid = __atomic_load_n(&nuwa_sbt_public.main_valid, __ATOMIC_SEQ_CST);
	out->pid = __atomic_load_n(&nuwa_sbt_public.main_pid, __ATOMIC_SEQ_CST);
	out->uid = __atomic_load_n(&nuwa_sbt_public.main_uid, __ATOMIC_SEQ_CST);
	out->tid = __atomic_load_n(&nuwa_sbt_public.main_tid, __ATOMIC_SEQ_CST);
	out->fp = __atomic_load_n(&nuwa_sbt_public.main_fp, __ATOMIC_SEQ_CST);
	out->stamp = __atomic_load_n(&nuwa_sbt_public.stamp, __ATOMIC_SEQ_CST);
	return seq && !(seq & 1) && valid && out->pid && out->uid && out->tid &&
	    seq == __atomic_load_n(&nuwa_sbt_public.seq, __ATOMIC_SEQ_CST);
}

static int
nuwa_sbu_map_read(void *opaque, uint64_t address, void *out, unsigned size)
{
	return vm_map_read_user((vm_map_t)opaque, address, out, size) != KERN_SUCCESS;
}

static void
nuwa_sbu_publish(const struct nuwa_sbu_source *source, uint64_t stamp,
    const struct nuwa_sbu_sample *sample)
{
	uint64_t seq = __atomic_load_n(&nuwa_sbu_public.seq, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.seq, seq + 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.stamp, stamp, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.pid, source->pid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.uid, source->uid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.tid, source->tid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.count, sample->count, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.error, sample->error, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.more, sample->more, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_sbu_public.main_mask, sample->main_mask, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < sample->count; ++i) {
		__atomic_store_n(&nuwa_sbu_public.pc[i], sample->pc[i], __ATOMIC_SEQ_CST);
	}
	__atomic_store_n(&nuwa_sbu_public.seq, seq + 2, __ATOMIC_SEQ_CST);
}

/* Called only after boot_process_capture(), in process_monitor's kernel
 * thread. The synchronous init path uses the non-DSV sampling entry. */
void nuwa_sbu_worker(void);
void
nuwa_sbu_worker(void)
{
	struct nuwa_sbu_source source;
	uint64_t now = mach_absolute_time();
	if (!nuwa_sbu_source(&source) || nuwa_wc_millis(source.stamp, now) > 6000) {
		return;
	}
	if (nuwa_sbu_attempted && source.uid == nuwa_sbu_last_uid &&
	    source.tid == nuwa_sbu_last_tid &&
	    nuwa_wc_millis(nuwa_sbu_last_end, now) < 15000) {
		return;
	}
	nuwa_sbu_attempted = 1;
	nuwa_sbu_last_uid = source.uid;
	nuwa_sbu_last_tid = source.tid;
	struct nuwa_sbu_sample sample = {0};
	unsigned char uuid[16] = {0};
	task_t task = TASK_NULL;
	vm_map_t map = VM_MAP_NULL;
	proc_t proc = proc_find((int)source.pid);
	if (proc == PROC_NULL) {
		sample.error = ESRCH;
		goto done;
	}
	/* A referenced proc and task establish identity without retaining either. */
	task = proc_task(proc);
	if (task != TASK_NULL) {
		task_reference(task);
	}
	uint64_t proc_uid = proc_uniqueid(proc);
	int name_ok = 1;
	const char name[] = "SpringBoard";
	for (unsigned i = 0; i < sizeof(name); ++i) {
		if (__atomic_load_n(&proc->p_comm[i], __ATOMIC_RELAXED) != name[i]) {
			name_ok = 0;
		}
	}
	if (task == TASK_NULL || !name_ok || !proc_uid || proc_uid == UINT64_MAX ||
	    get_task_uniqueid(task) != proc_uid || nuwa_wc_task_id(task) != source.uid) {
		proc_rele(proc);
		sample.error = ESRCH;
		goto done;
	}
	proc_getexecutableuuid(proc, uuid, sizeof(uuid));
	proc_rele(proc);
	thread_t thread = task_findtid(task, source.tid);
	if (thread == THREAD_NULL) {
		sample.error = ESRCH;
		goto done;
	}
	unsigned main = thread_get_tag(thread) & THREAD_TAG_MAINTHREAD;
	thread_deallocate(thread);
	if (!main || nuwa_wc_task_id(task) != source.uid) {
		sample.error = ESRCH;
		goto done;
	}
	map = get_task_map_reference(task);
	if (map == VM_MAP_NULL) {
		sample.error = ESRCH;
		goto done;
	}
	if (nuwa_wc_task_id(task) != source.uid) {
		sample.error = EAGAIN;
		goto done;
	}
	task_dyld_info_data_t dyld = {0};
	mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
	kern_return_t kr = task_info(task, TASK_DYLD_INFO, (task_info_t)&dyld, &count);
	struct nuwa_sbu_reader reader = {
		.read = nuwa_sbu_map_read, .context = map,
		.min = get_map_min(map), .max = get_map_max(map)
	};
	nuwa_sbu_walk(&reader, source.fp, &sample);
	if (!sample.error && kr == KERN_SUCCESS && count >= TASK_DYLD_INFO_COUNT &&
	    dyld.all_image_info_format == TASK_DYLD_ALL_IMAGE_INFO_64 &&
	    dyld.all_image_info_size >=
	    offsetof(struct user64_dyld_all_image_infos, notification)) {
		nuwa_sbu_main_image(&reader, dyld.all_image_info_addr, uuid, &sample);
	}
	/* Exec may replace the map while copyin sleeps. Do not publish that result
	 * if the referenced task generation or its current map has changed. */
	vm_map_t current = get_task_map_reference(task);
	if (nuwa_wc_task_id(task) != source.uid || current != map) {
		sample = (struct nuwa_sbu_sample){ .error = EAGAIN };
	}
	if (current != VM_MAP_NULL) {
		vm_map_deallocate(current);
	}
done:
	if (map != VM_MAP_NULL) {
		vm_map_deallocate(map);
	}
	if (task != TASK_NULL) {
		task_deallocate(task);
	}
	nuwa_sbu_publish(&source, now, &sample);
	nuwa_sbu_last_end = mach_absolute_time();
}

unsigned nuwa_sbu_rows(char (*)[120], unsigned, unsigned, unsigned);
unsigned
nuwa_sbu_rows(char (*rows)[120], unsigned limit, unsigned cols, unsigned now)
{
	if (!limit || cols < 9) {
		return 0;
	}
	if (cols > 119) {
		cols = 119;
	}
	uint64_t seq = __atomic_load_n(&nuwa_sbu_public.seq, __ATOMIC_SEQ_CST);
	uint64_t stamp = __atomic_load_n(&nuwa_sbu_public.stamp, __ATOMIC_SEQ_CST);
	uint64_t pid = __atomic_load_n(&nuwa_sbu_public.pid, __ATOMIC_SEQ_CST);
	uint64_t uid = __atomic_load_n(&nuwa_sbu_public.uid, __ATOMIC_SEQ_CST);
	uint64_t tid = __atomic_load_n(&nuwa_sbu_public.tid, __ATOMIC_SEQ_CST);
	uint64_t count = __atomic_load_n(&nuwa_sbu_public.count, __ATOMIC_SEQ_CST);
	uint64_t error = __atomic_load_n(&nuwa_sbu_public.error, __ATOMIC_SEQ_CST);
	uint64_t more = __atomic_load_n(&nuwa_sbu_public.more, __ATOMIC_SEQ_CST);
	uint64_t mask = __atomic_load_n(&nuwa_sbu_public.main_mask, __ATOMIC_SEQ_CST);
	uint64_t pc[NUWA_SBU_FRAMES];
	if (!seq || (seq & 1) || count > NUWA_SBU_FRAMES) {
		return 0;
	}
	for (unsigned i = 0; i < count; ++i) {
		pc[i] = __atomic_load_n(&nuwa_sbu_public.pc[i], __ATOMIC_SEQ_CST);
	}
	if (seq != __atomic_load_n(&nuwa_sbu_public.seq, __ATOMIC_SEQ_CST)) {
		return 0;
	}
	struct nuwa_sbu_source source;
	if (!nuwa_sbu_source(&source) || source.pid != pid ||
	    source.uid != uid || source.tid != tid ||
	    nuwa_wc_millis(source.stamp, mach_absolute_time()) > 6000 ||
	    nuwa_wc_millis(stamp, mach_absolute_time()) > 30000) {
		snprintf(rows[0], 120, "SBU stale");
		return 1;
	}
	if (!count) {
		int len = snprintf(rows[0], 120, "SBU n=0 err=%llu img=? chain=0",
		    (unsigned long long)error);
		if (len < 0 || (unsigned)len > cols) {
			snprintf(rows[0], 120, "SBU trunc");
		}
		return 1;
	}
	uint64_t full = (1ull << count) - 1;
	const char *image = !mask ? "?" : (mask == full ? "main" : "mix");
	unsigned used = 0;
	/* DSB F0-F3 already shows the top 12 frames; SBU shows the captured
	 * tail 6 (two 3-frame groups) to extend into continuation frames. */
	unsigned tail_base = count > 6 ? (unsigned)count - 6 : 0;
	for (unsigned group = 0; group < 2 && used < limit; ++group) {
		unsigned base = tail_base + group * 3;
		if (base >= count) {
			break;
		}
		unsigned available = (unsigned)count - base;
		if (available > 3) {
			available = 3;
		}
		int len = group ?
		    snprintf(rows[used], 120, "SBU1 n=%llu", (unsigned long long)count) :
		    snprintf(rows[used], 120, "SBU0 n=%llu%s %s",
		    (unsigned long long)count, more ? "+" : "", image);
		if (!group && error && len >= 0 && len < 120) {
			int added = snprintf(rows[used] + len, 120 - (unsigned)len,
			    " err=%llu", (unsigned long long)error);
			len = added < 0 ? -1 : len + added;
		}
		if (len < 0 || (unsigned)len + 21 > cols) {
			snprintf(rows[used++], 120, "SBU trunc");
			continue;
		}
		unsigned per = (unsigned)len + 42 <= cols ? 3 :
		    ((unsigned)len + 28 <= cols ? 2 : 1);
		unsigned pages = (available + per - 1) / per;
		unsigned start = base + ((now / 2) % pages) * per;
		unsigned end = start + per;
		if (end > base + available) {
			end = base + available;
		}
		for (unsigned i = start; i < end; ++i) {
			int added = snprintf(rows[used] + len, 120 - (unsigned)len, " %u:%s%llx",
			    i, mask & (1ull << i) ? "+" : "", (unsigned long long)pc[i]);
			if (added < 0 || (unsigned)(len + added) > cols) {
				snprintf(rows[used], 120, "SBU trunc");
				break;
			}
			len += added;
		}
		++used;
	}
	return used;
}
#endif
