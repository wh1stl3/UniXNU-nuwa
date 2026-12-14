// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * nuwa 8796 Mach IPC observation adapter.
 *
 * Fixed-storage recorder inspired by the bounded SpringBoard profiling in
 * UniXNU/UniXNU-sheng@c8f92b208068eeaa4cd2b0f592671f04ee70076e
 * (BootLatencyTrace.c MIT; sheng-main-thread-profile.patch BSD-2-Clause-Patent,
 * Apple XNU changes APSL-2.0).  This is independently implemented for 8796.
 * Lock order and receiver/task lifetime are not qualified until deep review.
 */
#include <mach/mach_types.h>
#include <mach/mach_time.h>
#include <kern/kern_types.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/block_hint.h>
#include <ipc/ipc_port.h>
#include <ipc/ipc_mqueue.h>
#include <ipc/ipc_space.h>
#include <machine/machine_routines.h>
#include <arm/thread.h>
#include <arm64/proc_reg.h>
#include <mach/arm/thread_status.h>
#include "NuwaWaitchain.h"

static struct wc_core nuwa_wc;
static const char nuwa_wc_tag[] __attribute__((used)) = "NUWA-WAITCHAIN-20261129";

int
nuwa_wc_start(void)
{
	uint64_t state = WC_INACTIVE;
	return __atomic_compare_exchange_n(&nuwa_wc.enabled, &state, WC_ACTIVE, 0,
	    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

void
nuwa_wc_finish(void)
{
	__atomic_store_n(&nuwa_wc.enabled, WC_FINISHED, __ATOMIC_SEQ_CST);
}

void
nuwa_wc_target(unsigned role, uint32_t pid, uint64_t uid)
{
	wc_target_set(&nuwa_wc, role, pid, uid);
}

/* Task identity, not proc_uniqueid; exec may assign a new generation.
 * This relaxed load pairs with task_set_uniqueid's atomic store.  The value
 * carries no publication or ordering guarantee for any other data. */
uint64_t
nuwa_wc_task_id(void *opaque)
{
	task_t task = (task_t)opaque;
	return __atomic_load_n(&task->task_uniqueid, __ATOMIC_RELAXED);
}

void
nuwa_wc_begin(int wants_receive, uint32_t port_name)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	thread_t self = current_thread();
	task_t task = current_task();
	uint64_t tid = thread_tid(self);
	uint32_t pid = (uint32_t)task_pid(task);
	if (!wc_find(&nuwa_wc, tid) && !wc_target_pid_matches(&nuwa_wc, pid)) {
		return;
	}
	uint64_t uid = nuwa_wc_task_id(task);
	(void)wc_begin(&nuwa_wc, tid, pid, uid,
	    mach_absolute_time(), wants_receive, port_name);
}

/* Called by ipc_kmsg_send with the existing active-port mqueue lock held.
 * No pointer escapes the call.  The lock/lifetime contract is for deep review. */
void
nuwa_wc_peer_locked(void *opaque, uint32_t message_id)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	thread_t self = current_thread();
	uint64_t tid = thread_tid(self);
	struct wc_pending *pending = wc_find(&nuwa_wc, tid);
	if (!pending || __atomic_load_n(&pending->nested, __ATOMIC_SEQ_CST)) {
		return;
	}
	ipc_port_t port = (ipc_port_t)opaque;
	if (!ip_in_a_space(port) || ip_in_space(port, ipc_space_kernel) ||
	    ip_in_space(port, ipc_space_reply)) {
		return;
	}
	task_t receiver = port->ip_receiver->is_task;
	if (receiver == TASK_NULL) {
		return;
	}
	uint64_t uid = nuwa_wc_task_id(receiver);
	wc_peer(&nuwa_wc, tid, uid, message_id, mach_absolute_time());
}

void
nuwa_wc_send_result(uint32_t result)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	wc_mark(&nuwa_wc, thread_tid(current_thread()), result == 0 ? WC_SEND_OK : 0,
	    WC_EV_SEND, mach_absolute_time(), result);
}

void
nuwa_wc_receive_enter(void)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	wc_mark(&nuwa_wc, thread_tid(current_thread()), WC_RECV_ENTER, WC_EV_RECV,
	    mach_absolute_time(), 0);
}

void
nuwa_wc_receive_armed(void)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	wc_mark(&nuwa_wc, thread_tid(current_thread()), WC_RECV_ARMED, WC_EV_ARM,
	    mach_absolute_time(), 0);
}

void
nuwa_wc_end(uint32_t result)
{
	if (__atomic_load_n(&nuwa_wc.enabled, __ATOMIC_SEQ_CST) != WC_ACTIVE) {
		return;
	}
	wc_end(&nuwa_wc, thread_tid(current_thread()), mach_absolute_time(), result);
}

int
nuwa_wc_pending(uint64_t tid, struct wc_snapshot *out)
{
	return wc_read(&nuwa_wc, tid, out);
}

int
nuwa_wc_group(uint32_t pid, uint64_t uid)
{
	return wc_group_add(&nuwa_wc, pid, uid);
}

void
nuwa_wc_drain(void)
{
	wc_event_drain(&nuwa_wc);
}

void
nuwa_wc_note_drop(void)
{
	wc_drop(&nuwa_wc);
}

uint64_t
nuwa_wc_drops(unsigned *count_lost)
{
	*count_lost = (unsigned)__atomic_load_n(&nuwa_wc.drop_count_lost, __ATOMIC_SEQ_CST);
	return __atomic_load_n(&nuwa_wc.drops, __ATOMIC_SEQ_CST);
}

void
nuwa_wc_thread_sample(void *opaque, struct nuwa_wc_thread_sample *out)
{
	thread_t thread = (thread_t)opaque;
	*out = (struct nuwa_wc_thread_sample){0};
	boolean_t interrupts = ml_set_interrupts_enabled(FALSE);
	if (simple_lock_try(&thread->sched_lock, &thread_lck_grp)) {
		out->state = (uint32_t)thread->state;
		out->wait_event = thread->wait_event;
		out->c_switch = thread->c_switch;
#ifdef VM_KERNEL_UNSLIDE
		if (thread->continuation) {
			uint64_t unslid = (uint64_t)VM_KERNEL_UNSLIDE((vm_offset_t)(uintptr_t)thread->continuation);
			out->continuation = unslid ? unslid : (uint64_t)(uintptr_t)thread->continuation;
		}
#else
		out->continuation = (uint64_t)(uintptr_t)thread->continuation;
#endif
		out->waiting = (thread->state & TH_WAIT) != 0;
		out->running = (thread->state & TH_RUN) != 0;
		out->receiving = out->waiting && !out->running &&
		    thread->block_hint == kThreadWaitPortReceive &&
		    thread->wait_event == IPC_MQUEUE_RECEIVE;
		out->sending = out->waiting && !out->running &&
		    thread->block_hint == kThreadWaitPortSend;
		out->state_valid = 1;
		thread_unlock(thread);
	}
	ml_set_interrupts_enabled(interrupts);

	nuwa_wc_user_registers(thread, out);
}

/* Caller owns the thread reference. This part takes no scheduler lock. */
void
nuwa_wc_user_registers(void *opaque, struct nuwa_wc_thread_sample *out)
{
	thread_t thread = (thread_t)opaque;
	/* The caller's thread reference pins the PCB, not the register values. */
	const arm_saved_state_t *saved = get_user_regs(thread);
	if (saved && is_saved_state64(saved)) {
		const arm_saved_state64_t *regs = const_saved_state64(saved);
		uint32_t cpsr = __atomic_load_n(&regs->cpsr, __ATOMIC_RELAXED);
		out->pc = __atomic_load_n(&regs->pc, __ATOMIC_RELAXED);
		out->lr = __atomic_load_n(&regs->lr, __ATOMIC_RELAXED);
		out->fp = __atomic_load_n(&regs->fp, __ATOMIC_RELAXED);
		out->sp = __atomic_load_n(&regs->sp, __ATOMIC_RELAXED);
		out->x0 = __atomic_load_n(&regs->x[0], __ATOMIC_RELAXED);
		out->pc_valid = out->pc && PSR64_IS_USER64(cpsr);
	}
}

/* One approximate state load while the caller holds a thread reference.
 * Precedence follows xnu-8796 thread_basic_info; no scheduler lock is taken. */
char
nuwa_wc_approx_mode(void *opaque)
{
	thread_t thread = (thread_t)opaque;
	uint32_t state = (uint32_t)__atomic_load_n(&thread->state, __ATOMIC_RELAXED);
	return state & TH_TERMINATE ? 'H' : state & TH_RUN ? 'R' :
	    state & TH_UNINT ? 'U' : state & TH_SUSP ? 'S' :
	    state & TH_WAIT ? 'W' : '?';
}
