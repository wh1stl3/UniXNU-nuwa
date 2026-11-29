#!/usr/bin/env python3
"""Exercise the real SBU worker and bounded walker with a mocked XNU map."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
C = r"""
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* Host equivalents of xnu-8796 kdp/kdp_dyld.h and mach-o/loader.h. */
#define MH_MAGIC_64 0xfeedfacf
#define MH_EXECUTE 2
#define CPU_TYPE_ARM64 0x0100000c
#define LC_SEGMENT_64 0x19
#define LC_UUID 0x1b
struct user64_dyld_all_image_infos {
  uint32_t version,infoArrayCount; uint64_t infoArray,notification;
};
struct user64_dyld_image_info {
  uint64_t imageLoadAddress,imageFilePath,imageFileModDate;
};
struct mach_header_64 {
  uint32_t magic; int32_t cputype,cpusubtype; uint32_t filetype,ncmds,sizeofcmds,flags,reserved;
};
struct load_command { uint32_t cmd,cmdsize; };
struct segment_command_64 {
  uint32_t cmd,cmdsize; char segname[16]; uint64_t vmaddr,vmsize,fileoff,filesize;
  int32_t maxprot,initprot; uint32_t nsects,flags;
};
struct uuid_command { uint32_t cmd,cmdsize; unsigned char uuid[16]; };

typedef struct mock_map *vm_map_t;
typedef struct mock_task *task_t;
typedef struct mock_thread *thread_t;
typedef struct mock_proc *proc_t;
typedef int kern_return_t;
typedef unsigned mach_msg_type_number_t;
typedef void *task_info_t;
typedef struct {
  uint64_t all_image_info_addr,all_image_info_size;
  int all_image_info_format;
} task_dyld_info_data_t;
#define TASK_DYLD_INFO 17
#define TASK_DYLD_INFO_COUNT 6
#define TASK_DYLD_ALL_IMAGE_INFO_64 1
#define KERN_SUCCESS 0
#define TASK_NULL NULL
#define THREAD_NULL NULL
#define PROC_NULL NULL
#define VM_MAP_NULL NULL
#define THREAD_TAG_MAINTHREAD 1

struct mock_map { uint64_t min,max; unsigned refs; unsigned char bytes[0x10000]; };
struct mock_thread { unsigned tag,refs; uint64_t tid; };
struct mock_task { uint64_t uid,task_id; unsigned refs; vm_map_t map; struct mock_thread thread; };
struct mock_proc { char p_comm[17]; uint64_t uid; task_t task; unsigned refs,live; };
static struct mock_map maps[2];
static struct mock_task task;
static struct mock_proc proc;
static uint64_t now,fail_at,swap_map_at;
static unsigned reads,dyld_calls,task_refs,proc_refs,thread_refs,map_refs;
static uint64_t image_info_addr;
static unsigned char proc_uuid[16];
static struct {
  uint64_t seq,stamp,main_valid,main_pid,main_uid,main_tid,main_fp;
} nuwa_sbt_public;
static uint64_t mach_absolute_time(void) { return now; }
static uint64_t nuwa_wc_millis(uint64_t a,uint64_t b) { return b<a?0:(b-a)/1000000; }
static proc_t proc_find(int pid) {
  if(pid!=26 || !proc.live)return NULL;
  ++proc.refs; ++proc_refs; return &proc;
}
static void proc_rele(proc_t p) { assert(p->refs-- && proc_refs--); }
static task_t proc_task(proc_t p) { assert(p->refs); return p->task; }
static uint64_t proc_uniqueid(proc_t p) { assert(p->refs); return p->uid; }
static void task_reference(task_t t) { ++t->refs; ++task_refs; }
static void task_deallocate(task_t t) { assert(t->refs-- && task_refs--); }
static uint64_t get_task_uniqueid(task_t t) {
  assert(t->refs && proc.refs); return t->uid;
}
static uint64_t nuwa_wc_task_id(void *p) { task_t t=p; assert(t->refs); return t->task_id; }
static void proc_getexecutableuuid(proc_t p,unsigned char *out,unsigned long n) {
  assert(p->refs && n==16); memcpy(out,proc_uuid,16);
}
static thread_t task_findtid(task_t t,uint64_t tid) {
  assert(t->refs);
  if(tid!=t->thread.tid)return NULL;
  ++thread_refs; ++t->thread.refs; return &t->thread;
}
static unsigned thread_get_tag(thread_t t) { assert(t->refs); return t->tag; }
static void thread_deallocate(thread_t t) { assert(t->refs-- && thread_refs--); }
static vm_map_t get_task_map_reference(task_t t) {
  assert(t->refs);
  if(!t->map)return NULL;
  ++t->map->refs; ++map_refs; return t->map;
}
static void vm_map_deallocate(vm_map_t m) { assert(m->refs-- && map_refs--); }
static uint64_t get_map_min(vm_map_t m) { assert(m->refs); return m->min; }
static uint64_t get_map_max(vm_map_t m) { assert(m->refs); return m->max; }
static kern_return_t task_info(task_t t,unsigned flavor,task_info_t output,
                               mach_msg_type_number_t *count) {
  assert(t->refs && flavor==TASK_DYLD_INFO && *count==TASK_DYLD_INFO_COUNT);
  ++dyld_calls;
  task_dyld_info_data_t *d=output;
  d->all_image_info_addr=image_info_addr;
  d->all_image_info_size=sizeof(struct user64_dyld_all_image_infos);
  d->all_image_info_format=TASK_DYLD_ALL_IMAGE_INFO_64;
  return KERN_SUCCESS;
}
static kern_return_t vm_map_read_user(vm_map_t map,uint64_t address,void *out,unsigned size) {
  assert(map->refs && task.refs && !proc_refs && !thread_refs);
  assert(!(address&7) && address>=map->min && address<map->max && size<=map->max-address);
  ++reads;
  if(address==swap_map_at) task.map=&maps[1];
  if(address==fail_at)return 1;
  memcpy(out,map->bytes+address-map->min,size);
  return KERN_SUCCESS;
}

#include "NuwaSbuWorker.h"

static void put(uint64_t address,const void *p,size_t n) {
  assert(address>=maps[0].min && address+n<=maps[0].max);
  memcpy(maps[0].bytes+address-maps[0].min,p,n);
}
static void frame(uint64_t address,uint64_t prev,uint64_t lr) {
  uint64_t values[2]={prev,lr}; put(address,values,sizeof(values));
}
static void reset(void) {
  assert(!task_refs && !proc_refs && !thread_refs && !map_refs);
  memset(maps,0,sizeof maps); memset(&task,0,sizeof task); memset(&proc,0,sizeof proc);
  memset(&nuwa_sbt_public,0,sizeof nuwa_sbt_public);
  memset(&nuwa_sbu_public,0,sizeof nuwa_sbu_public);
  nuwa_sbu_attempted=0; nuwa_sbu_last_end=nuwa_sbu_last_uid=nuwa_sbu_last_tid=0;
  maps[0].min=maps[1].min=0x1000; maps[0].max=maps[1].max=0x11000;
  task.uid=1001; task.task_id=101001; task.map=&maps[0];
  task.thread.tid=10; task.thread.tag=THREAD_TAG_MAINTHREAD;
  proc.task=&task; proc.uid=1001; proc.live=1; strcpy(proc.p_comm,"SpringBoard");
  now=1000000000ull; reads=dyld_calls=0; fail_at=swap_map_at=image_info_addr=0;
  memset(proc_uuid,0,sizeof proc_uuid);
  nuwa_sbt_public.seq=2; nuwa_sbt_public.stamp=now; nuwa_sbt_public.main_valid=1;
  nuwa_sbt_public.main_pid=26; nuwa_sbt_public.main_uid=101001;
  nuwa_sbt_public.main_tid=10; nuwa_sbt_public.main_fp=0x1100;
}
static void advance(unsigned seconds) {
  now+=(uint64_t)seconds*1000000000ull;
  nuwa_sbt_public.stamp=now;
}
static void make_image(void) {
  struct user64_dyld_all_image_infos info={.version=15,.infoArrayCount=1,.infoArray=0x2100};
  struct user64_dyld_image_info image={.imageLoadAddress=0x5000};
  struct mach_header_64 h={.magic=MH_MAGIC_64,.cputype=CPU_TYPE_ARM64,
    .filetype=MH_EXECUTE,.ncmds=2,
    .sizeofcmds=sizeof(struct segment_command_64)+sizeof(struct uuid_command)};
  struct segment_command_64 s={.cmd=LC_SEGMENT_64,.cmdsize=sizeof s,.segname="__TEXT",
    .vmaddr=0x4000,.vmsize=0x1000,.filesize=0x800};
  struct uuid_command u={.cmd=LC_UUID,.cmdsize=sizeof u};
  for(unsigned i=0;i<16;++i)proc_uuid[i]=u.uuid[i]=(unsigned char)(i+1);
  put(0x2000,&info,sizeof info); put(0x2100,&image,sizeof image);
  put(0x5000,&h,sizeof h); put(0x5020,&s,sizeof s); put(0x5020+sizeof s,&u,sizeof u);
  image_info_addr=0x2000;
}
static void make_chain(unsigned n) {
  for(unsigned i=0;i<n;++i)
    frame(0x1100+16*i,i+1<n?0x1110+16*i:0,0x5100+i*4);
}
static void expect_no_refs(void) {
  assert(!task_refs && !proc_refs && !thread_refs && !map_refs);
}
static void test_normal(void) {
  char rows[2][120]={{0}};
  reset(); make_chain(3); make_image(); nuwa_sbu_worker();
  assert(reads==7 && nuwa_sbu_public.count==3 && !nuwa_sbu_public.error &&
         nuwa_sbu_public.main_mask==7 && nuwa_sbu_public.pc[0]==0x100);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && strstr(rows[0],"n=3 chain=3 img=main") &&
         strstr(rows[0],"0:+100") && strstr(rows[0],"1:+104"));
  assert(nuwa_sbu_rows(rows,2,79,2)==1 && strstr(rows[0],"2:+108"));
  assert(nuwa_sbu_rows(rows,2,20,0)==1 && !strcmp(rows[0],"SBU trunc"));
  advance(14); nuwa_sbu_worker(); assert(reads==7);
  advance(1); nuwa_sbu_worker(); assert(reads==14);
  expect_no_refs();
}
static void test_twelve(void) {
  char rows[2][120]; unsigned seen=0;
  reset(); make_chain(12); make_image(); nuwa_sbu_worker();
  assert(reads==16 && nuwa_sbu_public.count==12 && nuwa_sbu_public.main_mask==0xfff);
  for(unsigned t=0;t<3;++t) {
    assert(nuwa_sbu_rows(rows,2,79,t*2)==2);
    for(unsigned row=0;row<2;++row) {
      assert(strlen(rows[row])<=79);
      for(unsigned i=0;i<12;++i) {
        char part[12]; snprintf(part,sizeof part," %u:+",i);
        if(strstr(rows[row],part)) seen|=1u<<i;
      }
    }
  }
  assert(seen==0xfff);
  assert(nuwa_sbu_rows(rows,1,79,0)==1 && strstr(rows[0],"SBU0"));
  assert(!nuwa_sbu_rows(rows,0,79,0) && !nuwa_sbu_rows(rows,2,8,0));
  expect_no_refs();
}
static void test_failures(void) {
  char rows[2][120];
  reset(); nuwa_sbt_public.main_fp=0; nuwa_sbu_worker();
  assert(!reads && nuwa_sbu_public.count==0 && nuwa_sbu_public.error==EINVAL);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && strstr(rows[0],"n=0 err=") &&
         strstr(rows[0],"img=? chain=0"));
  reset(); nuwa_sbt_public.main_fp=0x1101; nuwa_sbu_worker();
  assert(!reads && nuwa_sbu_public.error==EINVAL);
  reset(); nuwa_sbt_public.main_fp=0x10ff8; nuwa_sbu_worker();
  assert(!reads && nuwa_sbu_public.error==EFAULT);
  reset(); make_chain(3); fail_at=0x1110; nuwa_sbu_worker();
  assert(reads==2 && nuwa_sbu_public.count==1 && nuwa_sbu_public.error==EFAULT);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && strstr(rows[0],"chain=1 img=? err="));
  reset(); make_chain(3); make_image(); fail_at=0x1110; nuwa_sbu_worker();
  assert(reads==2 && nuwa_sbu_public.count==1 && nuwa_sbu_public.error==EFAULT);
  reset(); fail_at=0x1100; nuwa_sbu_worker();
  assert(reads==1 && !nuwa_sbu_public.count && nuwa_sbu_public.error==EFAULT);
  reset(); frame(0x1100,0x1100,0x1234); nuwa_sbu_worker();
  assert(reads==1 && nuwa_sbu_public.count==1 && nuwa_sbu_public.error==ELOOP);
  reset(); make_chain(12); frame(0x11b0,0x11c0,0x1234); nuwa_sbu_worker();
  assert(reads==12 && nuwa_sbu_public.count==12 && nuwa_sbu_public.more);
  assert(nuwa_sbu_rows(rows,2,79,0)==2 && strstr(rows[0],"chain=12+"));
  reset(); make_chain(1); swap_map_at=0x1100; nuwa_sbu_worker();
  assert(reads==1 && !nuwa_sbu_public.count && nuwa_sbu_public.error==EAGAIN);
  expect_no_refs();
}
static void test_identity_and_image(void) {
  char rows[2][120];
  reset(); make_chain(3); nuwa_sbu_worker();
  assert(nuwa_sbu_public.count==3 && !nuwa_sbu_public.main_mask);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && strstr(rows[0],"img=?") &&
         strstr(rows[0],"0:5100"));
  reset(); make_chain(3); make_image(); frame(0x1110,0x1120,0x9000);
  nuwa_sbu_worker();
  assert(nuwa_sbu_public.main_mask==5 && nuwa_sbu_public.pc[1]==0x9000);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && strstr(rows[0],"img=mix") &&
         strstr(rows[0],"0:+100") && strstr(rows[0],"1:9000"));
  reset(); make_chain(1); make_image(); proc_uuid[0]^=0xff; nuwa_sbu_worker();
  assert(reads==5 && !nuwa_sbu_public.main_mask && nuwa_sbu_public.pc[0]==0x5100);
  reset(); make_chain(1); make_image(); fail_at=0x2100; nuwa_sbu_worker();
  assert(reads==3 && nuwa_sbu_public.count==1 && !nuwa_sbu_public.error &&
         !nuwa_sbu_public.main_mask);
  reset(); make_chain(1); task.task_id++; nuwa_sbu_worker();
  assert(!reads && nuwa_sbu_public.error==ESRCH);
  reset(); make_chain(1); nuwa_sbu_worker(); nuwa_sbt_public.main_uid++;
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && !strcmp(rows[0],"SBU stale"));
  reset(); make_chain(1); nuwa_sbu_worker(); advance(31);
  assert(nuwa_sbu_rows(rows,2,79,0)==1 && !strcmp(rows[0],"SBU stale"));
  expect_no_refs();
}
int main(void) {
  test_normal(); test_twelve(); test_failures(); test_identity_and_image();
  puts("SBU: bounds, partial chain, cadence, identity, image and pagination self-checked");
  return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="nuwa-sbu-") as directory:
        source, binary = Path(directory) / "sbu.c", Path(directory) / "sbu"
        source.write_text(C)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                        "-Wextra", "-Werror", "-I", str(ROOT / "package/nuwa-waitchain"),
                        str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
