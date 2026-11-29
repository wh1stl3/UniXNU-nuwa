// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Compile only, with the XNU recipe used for the input kernel.  This object is
 * never linked into the kernel; derive-nuwa-waitchain-abi.py reads its section.
 */
#define FIELD(type, member) \
	__builtin_offsetof(type, member), sizeof(((type *)0)->member)

#if NUWA_WAITCHAIN_PROC_PROBE
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc_internal.h>

__attribute__((used, section("__DATA,__waitabi")))
const unsigned long nuwa_waitchain_abi_fields[] = {
	FIELD(struct proc, p_pid),
	FIELD(struct proc, p_comm),
};

unsigned long wc_probe_p_pid(struct proc *p) { return (unsigned long)p->p_pid; }
unsigned long wc_probe_p_comm(struct proc *p) { return (unsigned long)&p->p_comm; }
#else
#include <mach/mach_types.h>
#include <kern/kern_types.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <ipc/ipc_port.h>
#include <ipc/ipc_space.h>

__attribute__((used, section("__DATA,__waitabi")))
const unsigned long nuwa_waitchain_abi_fields[] = {
	FIELD(struct ipc_port, ip_receiver),
	FIELD(struct ipc_space, is_task),
	FIELD(struct task, bsd_info_ro),
	FIELD(struct task, threads),
	FIELD(struct thread, state),
	FIELD(struct thread, wait_event),
	FIELD(struct thread, saved.receive.object),
	FIELD(struct thread, c_switch),
	FIELD(struct thread, thread_id),
	FIELD(struct thread, task_threads),
};

unsigned long wc_probe_ip_receiver(struct ipc_port *p) { return (unsigned long)p->ip_receiver; }
unsigned long wc_probe_is_task(struct ipc_space *p) { return (unsigned long)p->is_task; }
unsigned long wc_probe_bsd_info_ro(struct task *p) { return (unsigned long)p->bsd_info_ro; }
unsigned long wc_probe_threads(struct task *p) { return (unsigned long)&p->threads; }
unsigned long wc_probe_state(struct thread *p) { return (unsigned long)p->state; }
unsigned long wc_probe_wait_event(struct thread *p) { return (unsigned long)p->wait_event; }
unsigned long wc_probe_ith_object(struct thread *p) { return (unsigned long)p->ith_object; }
unsigned long wc_probe_c_switch(struct thread *p) { return (unsigned long)p->c_switch; }
unsigned long wc_probe_thread_id(struct thread *p) { return (unsigned long)p->thread_id; }
unsigned long wc_probe_task_threads(struct thread *p) { return (unsigned long)&p->task_threads; }
#endif
