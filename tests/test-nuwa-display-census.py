#!/usr/bin/env python3
"""Exercise the actual two-second display-process census with host fixtures."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
C = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define NUWA_SB_THREADS 0
#define NUWA_WAITCHAIN 0
#define PROC_RETURNED 0
#define PROC_RETURNED_DONE 1
#define PROC_ALLPROCLIST 1
#define PROC_NOWAITTRANS 2
typedef struct { char p_comm[17]; int p_pid, p_stat; } *proc_t;
static struct { char p_comm[17]; int p_pid, p_stat; } processes[5];
static unsigned nprocesses;
static uint64_t nuwa_sb_public;
static void proc_iterate(unsigned flags, int (*cb)(proc_t, void *), void *arg,
                         void *filter, void *filterarg) {
  assert(flags==3 && !filter && !filterarg);
  for (unsigned i=0;i<nprocesses;++i)
    if (cb((proc_t)&processes[i],arg)==PROC_RETURNED_DONE) break;
}
"""
CASES = r"""
static void set(unsigned i,const char *name,int pid) {
  snprintf(processes[i].p_comm,sizeof(processes[i].p_comm),"%s",name);
  processes[i].p_pid=pid; processes[i].p_stat=2;
}
int main(void) {
  char row[120];
  assert(!nuwa_dsv_row(row,sizeof(row)));
  set(0,"backboardd",71); set(1,"SpringBoard",26);
  set(2,"containermanagerd",61); set(3,"lsd",112); set(4,"mobileactivationd",113);
  nprocesses=5; nuwa_sb_sample(1);
  assert(nuwa_dsv_row(row,sizeof(row)));
  assert(!strcmp(row,"DSV bbd=71 sb=26 mcm=61 lsd=112"));
  nprocesses=2; nuwa_sb_sample(1);
  assert(nuwa_dsv_row(row,sizeof(row)));
  assert(!strcmp(row,"DSV bbd=71 sb=26 mcm=- lsd=-"));
  nprocesses=0; nuwa_sb_sample(1);
  assert(nuwa_dsv_row(row,sizeof(row)));
  assert(!strcmp(row,"DSV bbd=- sb=- mcm=- lsd=-"));
  ++nuwa_dsv_epoch;
  assert(!nuwa_dsv_row(row,sizeof(row)));
  return 0;
}
"""

source = (ROOT / "package/nuwa-systemos/nuwa_systemos.c").read_text()
walk = source[source.index("struct nuwa_sb_local {"):source.index("void\nnuwa_pid1_sample(void)")]
with tempfile.TemporaryDirectory(prefix="nuwa-display-census-") as tmp:
    c, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
    c.write_text(C + walk + CASES)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                    "-Werror", str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("display census: all present, partial/absent, truncated daemon names, interrupted publication")
