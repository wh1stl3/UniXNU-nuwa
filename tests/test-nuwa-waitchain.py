#!/usr/bin/env python3
"""Exercise the real wait-chain worker, formatter and scalar recorder on host."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
C = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "NuwaWaitchain.h"

enum { THREAD_TAG_MAINTHREAD = 1, PROC_ALLPROCLIST = 1, PROC_NOWAITTRANS = 2,
       PROC_RETURNED = 0, PROC_RETURNED_DONE = 1 };
struct mock_thread { uint64_t id; unsigned tag, refs; struct nuwa_wc_thread_sample sample; };
struct mock_task { struct mock_thread threads[65]; unsigned n, refs; uint64_t uid, task_id; };
struct mock_proc { int p_pid; char p_comm[17]; uint64_t uid; struct mock_task *task; unsigned refs, live; };
typedef struct mock_thread *thread_t;
typedef struct mock_task *task_t;
typedef struct mock_proc *proc_t;
#define PROC_NULL NULL
#define TASK_NULL NULL
#define THREAD_NULL NULL

static struct wc_core core;
static struct mock_task tasks[3];
static struct mock_proc procs[3];
static uint64_t now, advance_on_list;
static unsigned refs, change_task_id_on_list, reuse_after_walk, find_calls;
static uint64_t mach_absolute_time(void) { return now; }
static void absolutetime_to_nanoseconds(uint64_t value, uint64_t *out) { *out = value; }
static int PE_parse_boot_argn(const char *key, void *value, unsigned size) {
  assert(!strcmp(key, "nuwa-waitchain") && size == sizeof(unsigned));
  *(unsigned *)value = 1; return 1;
}
static proc_t proc_find(int pid) {
  ++find_calls;
  for (unsigned i=0; i<3; ++i)
    if (procs[i].live && procs[i].p_pid == pid) { ++procs[i].refs; ++refs; return &procs[i]; }
  return NULL;
}
static void proc_rele(proc_t p) { assert(p->refs-- && refs--); }
static uint64_t proc_uniqueid(proc_t p) { return p->uid; }
static task_t proc_task(proc_t p) { assert(p->refs); return p->task; }
static void task_reference(task_t t) { ++t->refs; ++refs; }
static void task_deallocate(task_t t) { assert(t->refs-- && refs--); }
static uint64_t get_task_uniqueid(task_t t) {
  assert(t->refs);
  unsigned proc_held=0;
  for(unsigned i=0;i<3;++i) if(procs[i].task==t && procs[i].refs) proc_held=1;
  assert(proc_held);
  return t->uid;
}
static void proc_iterate(unsigned flags, int (*callback)(proc_t,void *), void *arg,
                         void *filter, void *filterarg) {
  assert(flags==(PROC_ALLPROCLIST|PROC_NOWAITTRANS) && !filter && !filterarg);
  for(unsigned i=0;i<3;++i) {
    if(!procs[i].live) continue;
    proc_t p=proc_find(procs[i].p_pid);
    assert(p);
    int result=callback(p,arg);
    proc_rele(p);
    if(result==PROC_RETURNED_DONE) {
      if(reuse_after_walk) {
        p->uid=2002; p->task->uid=2002; p->task->task_id=102002;
        reuse_after_walk=0;
      }
      break;
    }
    assert(result==PROC_RETURNED);
  }
}
static int fill_taskthreadlist(task_t t, void *buf, int count, bool unique) {
  assert(t->refs && unique);
  now+=advance_on_list; advance_on_list=0;
  if(change_task_id_on_list) { ++t->task_id; change_task_id_on_list=0; }
  unsigned n = t->n < (unsigned)count ? t->n : (unsigned)count;
  for (unsigned i=0; i<n; ++i) ((uint64_t *)buf)[i] = t->threads[i].id;
  return (int)(n * sizeof(uint64_t));
}
static thread_t task_findtid(task_t t, uint64_t id) {
  for (unsigned i=0; i<t->n; ++i)
    if (t->threads[i].id == id) { ++t->threads[i].refs; ++refs; return &t->threads[i]; }
  return NULL;
}
static unsigned thread_get_tag(thread_t t) { return t->tag; }
static void thread_deallocate(thread_t t) { assert(t->refs-- && refs--); }
int nuwa_wc_start(void) {
  if(core.enabled==WC_INACTIVE)
    assert(core.targets[0].pid==(uint32_t)procs[0].p_pid &&
           core.targets[0].uid==tasks[0].task_id);
  uint64_t state=WC_INACTIVE;
  return __atomic_compare_exchange_n(&core.enabled,&state,WC_ACTIVE,0,
                                     __ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
}
void nuwa_wc_finish(void) { core.enabled=WC_FINISHED; }
void nuwa_wc_target(unsigned r, uint32_t p, uint64_t u) { wc_target_set(&core,r,p,u); }
uint64_t nuwa_wc_task_id(void *p) { task_t t=p; assert(t->refs); return t->task_id; }
int nuwa_wc_pending(uint64_t t, struct wc_snapshot *s) { return wc_read(&core,t,s); }
int nuwa_wc_group(uint32_t p, uint64_t u) { return wc_group_add(&core,p,u); }
void nuwa_wc_drain(void) { wc_event_drain(&core); }
void nuwa_wc_note_drop(void) { wc_drop(&core); }
uint64_t nuwa_wc_drops(unsigned *lost) { *lost=(unsigned)core.drop_count_lost; return core.drops; }
void nuwa_wc_thread_sample(void *p, struct nuwa_wc_thread_sample *out) {
  thread_t t=p; assert(t->refs); *out=t->sample;
}

#include "NuwaWaitchainWorker.h"

static void init_proc(unsigned i, int pid, uint64_t uid, const char *name) {
  procs[i]=(struct mock_proc){.p_pid=pid,.uid=uid,.task=&tasks[i],.live=1};
  snprintf(procs[i].p_comm,sizeof(procs[i].p_comm),"%s",name);
  tasks[i].uid=uid;
  tasks[i].task_id=uid+100000;
  tasks[i].n=1;
  tasks[i].threads[0]=(struct mock_thread){.id=(uint64_t)(i+1)*10,
    .tag=THREAD_TAG_MAINTHREAD,
    .sample={.pc=0x123456+i,.state_valid=1,.pc_valid=1,.waiting=1,.receiving=1}};
}
static void start_wait(uint64_t tid, uint32_t pid, uint64_t uid, uint64_t dstuid) {
  assert(wc_begin(&core,tid,pid,uid,now,1,77));
  wc_peer(&core,tid,dstuid,123,now);
  wc_mark(&core,tid,WC_SEND_OK,WC_EV_SEND,now,0);
  wc_mark(&core,tid,WC_RECV_ENTER,WC_EV_RECV,now,0);
  wc_mark(&core,tid,WC_RECV_ARMED,WC_EV_ARM,now,0);
}

static void reset_worker(void) {
  assert(!refs);
  memset(&core,0,sizeof(core));
  memset(tasks,0,sizeof(tasks)); memset(procs,0,sizeof(procs));
  memset(&nuwa_wc_published,0,sizeof(nuwa_wc_published));
  memset(&nuwa_sbt_public,0,sizeof(nuwa_sbt_public));
  memset(&nuwa_sbt_capture,0,sizeof(nuwa_sbt_capture));
  nuwa_sbt_collect=0;
  memset(nuwa_wc_last_rows,0,sizeof(nuwa_wc_last_rows));
  nuwa_wc_worker_busy=nuwa_wc_configured=nuwa_wc_requested=0;
  nuwa_wc_started=nuwa_wc_done=nuwa_wc_error=0;
  nuwa_wc_window_start=nuwa_wc_last_uid=nuwa_wc_heartbeat=0;
  nuwa_sbt_turn=nuwa_sbt_last_uid=nuwa_sbt_last_tid=0;
  nuwa_wc_last_pid=nuwa_wc_last_count=0;
  nuwa_wc_epoch=0; nuwa_wc_banner_visible=0;
  change_task_id_on_list=reuse_after_walk=find_calls=0; advance_on_list=0;
}

static void test_thread_census(void) {
  char row[120];
  reset_worker(); init_proc(0,26,1001,"SpringBoard");
  nuwa_wc_banner_visible=1; tasks[0].n=33;
  for(unsigned i=0;i<tasks[0].n;++i) {
    tasks[0].threads[i]=(struct mock_thread){.id=10+i,.tag=i?0:THREAD_TAG_MAINTHREAD,
      .sample={.pc=0x1000+i,.lr=0x2000,.fp=0x3000,.state=4,
               .state_valid=1,.pc_valid=1,.running=1}};
  }
  now=1000000000ull; nuwa_wc_worker(26);
  assert(nuwa_sbf_row(row,79) && strstr(row,"pc=1000 lr=2000 fp=3000 img=? chain=?"));
  assert(nuwa_sbt_row(row,119,0) && strstr(row,"n=33 t0=R pc=1000") &&
         strstr(row,"trunc"));
  uint32_t seen=0;
  for(unsigned pass=0;pass<8;++pass) {
    assert(nuwa_sbt_row(row,119,pass*2) && strstr(row,"t0=R pc=1000"));
    for(unsigned i=0;i<32;++i) {
      char expected[32];
      snprintf(expected,sizeof(expected),"t%u=R pc=%x",i,0x1000+i);
      if(strstr(row,expected))seen|=1u<<i;
    }
    now+=2000000000ull; nuwa_wc_worker(26);
  }
  assert(seen==UINT32_MAX);
  tasks[0].threads[1].sample.running=0;
  tasks[0].threads[1].sample.waiting=1;
  tasks[0].threads[1].sample.receiving=1;
  tasks[0].threads[2].sample.running=0;
  tasks[0].threads[2].sample.waiting=1;
  tasks[0].threads[2].sample.sending=1;
  tasks[0].threads[3].sample.running=0;
  tasks[0].threads[3].sample.waiting=1;
  tasks[0].threads[4].sample.state_valid=0;
  unsigned modes=0;
  for(unsigned pass=0;pass<8;++pass) {
    now+=2000000000ull; nuwa_wc_worker(26);
    assert(nuwa_sbt_row(row,119,pass*2));
    if(strstr(row,"t1=C pc=1001"))modes|=1;
    if(strstr(row,"t2=S pc=1002"))modes|=2;
    if(strstr(row,"t3=W pc=1003"))modes|=4;
    if(strstr(row,"t4=? pc=1004"))modes|=8;
  }
  assert(modes==15);
  assert(nuwa_sbt_row(row,10,4) && !strcmp(row,"SBT trunc"));
  tasks[0].n=65;
  for(unsigned i=33;i<65;++i) tasks[0].threads[i].id=10+i;
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_sbt_row(row,79,0) && strstr(row,"n=65+") &&
         strstr(row,"main=?") && strstr(row,"trunc"));
  assert(nuwa_sbf_row(row,79) && strstr(row,"chain=? img=?"));
  now+=7000000000ull;
  assert(nuwa_sbt_row(row,79,0) && strstr(row,"n=65+") && strstr(row,"trunc ~"));
  assert(!refs);
}

static void test_main_and_coverage(void) {
  char row[120], before[120]; uint32_t seen=0;
  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  tasks[0].n=32;
  for(unsigned i=0;i<32;++i) {
    tasks[0].threads[i]=(struct mock_thread){.id=10+i,
      .tag=i==15?THREAD_TAG_MAINTHREAD:0,
      .sample={.pc=0x10000000u+i,.state_valid=1,.pc_valid=1,.waiting=1}};
  }
  now=1000000000ull;
  for(unsigned pass=0;pass<8;++pass) {
    nuwa_wc_worker(26);
    assert(nuwa_sbt_row(row,119,pass*2) && strstr(row,"t0=W pc=1000000f"));
    if(!pass)printf("SBT 119 cols: %s\n",row);
    for(unsigned i=1;i<32;++i) {
      unsigned original=i<=15?i-1:i;
      char expected[40];
      snprintf(expected,sizeof expected,"t%u=W pc=%x",i,0x10000000u+original);
      if(strstr(row,expected))seen|=1u<<i;
    }
    now+=2000000000ull;
  }
  assert(seen==0xfffffffeu);
  /* At 79 columns, full PCs can require more pages; none is skipped. */
  seen=0; unsigned cover=0;
  for(unsigned pass=0;pass<32;++pass) {
    nuwa_wc_worker(26);
    assert(nuwa_sbt_row(row,79,pass*2) && strlen(row)<=79 &&
           strstr(row,"t0=W pc=1000000f"));
    if(!pass)printf("SBT 79 cols: %s\n",row);
    for(unsigned i=1;i<32;++i) {
      char expected[12]; snprintf(expected,sizeof expected," t%u=W ",i);
      if(strstr(row,expected))seen|=1u<<i;
    }
    if(seen==0xfffffffeu && !cover)cover=pass+1;
    now+=2000000000ull;
  }
  assert(seen==0xfffffffeu);
  printf("SBT 32-thread coverage: 8 samples at 119 cols; %u at 79 cols\n",cover);
  assert(nuwa_sbt_row(before,79,0));
  now+=7000000000ull;
  assert(nuwa_sbt_row(row,79,0) && strlen(row)<=79 &&
         !strncmp(row,before,strlen(before)) && !strcmp(row+strlen(before)," ~"));
  printf("SBT stale: %s\n",row);
  seen=0;
  for(unsigned i=0;i<32;++i)tasks[0].threads[i].sample.pc=0xffffffff00000000ull+i;
  for(unsigned pass=0;pass<32;++pass) {
    now+=2000000000ull; nuwa_wc_worker(26);
    assert(nuwa_sbt_row(row,79,pass*2) && strlen(row)<=79 &&
           strstr(row,"t0=W pc=ffffffff0000000f"));
    for(unsigned i=1;i<32;++i) {
      char expected[12]; snprintf(expected,sizeof expected," t%u=W ",i);
      if(strstr(row,expected))seen|=1u<<i;
    }
  }
  assert(seen==0xfffffffeu);
  /* A uniquely tagged main outside the first 32 is promoted, not guessed. */
  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  tasks[0].n=33;
  for(unsigned i=0;i<33;++i) {
    tasks[0].threads[i]=(struct mock_thread){.id=10+i,
      .tag=i==32?THREAD_TAG_MAINTHREAD:0,
      .sample={.pc=0x2000+i,.state_valid=1,.pc_valid=1,.running=1}};
  }
  now=1000000000ull; nuwa_wc_worker(26);
  assert(nuwa_sbt_row(row,119,0) && strstr(row,"t0=R pc=2020") &&
         strstr(row,"t1=R pc=2000") && strstr(row,"trunc"));
  tasks[0].threads[0].tag=THREAD_TAG_MAINTHREAD;
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_sbt_row(row,119,0) && strstr(row,"main=?") && !strstr(row,"t0="));
  assert(!refs);
}

static void test_no_sample(void) {
  char rows[4][120]={{0}};
  reset_worker(); init_proc(0,26,1001,"SpringBoard");
  now=352000000000ull;
  nuwa_wc_worker(26);
  assert(!nuwa_wc_started && core.enabled==WC_INACTIVE && !find_calls);
  assert(nuwa_waitchain_rows(rows,4,79)==1 && strstr(rows[0],"pending"));
  now+=300000000000ull; /* target found in principle, but nothing painted */
  nuwa_wc_worker(26);
  assert(!nuwa_wc_started && core.enabled==WC_INACTIVE && !find_calls);
  nuwa_wc_banner_visible=1;
  tasks[0].threads[0].sample.state_valid=0;
  tasks[0].threads[0].sample.pc_valid=0;
  nuwa_wc_worker(26);
  assert(nuwa_wc_started && core.enabled==WC_ACTIVE);
  assert(nuwa_waitchain_rows(rows,4,79)==1 && strstr(rows[0],"SBW none") &&
         !strstr(rows[0],"done"));
  uint64_t start=nuwa_wc_window_start;
  now=start+599000000000ull;
  nuwa_wc_worker(26);
  assert(!nuwa_wc_last_count && nuwa_waitchain_rows(rows,4,79)==1 &&
         strstr(rows[0],"SBW none"));
  now=start+600000000000ull;
  nuwa_wc_worker(26);
  assert(core.enabled==WC_FINISHED && nuwa_waitchain_rows(rows,4,79)==1 &&
         !strcmp(rows[0],"SBW none done"));
  now+=100000000000ull;
  nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==1 && !strcmp(rows[0],"SBW none done"));

  /* Existing helper delay crosses the deadline: do not latch its late result. */
  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  tasks[0].threads[0].sample.state_valid=0; now=1000000000ull;
  nuwa_wc_worker(26); start=nuwa_wc_window_start;
  tasks[0].threads[0].sample.state_valid=1;
  now=start+599000000000ull; advance_on_list=2000000000ull;
  nuwa_wc_worker(26);
  assert(nuwa_wc_done && !nuwa_wc_last_count &&
         nuwa_waitchain_rows(rows,4,79)==1 && !strcmp(rows[0],"SBW none done"));

  /* A valid observation without an in-flight IPC is a real idle(obs) sample. */
  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  now=1000000000ull; nuwa_wc_worker(26); start=nuwa_wc_window_start;
  now+=1000000000ull; start_wait(10,26,tasks[0].task_id,99999);
  now+=1000000000ull; nuwa_wc_worker(26);
  assert(nuwa_wc_last_count==3 && nuwa_waitchain_rows(rows,4,79)==4 &&
         strstr(rows[0],"SBW 26 RECV"));
  wc_end(&core,10,now,0);
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_wc_last_count==3 && nuwa_waitchain_rows(rows,4,79)==1 &&
         strstr(rows[0],"idle(obs)"));
  now=start+600000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==3 &&
         strstr(rows[0],"SBW last p26 idle(obs) pc=123456 age=?ms done"));

  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  now=1000000000ull; nuwa_wc_worker(26); start=nuwa_wc_window_start;
  core.drops=1; now+=2000000000ull; nuwa_wc_worker(26);
  now=start+600000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==3 &&
         strstr(rows[0],"SBW last p26 LOST pc=123456 age=?ms done"));

  /* A valid PC with a busy scheduler sample is still a real capture. */
  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  tasks[0].threads[0].sample.state_valid=0;
  now=1000000000ull; nuwa_wc_worker(26); start=nuwa_wc_window_start;
  now+=2000000000ull; nuwa_wc_worker(26);
  now=start+600000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==3 &&
         strstr(rows[0],"SBW last p26 BUSY pc=123456 age=?ms done"));

  reset_worker(); init_proc(0,26,1001,"SpringBoard"); nuwa_wc_banner_visible=1;
  tasks[0].threads[0].sample.running=1;
  now=1000000000ull; nuwa_wc_worker(26); start=nuwa_wc_window_start;
  now+=1000000000ull; start_wait(10,26,tasks[0].task_id,99999);
  now+=1000000000ull; nuwa_wc_worker(26);
  now=start+600000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==3 &&
         strstr(rows[0],"SBW last p26 RUN pc=123456"));

  reset_worker(); init_proc(0,26,1001,"SpringBoard");
  nuwa_wc_banner_visible=1; core.enabled=WC_FINISHED;
  nuwa_wc_worker(26);
  assert(nuwa_wc_error && !nuwa_wc_done && nuwa_waitchain_rows(rows,4,79)==1 &&
         strstr(rows[0],"SBW error") && !strstr(rows[0],"done"));
}

int main(void) {
  char rows[4][120]={{0}};
  test_no_sample();
  test_thread_census();
  test_main_and_coverage();
  reset_worker();
  init_proc(0,25,1001,"SpringBoard");
  init_proc(1,48,2001,"abcdefghijklmnop");
  init_proc(2,51,3001,"service");
  /* The first B thread is deliberately not the main thread. */
  tasks[1].n=2;
  tasks[1].threads[1]=tasks[1].threads[0];
  tasks[1].threads[0]=(struct mock_thread){.id=99,.tag=0};
  /* The task UID check must occur while proc and task references are held. */
  struct nuwa_wc_process mismatch;
  tasks[0].uid=9999;
  assert(!nuwa_wc_resolve(25,0,&mismatch) && !refs);
  tasks[0].uid=1001;
  assert(!nuwa_wc_resolve(25,9999,&mismatch) && !refs);
  change_task_id_on_list=1;
  assert(!nuwa_wc_resolve(25,0,&mismatch) && !refs);
  tasks[0].task_id=101001;
  /* A painted banner alone does not start a window without a matching target. */
  nuwa_wc_banner_visible=1;
  procs[0].live=0;
  now=1000000000ull;
  nuwa_wc_worker(25);
  assert(!refs && core.enabled==WC_INACTIVE && !nuwa_wc_started);
  now+=700000000000ull;
  nuwa_wc_worker(25);
  assert(!refs && core.enabled==WC_INACTIVE && !nuwa_wc_started);
  procs[0].live=1;
  snprintf(procs[0].p_comm,sizeof(procs[0].p_comm),"SpringBoardUI");
  nuwa_wc_worker(25);
  assert(!refs && core.enabled==WC_INACTIVE && !nuwa_wc_started);
  snprintf(procs[0].p_comm,sizeof(procs[0].p_comm),"SpringBoard");
  tasks[0].threads[0].tag=0;
  nuwa_wc_worker(25);
  assert(!refs && core.enabled==WC_INACTIVE && !nuwa_wc_started);
  tasks[0].threads[0].tag=THREAD_TAG_MAINTHREAD;
  nuwa_wc_worker(25);
  assert(core.enabled==WC_ACTIVE && nuwa_wc_started && nuwa_wc_window_start==now);
  uint64_t window_start=now;
  assert(!refs && nuwa_waitchain_rows(rows,4,79)==1 && strstr(rows[0],"SBW none"));
  now+=100000000ull;
  start_wait(10,25,tasks[0].task_id,tasks[1].task_id);
  now+=2000000000ull;
  nuwa_wc_worker(25);
  assert(!refs && nuwa_waitchain_rows(rows,4,79)==4);
  assert(strstr(rows[0],"SBW 25 RECV") && strstr(rows[0],"pc=123456"));
  assert(strstr(rows[1],">48:abcdefghijkl") && strstr(rows[1],"CAND"));
  assert(!strcmp(rows[2],"SBW2 -"));
  /* A PID recycled after the task-ID walk must fail its referenced recheck. */
  reuse_after_walk=1;
  now+=100000000ull;
  nuwa_wc_worker(25);
  assert(!reuse_after_walk && !refs && nuwa_waitchain_rows(rows,4,79)==4 &&
         !strcmp(rows[1],"SBW1 -"));
  procs[1].uid=2001; tasks[1].uid=2001; tasks[1].task_id=102001;
  now+=100000000ull;
  nuwa_wc_worker(25);
  assert(!refs && nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[1],">48:abcdefghijkl"));
  now+=100000000ull;
  start_wait(20,48,tasks[1].task_id,tasks[2].task_id);
  now+=2000000000ull;
  nuwa_wc_worker(25);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[2],">51:service") &&
         strstr(rows[2],"CAND") && !refs);
  for(unsigned i=0;i<4;++i) assert(strlen(rows[i])<=79);
  assert(nuwa_waitchain_rows(rows,4,15)==1 && !strcmp(rows[0],"SBW trunc"));
  assert(!nuwa_waitchain_rows(rows,4,9));
  ++nuwa_wc_published.seq;
  assert(nuwa_waitchain_rows(rows,4,79)==1 && !strcmp(rows[0],"SBW busy"));
  ++nuwa_wc_published.seq;
  /* PID reuse cannot preserve a peer edge. */
  procs[1].uid=2002; tasks[1].uid=2002; tasks[1].task_id=102002;
  now+=2000000000ull;
  nuwa_wc_worker(25);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && !strcmp(rows[1],"SBW1 -"));
  procs[1].uid=2001; tasks[1].uid=2001; tasks[1].task_id=102001;
  char before_stale[4][120];
  assert(nuwa_waitchain_rows(before_stale,4,79)==4);
  now+=7000000000ull;
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[0],"SBW 25 RECV"));
  for(unsigned i=0;i<4;++i)
    assert(!strncmp(rows[i],before_stale[i],strlen(before_stale[i])) &&
           !strcmp(rows[i]+strlen(before_stale[i])," ~"));
  nuwa_wc_worker(25);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[1],">48:abcdefghijkl"));
  /* A verified peer is still shown if its main thread is unavailable. */
  tasks[1].threads[1].tag=0;
  now+=2000000000ull; nuwa_wc_worker(25);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[1],">48:abcdefghijkl") &&
         !strcmp(rows[2],"SBW2 -"));
  tasks[1].threads[1].tag=THREAD_TAG_MAINTHREAD;
  /* No main-thread identification is treated as busy, not guessed. */
  tasks[0].threads[0].tag=0;
  now+=2000000000ull; nuwa_wc_worker(25);
  assert(nuwa_waitchain_rows(rows,4,79)==1 && strstr(rows[0],"busy"));
  tasks[0].threads[0].tag=THREAD_TAG_MAINTHREAD;
  /* A new SpringBoard PID and generation replace the old target dynamically. */
  wc_end(&core,10,now,0);
  procs[0].p_pid=26; procs[0].uid=1002; tasks[0].uid=1002;
  tasks[0].task_id=101002; tasks[0].threads[0].id=40;
  tasks[0].threads[0].sample.pc=0xabcdef;
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(core.targets[0].pid==26 && core.targets[0].uid==tasks[0].task_id && !refs);
  start_wait(40,26,tasks[0].task_id,tasks[1].task_id);
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[0],"SBW 26 RECV") &&
         strstr(rows[0],"pc=abcdef"));
  tasks[0].threads[0].sample.pc=0x765432;
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==4 && strstr(rows[0],"pc=765432"));
  snprintf(procs[1].p_comm,sizeof(procs[1].p_comm),"renamed");
  procs[1].live=0; /* last CAND text is owned, not borrowed from a process */
  tasks[0].threads[0].tag=0; /* a later failed attempt must not replace the last capture */
  now+=2000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==1 && strstr(rows[0],"busy"));
  struct wc_pending saved_pending[WC_THREADS];
  struct wc_event saved_events[WC_EVENTS];
  memcpy(saved_pending,core.pending,sizeof(saved_pending));
  memcpy(saved_events,core.events,sizeof(saved_events));
  now=window_start+600000000000ull; nuwa_wc_worker(26);
  assert(nuwa_waitchain_rows(rows,4,79)==3 && strstr(rows[0],"SBW last p26 RECV") &&
         strstr(rows[0],"pc=765432") && strstr(rows[0]," done") &&
         core.enabled==WC_FINISHED && !nuwa_wc_start());
  assert(strstr(rows[1],">48:abcdefghijkl") && strstr(rows[1],"CAND") &&
         strstr(rows[2],">51:service") && strstr(rows[2],"CAND"));
  char last[120]; snprintf(last,sizeof(last),"%s",rows[0]);
  assert(!memcmp(saved_pending,core.pending,sizeof(saved_pending)) &&
         !memcmp(saved_events,core.events,sizeof(saved_events)));
  now+=100000000000ull; nuwa_wc_worker(26);
  assert(core.enabled==WC_FINISHED && !memcmp(saved_pending,core.pending,sizeof(saved_pending)) &&
          !memcmp(saved_events,core.events,sizeof(saved_events)));
  assert(nuwa_waitchain_rows(rows,4,79)==3 && !strcmp(rows[0],last));
  assert(nuwa_waitchain_rows(rows,2,79)==2 && !strcmp(rows[0],last) &&
         !strcmp(rows[1],"SBW trunc"));
  assert(nuwa_waitchain_rows(rows,1,79)==1 && !strcmp(rows[0],"SBW trunc"));
  assert(!refs);
  /* Maximum values never silently exceed the actual column budget. */
  struct wc_view v={.status=WC_VIEW_ACTIVE,.mode=WC_MODE_RECV,.pid=UINT32_MAX,
    .pc=UINT64_MAX,.pc_valid=1,.age_ms=UINT64_MAX,.age_valid=1,
    .sample_ms=UINT64_MAX,.drops=UINT64_MAX,.heartbeat=UINT64_MAX};
  v.edge[0]=(struct wc_edge_view){.present=1,.pid=UINT32_MAX,.age_valid=1,.age_ms=UINT64_MAX};
  strcpy(v.edge[0].name,"abcdefghijkl");
  unsigned n=wc_format_rows(rows,4,&v,79);
  for(unsigned i=0;i<n;++i) assert(strlen(rows[i])<=79);
  assert(wc_format_rows(rows,4,&v,20)==1 && !strcmp(rows[0],"SBW trunc"));
  v.last=1;
  n=wc_format_rows(rows,3,&v,79);
  assert(n==3 && strstr(rows[0]," done"));
  for(unsigned i=0;i<n;++i) assert(strlen(rows[i])<=79);
  return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-worker-") as tmp:
        source, exe = Path(tmp) / "worker.c", Path(tmp) / "worker"
        source.write_text(C)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-I", str(ROOT / "package/nuwa-waitchain"),
                        str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("wait-chain worker: proc/task refs, delayed start, terminal invalidation, task-ID reuse, two hops")


if __name__ == "__main__":
    main()
