/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_WAITCHAIN_H
#define NUWA_WAITCHAIN_H

#include "NuwaWaitchainCore.h"

struct nuwa_wc_thread_sample {
	uint64_t pc, lr, fp, sp, wait_event, continuation;
	uint32_t state, c_switch;
	unsigned state_valid, pc_valid, waiting, running, receiving, sending;
	uint64_t x0;
};

/* IPC hooks: scalar observations only; the port is borrowed under its lock. */
void nuwa_wc_begin(int, uint32_t);
void nuwa_wc_peer_locked(void *, uint32_t);
void nuwa_wc_send_result(uint32_t);
void nuwa_wc_receive_enter(void);
void nuwa_wc_receive_armed(void);
void nuwa_wc_end(uint32_t);

/* Process worker: caller owns any thread reference during thread_sample. */
int nuwa_wc_start(void);
void nuwa_wc_finish(void);
void nuwa_wc_target(unsigned, uint32_t, uint64_t);
uint64_t nuwa_wc_task_id(void *);
int nuwa_wc_pending(uint64_t, struct wc_snapshot *);
int nuwa_wc_group(uint32_t, uint64_t);
void nuwa_wc_thread_sample(void *, struct nuwa_wc_thread_sample *);
void nuwa_wc_user_registers(void *, struct nuwa_wc_thread_sample *);
char nuwa_wc_approx_mode(void *);
void nuwa_wc_drain(void);
void nuwa_wc_note_drop(void);
uint64_t nuwa_wc_drops(unsigned *);

#endif
