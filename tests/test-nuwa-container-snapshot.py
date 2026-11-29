#!/usr/bin/env python3
"""Run the actual container snapshot and SB/MCM code against host fixtures."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

MCM_PRELUDE = r"""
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
typedef struct proc { char p_comm[17]; int p_pid; int p_stat; } *proc_t;
static volatile uint64_t nuwa_sb_public;
volatile uint32_t nuwa_container_ready __attribute__((weak));
static struct proc processes[4];
static unsigned count, calls, walks;
static void proc_iterate(unsigned flags, int (*cb)(proc_t,void *),
                         void *arg, void *filter, void *filterarg) {
  assert(flags == (PROC_ALLPROCLIST | PROC_NOWAITTRANS));
  assert(!filter && !filterarg);
  ++walks;
  for(unsigned i=0;i<count;++i) {
    ++calls;
    if(cb(&processes[i],arg)==PROC_RETURNED_DONE) break;
  }
}
"""

MCM_TEST = r"""
static void clear(void) {
  memset(processes,0,sizeof(processes)); count=calls=walks=0;
  nuwa_sb_public=0; nuwa_container_ready=0;
  nuwa_mcm_public=0;
}
static void add(const char *name,int pid,int state) {
  assert(count<4); snprintf(processes[count].p_comm,17,"%s",name);
  processes[count].p_pid=pid; processes[count].p_stat=state; ++count;
}
static void expect(const char *text) {
  char row[120]; assert(nuwa_mcm_row(row,sizeof(row)));
  if(strcmp(row,text)) { fprintf(stderr,"MCM got %s want %s\n",row,text); assert(0); }
}
int main(void) {
  char row[120];
  clear(); add("SpringBoard",25,2); add("containermanagerd",44,2);
  assert(!nuwa_mcm_row(row,sizeof(row)));
  nuwa_sb_sample(1); assert(walks==1 && calls==2); expect("MCM 44:RUN");
  assert(((nuwa_sb_public>>32)&0x3fffffff)==25);
  processes[1].p_pid=99; calls=0; nuwa_sb_sample(1);
  assert(walks==2 && calls==2); expect("MCM 99:RUN");
  processes[1].p_comm[0]=0; calls=0; nuwa_sb_sample(1);
  assert(walks==3 && calls==2); expect("MCM NONE");

  clear(); add("containermanager",51,3); add("SpringBoard",25,2);
  nuwa_container_ready=1; nuwa_sb_sample(1);
  assert(calls==2); expect("MCM 51:SLP");
  clear(); add("SpringBoard",25,2); add("unrelated",50,2);
  nuwa_container_ready=1; nuwa_sb_sample(1);
  assert(calls==2); expect("MCM NONE");
  clear(); add("containermanager",44,2); nuwa_container_ready=1;
  nuwa_sb_sample(1); expect("MCM 44:RUN"); assert(!(nuwa_sb_public>>63));
  puts("MCM actual SB walk: latest RUN/NONE, either order, no mount gate self-checked");
}
"""


def compile_run(code, name, directory):
    source = directory / (name + ".c")
    binary = directory / name
    source.write_text(code)
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                    "-Wextra", "-Werror", str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


def main():
    header = (ROOT / "package/nuwa-data/NuwaContainerSnapshot.h").read_text()
    for forbidden in ("vnode_open(", "VNOP_OPEN(", "vnode_setattr(", "VNOP_WRITE("):
        assert forbidden not in header, forbidden
    inventory = (ROOT / "docs/nuwa-systemgroup-seed-20261122.md").read_text()
    inventory = inventory.split("<<'GROUPS'\n", 1)[1].split("\nGROUPS\n", 1)[0]
    prefix = "systemgroup.com.apple."
    original = [line.removeprefix(prefix) for line in inventory.splitlines()]
    assert len(original) == len(set(original)) == 34
    table = header.split("nuwa_sg_suffix[NUWA_SG_COUNT] = {", 1)[1].split("};", 1)[0]
    assert re.findall(r'"([^"]+)"', table) == original
    document = (ROOT / "docs/nuwa-container-snapshot-20261129.md").read_text()
    for i, suffix in enumerate(original):
        assert f"| {i} | {'0123456789abcdefghijklmnopqrstuvwx'[i]} | {suffix} |" in document
    source = (ROOT / "package/nuwa-systemos/nuwa_systemos.c").read_text()
    begin = source.index("struct nuwa_sb_local {")
    end = source.index("void\nnuwa_pid1_sample(void)", begin)
    with tempfile.TemporaryDirectory(prefix="nuwa-container-snapshot-") as tmp:
        directory = Path(tmp)
        for bits in (32, 64):
            executable = directory / f"vfs-fixture-{bits}"
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", f"-DNUWA_FIXTURE_DIRENT64={int(bits == 64)}",
                            str(ROOT / "tests/NuwaContainerSnapshotFixture.c"),
                            "-o", str(executable)], check=True)
            result = subprocess.run([str(executable)], text=True, stdout=subprocess.PIPE, check=True)
            print(f"dirent{bits}: {result.stdout.splitlines()[-1]}")
        compile_run(MCM_PRELUDE + source[begin:end] + MCM_TEST, "mcm-fixture", directory)


if __name__ == "__main__":
    main()
