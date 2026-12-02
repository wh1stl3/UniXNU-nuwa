#!/usr/bin/env python3
"""Exercise the real PIX writer gate with two host writers and one reader."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
C = r"""
#define _XOPEN_SOURCE 700
#include "NuwaPixelSig.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

enum { ITERATIONS = 12000 };
static struct nuwa_pix_state state;
static pthread_barrier_t start;
static unsigned blank_done, surface_done, reads;
static const uint8_t pixel[4] = {0x56,0x34,0x12,0xff};

static void *blank_writer(void *unused) {
  (void)unused;
  pthread_barrier_wait(&start);
  for (uint32_t i=1;i<=ITERATIONS;++i) {
    struct nuwa_pix_signature before = {i,i^0x12345678u,i+7,1};
    struct nuwa_pix_signature after = {~i,i^0x87654321u,i+9,1};
    nuwa_pix_blank(&state,i,&before,&after);
  }
  __atomic_store_n(&blank_done,1,__ATOMIC_RELEASE);
  return NULL;
}

static void *surface_writer(void *unused) {
  (void)unused;
  pthread_barrier_wait(&start);
  for (unsigned i=0;i<ITERATIONS;++i)
    nuwa_pix_surface(&state,pixel,sizeof(pixel),1,1,4,0x42475241,0,i+1);
  __atomic_store_n(&surface_done,1,__ATOMIC_RELEASE);
  return NULL;
}

static void *reader(void *unused) {
  (void)unused;
  pthread_barrier_wait(&start);
  do {
    struct nuwa_pix p;
    struct nuwa_pix_blank_event e;
    uint32_t total;
    if (nuwa_pix_read(&state,&p) && p.so) {
      assert(p.valid && p.w==1 && p.h==1 && p.st==4 && p.fmt==0x42475241);
      assert(p.nz==1 && p.uc==1);
    }
    if (nuwa_pix_blank_read(&state,0,&e,&total)) {
      assert(total && e.ordinal==total && e.before.valid && e.after.valid);
      uint32_t id=(uint32_t)e.ticks;
      assert(id && e.before.crc==id && e.after.crc==~id);
      assert(e.before.nz==(id^0x12345678u) && e.after.nz==(id^0x87654321u));
      assert(e.before.uc==id+7 && e.after.uc==id+9);
    }
    ++reads;
  } while (!__atomic_load_n(&blank_done,__ATOMIC_ACQUIRE) ||
           !__atomic_load_n(&surface_done,__ATOMIC_ACQUIRE));
  return NULL;
}

static void deterministic(void) {
  struct nuwa_pix_state s={0};
  struct nuwa_pix p;
  struct nuwa_pix_blank_event e;
  struct nuwa_pix_signature before={1,1,1,1}, after={2,0,1,1};
  uint32_t total, real_frame=0xff123456;
  unsigned inexact;
  assert(nuwa_pix_try_acquire(&s));
  /* The mock real fill proceeds regardless of the diagnostic writer gate. */
  real_frame=0xff000000;
  nuwa_pix_blank(&s,1,&before,&after);
  nuwa_pix_surface(&s,pixel,sizeof(pixel),1,1,4,0x42475241,0,1);
  assert(real_frame==0xff000000 && s.last.bk==0 && s.last.so==0);
  assert(nuwa_pix_dropped(&s,&inexact)==2 && !inexact);
  nuwa_pix_release(&s);
  nuwa_pix_surface(&s,pixel,sizeof(pixel),1,1,4,0x42475241,0,2);
  nuwa_pix_blank(&s,3,&before,&after);
  assert(nuwa_pix_read(&s,&p) && p.so==1 && p.bk==1);
  assert(nuwa_pix_blank_read(&s,0,&e,&total) && total==1 && !e.so_changed);
  nuwa_pix_surface(&s,pixel,sizeof(pixel),1,1,4,0x42475241,0,4);
  nuwa_pix_blank(&s,5,&before,&after);
  assert(nuwa_pix_blank_read(&s,0,&e,&total) && total==2 && e.so==2 && e.so_changed);
  nuwa_pix_blank(&s,6,&before,&after);
  assert(nuwa_pix_blank_read(&s,0,&e,&total) && total==3 && !e.so_changed);
  ++s.epoch; /* A reader cannot accept the interrupted publication. */
  assert(!nuwa_pix_read(&s,&p) && !nuwa_pix_blank_read(&s,0,&e,&total));
  ++s.epoch;
  assert(nuwa_pix_try_acquire(&s));
  __atomic_store_n(&s.dropped,UINT32_MAX,__ATOMIC_RELAXED);
  nuwa_pix_blank(&s,7,&before,&after);
  assert(nuwa_pix_dropped(&s,&inexact)==UINT32_MAX && inexact);
  nuwa_pix_release(&s);
}

int main(void) {
  deterministic();
  pthread_t a,b,c;
  assert(!pthread_barrier_init(&start,NULL,3));
  assert(!pthread_create(&a,NULL,blank_writer,NULL));
  assert(!pthread_create(&b,NULL,surface_writer,NULL));
  assert(!pthread_create(&c,NULL,reader,NULL));
  assert(!pthread_join(a,NULL) && !pthread_join(b,NULL) && !pthread_join(c,NULL));
  assert(!pthread_barrier_destroy(&start));
  struct nuwa_pix p;
  unsigned inexact;
  assert(nuwa_pix_read(&state,&p));
  uint32_t dropped=nuwa_pix_dropped(&state,&inexact);
  uint64_t accepted=(uint64_t)p.bk+p.so;
  assert(reads && accepted+dropped<=2u*ITERATIONS);
  if (!inexact) assert(accepted+dropped==2u*ITERATIONS);
  printf("accepted=%llu dropped=%u%s attempts=%u reader=%u\n",
         (unsigned long long)accepted,dropped,inexact?"+":"",2u*ITERATIONS,reads);
  return 0;
}
"""

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="nuwa-pixsig-concurrency-") as tmp:
    source, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
    source.write_text(C)
    # Clang 14 ASan PIE intermittently faults before "Init done" on this WSL host.
    flags = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
              "-fno-pie", "-no-pie"] if args.sanitize else ["-O2"])
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-pthread", *flags, "-I", str(ROOT / "package"), str(source), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print("PIX gate: forced drops, lower-bound marker, two writers + reader; self-checked")
