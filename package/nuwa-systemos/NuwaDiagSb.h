/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_DIAG_SB_H
#define NUWA_DIAG_SB_H

/* Bounded live thread/dyld/user-FP snapshot for SpringBoard (with fallback to
 * backboardd / lsd) when diag_sb=true. Runs only on the 2 s process_monitor
 * worker thread; never allocates or retains task/thread pointers across ticks. */

#include <mach/vm_param.h>

enum {
	NUWA_DSB_SLOTS = 4,
	NUWA_DSB_FRAMES = 12,
	NUWA_DSB_MAX_READS = 24
};

struct nuwa_dsb_slot {
	uint64_t tid, kern_pc, pc, lr, fp, sp, x0;
	uint32_t frames, waiting, running;
	uint64_t frame[NUWA_DSB_FRAMES];
};

struct nuwa_dsb_pub {
	uint64_t seq;
	uint32_t pid, total, waiting, running, active, slot_count;
	int error;
	uint64_t ks, sc, sb;
	char comm[17];
	struct nuwa_dsb_slot slot[NUWA_DSB_SLOTS];
};

static struct nuwa_dsb_pub nuwa_diag_sb_pub;
static struct nuwa_dsb_pub nuwa_dsb_last_good;
static struct nuwa_dsb_pub nuwa_dsb_dead;
static uint64_t nuwa_dsb_dead_seq;
static unsigned nuwa_dsb_dead_valid;
static uint32_t nuwa_dsb_last_sb_pid;

volatile uint64_t nuwa_diag_sb_epoch;
static unsigned nuwa_diag_sb_busy;

extern volatile uint64_t nuwa_sb_public, nuwa_bbd_public, nuwa_lsd_public;

static int
nuwa_dsb_read_u64(vm_map_t map, uint64_t min, uint64_t max, uint64_t addr, void *out, size_t sz)
{
	if (!addr || (addr & 7u) || addr < min || addr >= max || sz > max - addr) {
		return 0;
	}
	return vm_map_read_user(map, addr, out, (vm_size_t)sz) == KERN_SUCCESS;
}

static unsigned
nuwa_dsb_walk_fp(task_t task, uint64_t uid, vm_map_t map, uint64_t min, uint64_t max,
    uint64_t fp, uint64_t *frames_out)
{
	unsigned frames = 0;
	for (unsigned i = 0; i < NUWA_DSB_FRAMES && i < NUWA_DSB_MAX_READS; ++i) {
		struct { uint64_t prev, lr; } frame = {0, 0};
		if (!nuwa_dsb_read_u64(map, min, max, fp, &frame, sizeof(frame))) {
			break;
		}
		if (nuwa_wc_task_id(task) != uid) {
			break;
		}
		if (frames_out) {
			frames_out[frames] = frame.lr;
		}
		++frames;
		if (!frame.prev || frame.prev <= fp) {
			break;
		}
		fp = frame.prev;
	}
	return frames;
}

static void
nuwa_dsb_read_dyld(task_t task, uint64_t uid, vm_map_t map, uint64_t min, uint64_t max,
    uint64_t *sc_out, uint64_t *sb_out)
{
	*sc_out = 0;
	*sb_out = 0;
	task_dyld_info_data_t dyld = {0};
	mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
	if (task_info(task, TASK_DYLD_INFO, (task_info_t)&dyld, &count) != KERN_SUCCESS ||
	    count < TASK_DYLD_INFO_COUNT ||
	    dyld.all_image_info_format != TASK_DYLD_ALL_IMAGE_INFO_64 ||
	    !dyld.all_image_info_addr) {
		return;
	}
	struct user64_dyld_all_image_infos infos = {0};
	size_t head_sz = offsetof(struct user64_dyld_all_image_infos, notification);
	if (dyld.all_image_info_size < head_sz ||
	    !nuwa_dsb_read_u64(map, min, max, dyld.all_image_info_addr, &infos, head_sz)) {
		return;
	}
	if (nuwa_wc_task_id(task) != uid) {
		return;
	}
	if (infos.version >= 12 &&
	    dyld.all_image_info_size >= offsetof(struct user64_dyld_all_image_infos, sharedCacheUUID)) {
		uint64_t sc = 0;
		uint64_t sc_addr = dyld.all_image_info_addr +
		    (uint64_t)offsetof(struct user64_dyld_all_image_infos, sharedCacheSlide);
		if (nuwa_dsb_read_u64(map, min, max, sc_addr, &sc, sizeof(sc))) {
			*sc_out = sc;
		}
	}
	if (infos.infoArrayCount && infos.infoArray) {
		struct user64_dyld_image_info img = {0};
		if (nuwa_dsb_read_u64(map, min, max, infos.infoArray, &img, sizeof(img))) {
			*sb_out = img.imageLoadAddress;
		}
	}
}

static uint32_t
nuwa_dsb_pick_pid(uint64_t word)
{
	if ((word & (1ull << 63)) && (word & (1ull << 62))) {
		return (uint32_t)((word >> 32) & 0x3fffffffu);
	}
	return 0;
}

static void
nuwa_dsb_publish(uint32_t pid, const char *comm, int err, uint32_t total, uint32_t waiting,
    uint32_t running, unsigned active, uint64_t ks, uint64_t sc, uint64_t sb,
    const struct nuwa_dsb_slot *slots, unsigned slot_count)
{
	uint64_t seq = __atomic_load_n(&nuwa_diag_sb_pub.seq, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_diag_sb_pub.seq, seq + 1, __ATOMIC_SEQ_CST);
	nuwa_diag_sb_pub.pid = pid;
	nuwa_diag_sb_pub.error = err;
	nuwa_diag_sb_pub.total = total;
	nuwa_diag_sb_pub.waiting = waiting;
	nuwa_diag_sb_pub.running = running;
	nuwa_diag_sb_pub.active = active;
	nuwa_diag_sb_pub.slot_count = slot_count;
	nuwa_diag_sb_pub.ks = ks;
	nuwa_diag_sb_pub.sc = sc;
	nuwa_diag_sb_pub.sb = sb;
	strlcpy(nuwa_diag_sb_pub.comm, comm ? comm : "-", sizeof(nuwa_diag_sb_pub.comm));
	for (unsigned i = 0; i < NUWA_DSB_SLOTS; ++i) {
		if (i < slot_count) {
			nuwa_diag_sb_pub.slot[i] = slots[i];
		} else {
			nuwa_diag_sb_pub.slot[i] = (struct nuwa_dsb_slot){0};
		}
	}
	__atomic_store_n(&nuwa_diag_sb_pub.seq, seq + 2, __ATOMIC_SEQ_CST);
	__atomic_store_n(&nuwa_diag_sb_epoch, seq + 2, __ATOMIC_RELEASE);
}

void nuwa_diag_sb_worker(void);
void
nuwa_diag_sb_worker(void)
{
	if (__atomic_exchange_n(&nuwa_diag_sb_busy, 1u, __ATOMIC_ACQUIRE)) {
		return;
	}
	uint32_t sb_pid = nuwa_dsb_pick_pid(__atomic_load_n(&nuwa_sb_public, __ATOMIC_ACQUIRE));
	uint64_t pseq = __atomic_load_n(&nuwa_diag_sb_pub.seq, __ATOMIC_SEQ_CST);
	if (!(pseq & 1ull) && nuwa_diag_sb_pub.active && nuwa_diag_sb_pub.pid &&
	    !strcmp(nuwa_diag_sb_pub.comm, "SpringBoard")) {
		nuwa_dsb_last_good = nuwa_diag_sb_pub;
	}
	if (sb_pid != nuwa_dsb_last_sb_pid) {
		if (nuwa_dsb_last_sb_pid && !nuwa_dsb_dead_valid &&
		    nuwa_dsb_last_good.pid == nuwa_dsb_last_sb_pid) {
			uint64_t dseq = __atomic_load_n(&nuwa_dsb_dead_seq, __ATOMIC_SEQ_CST);
			__atomic_store_n(&nuwa_dsb_dead_seq, dseq + 1, __ATOMIC_SEQ_CST);
			nuwa_dsb_dead = nuwa_dsb_last_good;
			nuwa_dsb_dead_valid = 1;
			__atomic_store_n(&nuwa_dsb_dead_seq, dseq + 2, __ATOMIC_SEQ_CST);
		}
		nuwa_dsb_last_sb_pid = sb_pid;
	}
	uint32_t candidates[3] = {
		nuwa_dsb_pick_pid(__atomic_load_n(&nuwa_sb_public, __ATOMIC_ACQUIRE)),
		nuwa_dsb_pick_pid(__atomic_load_n(&nuwa_bbd_public, __ATOMIC_ACQUIRE)),
		nuwa_dsb_pick_pid(__atomic_load_n(&nuwa_lsd_public, __ATOMIC_ACQUIRE)),
	};
	uint32_t pid = 0;
	for (unsigned i = 0; i < 3; ++i) {
		if (candidates[i] > 1u && candidates[i] <= 0x7fffffffu) {
			pid = candidates[i];
			break;
		}
	}
	if (!pid) {
		nuwa_dsb_publish(0, "-", 0, 0, 0, 0, 0, (uint64_t)vm_kernel_slide, 0, 0, NULL, 0);
		__atomic_store_n(&nuwa_diag_sb_busy, 0u, __ATOMIC_RELEASE);
		return;
	}

	char comm[17] = {0};
	proc_t proc = proc_find((int)pid);
	if (proc == PROC_NULL) {
		nuwa_dsb_publish(pid, "-", ESRCH, 0, 0, 0, 0, (uint64_t)vm_kernel_slide, 0, 0, NULL, 0);
		__atomic_store_n(&nuwa_diag_sb_busy, 0u, __ATOMIC_RELEASE);
		return;
	}
	for (unsigned i = 0; i < 16; ++i) {
		unsigned char ch = (unsigned char)__atomic_load_n(&proc->p_comm[i], __ATOMIC_RELAXED);
		if (!ch) {
			break;
		}
		comm[i] = ch >= 33 && ch <= 126 ? (char)ch : '_';
	}
	uint64_t proc_uid = proc_uniqueid(proc);
	task_t task = proc_task(proc);
	if (!proc_uid || proc_uid == UINT64_MAX || task == TASK_NULL) {
		proc_rele(proc);
		nuwa_dsb_publish(pid, comm[0] ? comm : "-", ESRCH, 0, 0, 0, 0,
		    (uint64_t)vm_kernel_slide, 0, 0, NULL, 0);
		__atomic_store_n(&nuwa_diag_sb_busy, 0u, __ATOMIC_RELEASE);
		return;
	}
	task_reference(task);
	proc_rele(proc);

	uint64_t uid = nuwa_wc_task_id(task);
	if (!uid || uid == UINT64_MAX || get_task_uniqueid(task) != proc_uid) {
		task_deallocate(task);
		nuwa_dsb_publish(pid, comm[0] ? comm : "-", ESRCH, 0, 0, 0, 0,
		    (uint64_t)vm_kernel_slide, 0, 0, NULL, 0);
		__atomic_store_n(&nuwa_diag_sb_busy, 0u, __ATOMIC_RELEASE);
		return;
	}

	vm_map_t map = get_task_map_reference(task);
	uint64_t map_min = map != VM_MAP_NULL ? get_map_min(map) : 0;
	uint64_t map_max = map != VM_MAP_NULL ? get_map_max(map) : 0;
	uint64_t sc = 0, sb = 0;
	if (map != VM_MAP_NULL) {
		nuwa_dsb_read_dyld(task, uid, map, map_min, map_max, &sc, &sb);
	}

	uint64_t ids[WC_THREADS + 1];
	int bytes = fill_taskthreadlist(task, ids, WC_THREADS + 1, true);
	uint32_t total = 0, waiting = 0, running = 0;
	struct nuwa_dsb_slot slots[NUWA_DSB_SLOTS];
	unsigned slot_count = 0;
	for (unsigned i = 0; i < NUWA_DSB_SLOTS; ++i) {
		slots[i] = (struct nuwa_dsb_slot){0};
	}

	if (bytes > 0 && bytes % (int)sizeof(ids[0]) == 0) {
		total = (uint32_t)bytes / (uint32_t)sizeof(ids[0]);
		unsigned walk = total > WC_THREADS ? WC_THREADS : total;
		int has_main = 0;
		for (unsigned i = 0; i < walk; ++i) {
			thread_t th = task_findtid(task, ids[i]);
			if (th == THREAD_NULL) {
				continue;
			}
			struct nuwa_wc_thread_sample samp = {0};
			nuwa_wc_thread_sample(th, &samp);
			unsigned is_main = (thread_get_tag(th) & THREAD_TAG_MAINTHREAD) != 0;
			thread_deallocate(th);

			if (samp.state_valid) {
				if (samp.waiting) ++waiting;
				if (samp.running) ++running;
			} else {
				char m = ' ';
				/* Fall back to running/waiting counters only from valid samples. */
				(void)m;
			}

			struct nuwa_dsb_slot cand = {
				.tid = ids[i],
				.kern_pc = samp.continuation,
				.pc = samp.pc,
				.lr = samp.lr,
				.fp = samp.fp,
				.sp = samp.sp,
				.x0 = samp.x0,
				.waiting = samp.waiting,
				.running = samp.running,
			};
			if (is_main && !has_main) {
				if (slot_count > 0) {
					unsigned move = slot_count < NUWA_DSB_SLOTS ? slot_count : NUWA_DSB_SLOTS - 1;
					memmove(&slots[1], &slots[0], move * sizeof(slots[0]));
				}
				slots[0] = cand;
				if (slot_count < NUWA_DSB_SLOTS) ++slot_count;
				has_main = 1;
			} else if (slot_count < NUWA_DSB_SLOTS) {
				slots[slot_count++] = cand;
			} else if (cand.waiting && !has_main && !slots[NUWA_DSB_SLOTS - 1].waiting) {
				slots[NUWA_DSB_SLOTS - 1] = cand;
			} else if (cand.waiting && slots[NUWA_DSB_SLOTS - 1].tid && !slots[NUWA_DSB_SLOTS - 1].waiting) {
				slots[NUWA_DSB_SLOTS - 1] = cand;
			}
		}
		if (map != VM_MAP_NULL && nuwa_wc_task_id(task) == uid) {
			for (unsigned i = 0; i < slot_count; ++i) {
				if (slots[i].fp) {
					slots[i].frames = nuwa_dsb_walk_fp(task, uid, map,
					    map_min, map_max, slots[i].fp, slots[i].frame);
				}
			}
		}
	}

	if (map != VM_MAP_NULL) {
		vm_map_t cur = get_task_map_reference(task);
		if (cur != map || nuwa_wc_task_id(task) != uid) {
			sc = 0;
			sb = 0;
		}
		if (cur != VM_MAP_NULL) {
			vm_map_deallocate(cur);
		}
		vm_map_deallocate(map);
	}
	task_deallocate(task);
	nuwa_dsb_publish(pid, comm[0] ? comm : "-", 0, total, waiting, running, 1,
	    (uint64_t)vm_kernel_slide, sc, sb, slots, slot_count);
	__atomic_store_n(&nuwa_diag_sb_busy, 0u, __ATOMIC_RELEASE);
}

static void
nuwa_dsb_frame_rows(char (*rows)[120], unsigned cap, unsigned *np, unsigned cols,
    const char *prefix, const struct nuwa_dsb_slot *slot)
{
	unsigned n = *np;
	unsigned frames = slot->frames;
	if (frames > NUWA_DSB_FRAMES) {
		frames = NUWA_DSB_FRAMES;
	}
	unsigned row = 0;
	for (unsigned base = 0; base < frames && row < 4 && n < cap; base += 3, ++row) {
		uint64_t a = slot->frame[base];
		uint64_t b = base + 1 < frames ? slot->frame[base + 1] : 0;
		uint64_t c = base + 2 < frames ? slot->frame[base + 2] : 0;
		snprintf(rows[n++], cols + 1, "%s%u %llx %llx %llx", prefix, row,
		    (unsigned long long)a, (unsigned long long)b,
		    (unsigned long long)c);
	}
	*np = n;
}

unsigned nuwa_diag_sb_rows(char (*rows)[120], unsigned cap, unsigned cols);
unsigned
nuwa_diag_sb_rows(char (*rows)[120], unsigned cap, unsigned cols)
{
	if (!cap || cols < 16u) {
		return 0;
	}
	if (cols > 119u) {
		cols = 119u;
	}
	uint64_t seq = __atomic_load_n(&nuwa_diag_sb_pub.seq, __ATOMIC_SEQ_CST);
	if (!seq || (seq & 1ull)) {
		snprintf(rows[0], cols + 1, "SHOT pending");
		return 1;
	}
	uint32_t pid = nuwa_diag_sb_pub.pid;
	uint32_t total = nuwa_diag_sb_pub.total;
	uint32_t waiting = nuwa_diag_sb_pub.waiting;
	uint32_t running = nuwa_diag_sb_pub.running;
	unsigned active = nuwa_diag_sb_pub.active;
	unsigned slot_count = nuwa_diag_sb_pub.slot_count;
	int err = nuwa_diag_sb_pub.error;
	uint64_t ks = nuwa_diag_sb_pub.ks;
	uint64_t sc = nuwa_diag_sb_pub.sc;
	uint64_t sb = nuwa_diag_sb_pub.sb;
	char comm[17];
	strlcpy(comm, nuwa_diag_sb_pub.comm, sizeof(comm));
	struct nuwa_dsb_slot slots[NUWA_DSB_SLOTS];
	for (unsigned i = 0; i < NUWA_DSB_SLOTS; ++i) {
		slots[i] = nuwa_diag_sb_pub.slot[i];
	}
	if (__atomic_load_n(&nuwa_diag_sb_pub.seq, __ATOMIC_SEQ_CST) != seq) {
		return 0;
	}

	unsigned n = 0;
	if (!active) {
		if (err && pid) {
			snprintf(rows[n++], cols + 1, "SHOT %s p%u err=%d ks=%llx",
			    comm[0] ? comm : "-", pid, err, (unsigned long long)ks);
		} else {
			snprintf(rows[n++], cols + 1, "SHOT NONE ks=%llx", (unsigned long long)ks);
		}
	} else {
		snprintf(rows[n++], cols + 1, "SHOT %.12s n=%u w=%u r=%u ks=%llx sc=%llx sb=%llx",
		    comm[0] ? comm : "-", total, waiting, running,
		    (unsigned long long)ks, (unsigned long long)sc, (unsigned long long)sb);
	}
	if (nuwa_dsb_dead_valid) {
		uint64_t dseq = __atomic_load_n(&nuwa_dsb_dead_seq, __ATOMIC_SEQ_CST);
		if (!(dseq & 1ull)) {
			struct nuwa_dsb_pub dead = nuwa_dsb_dead;
			if (dseq == __atomic_load_n(&nuwa_dsb_dead_seq, __ATOMIC_SEQ_CST) &&
			    n < cap) {
				snprintf(rows[n++], cols + 1, "DEAD p%u %.11s n=%u w=%u r=%u",
				    dead.pid, dead.comm[0] ? dead.comm : "-",
				    dead.total, dead.waiting, dead.running);
				if (dead.slot_count && n < cap) {
					const struct nuwa_dsb_slot *s = &dead.slot[0];
					snprintf(rows[n++], cols + 1,
					    "DT0 C=%llx U=%llx,%llx x0=%llx f=%u",
					    (unsigned long long)s->kern_pc,
					    (unsigned long long)s->pc,
					    (unsigned long long)s->lr,
					    (unsigned long long)s->x0,
					    s->frames);
					nuwa_dsb_frame_rows(rows, cap, &n, cols, "DF", s);
					if (n < cap) {
						snprintf(rows[n++], cols + 1,
						    "DX0 %llx %llx %llx %llx",
						    (unsigned long long)dead.slot[0].x0,
						    (unsigned long long)dead.slot[1].x0,
						    (unsigned long long)dead.slot[2].x0,
						    (unsigned long long)dead.slot[3].x0);
					}
				}
			}
		}
	}
	if (!active) {
		return n;
	}
	for (unsigned i = 0; i < slot_count && i < NUWA_DSB_SLOTS && n < cap; ++i) {
		snprintf(rows[n++], cols + 1, "T%u C=%llx U=%llx,%llx,%llx,%llx f=%u",
		    i, (unsigned long long)slots[i].kern_pc,
		    (unsigned long long)slots[i].pc, (unsigned long long)slots[i].lr,
		    (unsigned long long)slots[i].fp, (unsigned long long)slots[i].sp,
		    slots[i].frames);
	}
	if (slot_count && n < cap) {
		nuwa_dsb_frame_rows(rows, cap, &n, cols, "F", &slots[0]);
		for (unsigned i = 1; i < slot_count && i < NUWA_DSB_SLOTS && n < cap; ++i) {
			if (!slots[i].frames) {
				continue;
			}
			snprintf(rows[n++], cols + 1, "U%u %llx %llx %llx", i,
			    (unsigned long long)slots[i].frame[0],
			    (unsigned long long)slots[i].frame[1],
			    (unsigned long long)slots[i].frame[2]);
		}
		if (n < cap) {
			snprintf(rows[n++], cols + 1, "X0 %llx %llx %llx %llx",
			    (unsigned long long)slots[0].x0,
			    (unsigned long long)slots[1].x0,
			    (unsigned long long)slots[2].x0,
			    (unsigned long long)slots[3].x0);
		}
	}
	return n;
}

#endif
