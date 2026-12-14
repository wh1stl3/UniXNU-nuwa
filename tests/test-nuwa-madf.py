#!/usr/bin/env python3
"""Host fixture for the real MADF worker, bounded walker and register reader."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PRELUDE = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* xnu-8796 layout names required by the shared, unused image helper. */
#define MH_MAGIC_64 0xfeedfacf
#define MH_EXECUTE 2
#define CPU_TYPE_ARM64 0x0100000c
#define LC_SEGMENT_64 0x19
#define LC_UUID 0x1b
struct user64_dyld_all_image_infos { uint32_t version,infoArrayCount; uint64_t infoArray,notification; };
struct user64_dyld_image_info { uint64_t imageLoadAddress,imageFilePath,imageFileModDate; };
struct mach_header_64 {
  uint32_t magic; int32_t cputype,cpusubtype; uint32_t filetype,ncmds,sizeofcmds,flags,reserved;
};
struct load_command { uint32_t cmd,cmdsize; };
struct segment_command_64 {
  uint32_t cmd,cmdsize; char segname[16]; uint64_t vmaddr,vmsize,fileoff,filesize;
  int32_t maxprot,initprot; uint32_t nsects,flags;
};
struct uuid_command { uint32_t cmd,cmdsize; unsigned char uuid[16]; };
#include "NuwaWaitchain.h"
#include "NuwaSbuCore.h"

typedef struct mock_map *vm_map_t;
typedef struct mock_task *task_t;
typedef struct mock_thread *thread_t;
typedef struct mock_proc *proc_t;
typedef struct { uint32_t cpsr; uint64_t pc,lr,fp,sp; uint64_t x[64]; } arm_saved_state64_t;
typedef struct { int is64; arm_saved_state64_t s; } arm_saved_state_t;
struct mock_map { uint64_t min,max; unsigned refs; unsigned char data[0x10000]; };
struct mock_thread { uint64_t tid; unsigned tag,refs,missing; int state; uint64_t continuation; arm_saved_state_t saved; };
struct mock_task { uint64_t proc_uid,task_uid; unsigned refs,n; vm_map_t map; struct mock_thread threads[65]; };
struct mock_proc { char p_comm[17],p_name[33]; int pid; uint64_t uid; task_t task; unsigned refs,live; };
#define TASK_NULL NULL
#define THREAD_NULL NULL
#define PROC_NULL NULL
#define VM_MAP_NULL NULL
#define THREAD_TAG_MAINTHREAD 1
#define TH_WAIT 0x01
#define TH_SUSP 0x02
#define TH_RUN 0x04
#define TH_UNINT 0x08
#define TH_TERMINATE 0x10
#define KERN_SUCCESS 0
static struct mock_map maps[2];
static struct mock_task task;
static struct mock_proc proc;
static uint64_t now,fail_at,exit_at,reuse_at,swap_at,change_census_at;
static unsigned reads,proc_refs,task_refs,thread_refs,map_refs;
static uint64_t nuwa_dsv_epoch;
static uint32_t nuwa_dsv_pid[4];
static uint64_t mach_absolute_time(void) { return now; }
static uint64_t nuwa_wc_millis(uint64_t a,uint64_t b) { return b<a?0:(b-a)/1000000; }
static proc_t proc_find(int pid) {
  if(!proc.live || pid!=proc.pid)return NULL;
  ++proc.refs; ++proc_refs; return &proc;
}
static void proc_rele(proc_t p) { assert(p->refs-- && proc_refs--); }
static const char *proc_best_name(proc_t p) { assert(p->refs); return p->p_name[0]?p->p_name:p->p_comm; }
static uint64_t proc_uniqueid(proc_t p) { assert(p->refs); return p->uid; }
static task_t proc_task(proc_t p) { assert(p->refs); return p->task; }
static void task_reference(task_t t) { ++t->refs; ++task_refs; }
static void task_deallocate(task_t t) { assert(t->refs-- && task_refs--); }
static uint64_t get_task_uniqueid(task_t t) { assert(t->refs && proc.refs); return t->proc_uid; }
uint64_t nuwa_wc_task_id(void *p) { task_t t=p; assert(t->refs); return t->task_uid; }
static int fill_taskthreadlist(task_t t,void *p,int cap,bool unique) {
  assert(t->refs && unique); unsigned n=t->n<(unsigned)cap?t->n:(unsigned)cap;
  for(unsigned i=0;i<n;++i)((uint64_t *)p)[i]=t->threads[i].tid;
  return (int)(n*sizeof(uint64_t));
}
static thread_t task_findtid(task_t t,uint64_t tid) {
  assert(t->refs);
  for(unsigned i=0;i<t->n;++i)if(t->threads[i].tid==tid) {
    ++t->threads[i].refs; ++thread_refs; return &t->threads[i];
  }
  return NULL;
}
static unsigned thread_get_tag(thread_t t) { assert(t->refs); return t->tag; }
static void thread_deallocate(thread_t t) { assert(t->refs-- && thread_refs--); }
static const arm_saved_state_t *get_user_regs(thread_t t) {
  assert(t->refs); return t->missing?NULL:&t->saved;
}
static int is_saved_state64(const arm_saved_state_t *s) { return s->is64; }
static const arm_saved_state64_t *const_saved_state64(const arm_saved_state_t *s) { return &s->s; }
#define PSR64_IS_USER64(cpsr) ((cpsr)==0)
static vm_map_t get_task_map_reference(task_t t) {
  assert(t->refs); if(!t->map)return NULL; ++t->map->refs; ++map_refs; return t->map;
}
static void vm_map_deallocate(vm_map_t m) { assert(m->refs-- && map_refs--); }
static uint64_t get_map_min(vm_map_t m) { assert(m->refs); return m->min; }
static uint64_t get_map_max(vm_map_t m) { assert(m->refs); return m->max; }
static int vm_map_read_user(vm_map_t m,uint64_t address,void *out,unsigned size) {
  assert(m->refs && task.refs && !proc_refs && !thread_refs);
  assert(!(address&7) && address>=m->min && address<m->max && size<=m->max-address);
  ++reads;
  if(address==exit_at)proc.live=0;
  if(address==reuse_at){ ++proc.uid; ++task.proc_uid; ++task.task_uid; }
  if(address==swap_at)task.map=&maps[1];
  if(address==change_census_at){ ++nuwa_dsv_epoch; ++nuwa_dsv_epoch; }
  if(address==fail_at)return 1;
  memcpy(out,m->data+address-m->min,size); return KERN_SUCCESS;
}
static int nuwa_sbu_map_read(void *m,uint64_t address,void *out,unsigned size) {
  return vm_map_read_user(m,address,out,size)!=KERN_SUCCESS;
}
"""

CASES = r"""
#include "NuwaMadfWorker.h"

static void census(uint32_t pid) {
  ++nuwa_dsv_epoch; nuwa_dsv_pid[3]=pid; ++nuwa_dsv_epoch;
}
static void reset(void) {
  assert(!proc_refs && !task_refs && !thread_refs && !map_refs);
  memset(maps,0,sizeof maps); memset(&task,0,sizeof task); memset(&proc,0,sizeof proc);
  memset(&nuwa_madf_public,0,sizeof nuwa_madf_public);
  memset(nuwa_dsv_pid,0,sizeof nuwa_dsv_pid);
  nuwa_dsv_epoch=nuwa_madf_last_start=0; nuwa_madf_attempted=0;
  maps[0].min=maps[1].min=0x1000; maps[0].max=maps[1].max=0x11000;
  task.proc_uid=1001; task.task_uid=101001; task.map=&maps[0]; task.n=1;
  task.threads[0].tid=10; task.threads[0].tag=THREAD_TAG_MAINTHREAD;
  task.threads[0].state=TH_RUN;
  task.threads[0].saved=(arm_saved_state_t){.is64=1,.s={.pc=0xabcdef,.lr=0x1234,.fp=0x1100}};
  task.threads[0].saved.s.sp=0x1000; task.threads[0].saved.s.x[0]=0x42;
  proc.pid=112; proc.uid=1001; proc.task=&task; proc.live=1;
  strcpy(proc.p_comm,"lsd"); strcpy(proc.p_name,"lsd");
  now=1000000000ull; reads=0; fail_at=exit_at=reuse_at=swap_at=change_census_at=0;
}
static void advance(unsigned ms) { now+=(uint64_t)ms*1000000ull; }
static void frame(uint64_t address,uint64_t prev,uint64_t lr) {
  uint64_t data[2]={prev,lr};
  assert(address>=maps[0].min && address+sizeof data<=maps[0].max);
  memcpy(maps[0].data+address-maps[0].min,data,sizeof data);
}
static void chain(unsigned n,unsigned more) {
  for(unsigned i=0;i<n;++i)
    frame(0x1100+16*i,(i+1<n || more)?0x1110+16*i:0,0x5000+4*i);
}
static void no_refs(void) { assert(!proc_refs && !task_refs && !thread_refs && !map_refs); }
static void test_lifecycle_and_rate(void) {
  char row[120];
  reset(); assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD ?"));
  census(0); assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD -"));
  nuwa_madf_worker();
  census(112); chain(3,0); nuwa_madf_worker();
  assert(reads==3 && nuwa_madf_public.status==NUWA_MADF_SAMPLE &&
         nuwa_madf_public.pc==0xabcdef && nuwa_madf_public.count==3);
  assert(nuwa_madf_row(row,79,0) && strstr(row,"LSD p112 t0/1 R pc=abcdef") &&
         strstr(row,"0:5000"));
  printf("LSD host example: %s\n",row);
  advance(1999); nuwa_madf_worker(); assert(reads==3);
  advance(1); task.threads[0].state=TH_WAIT;
  nuwa_madf_worker(); assert(reads==6);
  assert(nuwa_madf_row(row,79,0) && strstr(row,"LSD p112 t0/1 W pc=abcdef"));
  census(0); assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD -"));
  nuwa_madf_worker(); no_refs();
  reset(); census(112); chain(1,0); nuwa_madf_worker(); advance(1000);
  proc.pid=113; census(113);
  assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p113 ?"));
  nuwa_madf_worker(); assert(reads==1);
  advance(1000); nuwa_madf_worker(); assert(reads==2);
  assert(nuwa_madf_row(row,79,0) && strstr(row,"LSD p113 t0/1 R pc=abcdef"));
  no_refs();
  reset(); census(112); chain(1,0); nuwa_madf_worker();
  ++proc.uid; ++task.proc_uid; ++task.task_uid; census(112);
  assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  nuwa_madf_worker(); assert(reads==1);
  advance(2000); nuwa_madf_worker();
  assert(reads==2 && nuwa_madf_row(row,79,0) && strstr(row,"LSD p112 t0/1 R pc=abcdef"));
  no_refs();
  reset(); census(112); chain(1,0); change_census_at=0x1100; nuwa_madf_worker();
  assert(reads==1 && !nuwa_madf_public.seq &&
         nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  no_refs();
  reset(); census(112); chain(2,0); exit_at=0x1100; nuwa_madf_worker();
  assert(reads==2 && nuwa_madf_row(row,79,0) && !strcmp(row,"LSD -"));
  no_refs();
  reset(); census(112); chain(2,0); reuse_at=0x1100; nuwa_madf_worker();
  assert(reads==2 && nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  no_refs();
}
static void test_frames_and_identity(void) {
  char row[120];
  reset(); census(112); chain(16,1); nuwa_madf_worker();
  assert(reads==16 && nuwa_madf_public.count==16 && nuwa_madf_public.more);
  unsigned seen=0;
  for(unsigned t=0;t<16;++t) {
    assert(nuwa_madf_row(row,79,t*2) && strlen(row)<=79 && strstr(row,"pc=abcdef"));
    for(unsigned i=0;i<16;++i) {
      char text[12]; snprintf(text,sizeof text," %u:",i);
      if(strstr(row,text))seen|=1u<<i;
    }
  }
  assert(seen==0xffff);
  for(unsigned cols=6;cols<=119;++cols) {
    assert(nuwa_madf_row(row,cols,0) && strlen(row)<=cols);
  }
  reset(); census(112); chain(3,0); fail_at=0x1110; nuwa_madf_worker();
  assert(reads==2 && nuwa_madf_public.count==1 && nuwa_madf_public.error==EFAULT);
  assert(nuwa_madf_row(row,79,0) && strstr(row,"pc=abcdef err=") && strstr(row,"0:5000"));
  reset(); census(112); task.threads[0].saved.s.fp=0; nuwa_madf_worker();
  assert(!reads && nuwa_madf_public.error==EINVAL && nuwa_madf_row(row,79,0) &&
         strstr(row,"pc=abcdef err="));
  reset(); census(112); chain(1,0); strcpy(proc.p_name,"lsd-other");
  nuwa_madf_worker(); assert(!reads && nuwa_madf_row(row,79,0) &&
                              !strcmp(row,"LSD p112 ?"));
  reset(); census(112); chain(1,0); swap_at=0x1100; nuwa_madf_worker();
  assert(reads==1 && nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  reset(); census(112); task.n=2; task.threads[1]=task.threads[0];
  task.threads[1].tid=11; nuwa_madf_worker();
  assert(!reads && nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  reset(); census(112); chain(1,0); nuwa_madf_worker(); advance(7000);
  assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  no_refs();
}
static void test_state_precedence(void) {
  static const struct { int bits; char mode; } cases[] = {
    {0, '?'}, {TH_WAIT, 'W'}, {TH_SUSP | TH_WAIT, 'S'},
    {TH_UNINT | TH_WAIT, 'U'}, {TH_RUN | TH_WAIT, 'R'},
    {TH_TERMINATE | TH_RUN, 'H'},
  };
  char row[120], expected[32];
  for (unsigned i=0;i<sizeof cases/sizeof cases[0];++i) {
    reset(); census(112); chain(1,0); task.threads[0].state=cases[i].bits;
    nuwa_madf_worker();
    snprintf(expected,sizeof expected,"LSD p112 t0/1 %c pc=abcdef",cases[i].mode);
    assert(nuwa_madf_row(row,79,0) && strstr(row,expected));
    no_refs();
  }
  reset(); census(112);
  assert(nuwa_madf_row(row,79,0) && !strcmp(row,"LSD p112 ?"));
  no_refs();
}
int main(void) {
  test_lifecycle_and_rate(); test_frames_and_identity(); test_state_precedence();
  puts("LSD: dynamic identity, state, absence, 2s rate, 16 reads, partial/error and widths self-checked");
  return 0;
}
"""


def main():
    adapter = (ROOT / "package/nuwa-waitchain/NuwaWaitchain.c").read_text()
    start = adapter.index("void\nnuwa_wc_user_registers(")
    end = adapter.index("\n}\n", start) + 3
    registers = adapter[start:end]
    assert "get_user_regs" in registers and "simple_lock" not in registers
    start = adapter.index("char\nnuwa_wc_approx_mode(")
    end = adapter.index("\n}\n", start) + 3
    state = adapter[start:end]
    assert "__atomic_load_n(&thread->state" in state and "simple_lock" not in state
    worker = (ROOT / "package/nuwa-waitchain/NuwaMadfWorker.h").read_text()
    assert "nuwa_wc_user_registers(thread, &regs)" in worker
    assert "nuwa_wc_approx_mode(thread)" in worker
    assert "nuwa_wc_thread_sample(thread" not in worker
    with tempfile.TemporaryDirectory(prefix="nuwa-madf-") as directory:
        source, binary = Path(directory) / "madf.c", Path(directory) / "madf"
        source.write_text(PRELUDE + registers + state + CASES)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-function", "-I",
                        str(ROOT / "package/nuwa-waitchain"), str(source), "-o", str(binary)],
                       check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
