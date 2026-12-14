// SPDX-License-Identifier: MIT
// Adapted for nuwa from docs/vendor/arm64e-fuxi/device/package/BootFaultProbe.c
// (MIT, 8181 bytes, SHA-256 64ab996a458265def45c81d53d7a209b60a01b3983f4a02ec35050fab6ee1b8a).
// Only the two hooks called by nuwa BootProgress.c are kept; compiled only when
// NUWA_FAULT_PROBE is defined (diagnostic builds).
#include <kern/task.h>
#include <kern/thread.h>
#include <arm/thread.h>
#include <kern/misc_protos.h>
#include <mach/arm/thread_status.h>
#include <mach/vm_region.h>
#include <string.h>
#include <vm/vm_map.h>

extern int proc_selfpid(void);
extern void proc_selfname(char *, int);

/* The abort()/pthread_kill path leaves the dying thread's user state in
 * current_thread(); append its PC/LR and bounded FP chain to the CRASH row. */
void
boot_progress_exit_fault(int pid, unsigned signal, char *out, unsigned long capacity)
{
	arm_saved_state_t *state;
	char name[32] = {0};
	uint64_t pc, lr, sp, fp, slide, frame;
	unsigned long n;
	unsigned depth;

	if (!out || !capacity || pid != proc_selfpid()) {
		return;
	}
	state = find_user_regs(current_thread());
	if (!state || !is_saved_state64(state)) {
		return;
	}
	proc_selfname(name, sizeof(name));
	pc = (uint64_t)get_saved_state_pc(state);
	lr = (uint64_t)get_saved_state_lr(state);
	sp = (uint64_t)get_saved_state_sp(state);
	fp = (uint64_t)get_saved_state_fp(state);
	slide = (uint64_t)current_task()->task_shared_region_slide;
	n = snprintf(out, capacity, "p%d %.20s sig%u PC%llx LR%llx SP%llx FP%llx +%llx bt",
	    pid, name, signal, pc, lr, sp, fp, slide);
	if (n >= capacity) {
		return;
	}
	frame = fp;
	for (depth = 0; depth < 12 && frame && !(frame & 15) && n + 16 < capacity; ++depth) {
		uint64_t pair[2];
		if (copyin(frame, pair, sizeof(pair))) {
			break;
		}
		n += snprintf(out + n, capacity - n, " %llx", pair[1]);
		if (pair[0] <= frame || pair[0] - frame > 1048576) {
			break;
		}
		frame = pair[0];
	}
}

/* REASON-SCAN: an aborting process that died of an uncaught exception still
 * holds the exception text in its writable malloc regions. Scan them for the
 * printable run containing "uncaught exception" or "reason: ". */
#define NUWA_REASON_CHUNK 65536
#define NUWA_REASON_OVERLAP 512
static char nuwa_reason_chunk[NUWA_REASON_CHUNK + 1];
static volatile int nuwa_reason_busy;

void
boot_progress_exit_reason(int pid, unsigned signal, char *out, unsigned long capacity)
{
	vm_map_t map;
	vm_map_offset_t addr = 0;
	uint64_t scanned = 0;
	int best = 0;
	unsigned long best_len = 0;

	if (!out || !capacity) {
		return;
	}
	out[0] = 0;
	if (signal != 6 || pid != proc_selfpid() ||
	    __atomic_exchange_n(&nuwa_reason_busy, 1, __ATOMIC_ACQUIRE)) {
		return;
	}
	map = current_map();
	while (scanned < (160ull << 20) && best < 3) {
		vm_map_size_t size = 0;
		natural_t depth = 0;
		vm_region_submap_info_data_64_t info;
		mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_V2_COUNT_64;

		if (vm_map_region_recurse_64(map, &addr, &size, &depth,
		    (vm_region_submap_info_64_t)&info, &count) != KERN_SUCCESS) {
			break;
		}
		vm_map_offset_t base = addr;
		addr += size;
		if (info.is_submap ||
		    (info.protection & (VM_PROT_READ | VM_PROT_WRITE)) != (VM_PROT_READ | VM_PROT_WRITE) ||
		    info.user_tag < 1 || info.user_tag > 11) {
			continue;
		}
		for (vm_map_offset_t off = 0; off < size && best < 3;
		    off += NUWA_REASON_CHUNK - NUWA_REASON_OVERLAP) {
			unsigned long len = (size - off) < NUWA_REASON_CHUNK ?
			    (unsigned long)(size - off) : NUWA_REASON_CHUNK;
			unsigned long start = 0;
			if (copyin((user_addr_t)(base + off), nuwa_reason_chunk, len)) {
				continue;
			}
			scanned += len;
			for (unsigned long i = 0; i <= len; ++i) {
				int ok = i < len && (unsigned char)nuwa_reason_chunk[i] >= 0x20 &&
				    (unsigned char)nuwa_reason_chunk[i] < 0x7f;
				if (ok) {
					continue;
				}
				if (i - start >= 24) {
					char saved = nuwa_reason_chunk[i];
					int rank, has_uncaught, has_reason;
					nuwa_reason_chunk[i] = 0;
					has_uncaught = strnstr(nuwa_reason_chunk + start,
					    "uncaught exception", i - start) != 0;
					has_reason = strnstr(nuwa_reason_chunk + start,
					    "reason: ", i - start) != 0;
					rank = has_uncaught ? (has_reason ? 3 : 2) :
					    (has_reason ? 1 : 0);
					if (rank > best ||
					    (rank == best && rank >= 2 && (i - start) > best_len)) {
						unsigned long m = (i - start) < capacity - 1 ? i - start : capacity - 1;
						memcpy(out, nuwa_reason_chunk + start, m);
						out[m] = 0;
						best = rank;
						best_len = i - start;
					}
					nuwa_reason_chunk[i] = saved;
					if (best >= 3) {
						break;
					}
				}
				start = i + 1;
			}
		}
	}
	__atomic_store_n(&nuwa_reason_busy, 0, __ATOMIC_RELEASE);
}
