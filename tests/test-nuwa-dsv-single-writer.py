#!/usr/bin/env python3
"""Force the actual DSV entry paths to interleave in a host-only fixture."""
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


PRELUDE = r"""
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NUWA_SB_THREADS 0
#define NUWA_WAITCHAIN 0
#define PROC_RETURNED 0
#define PROC_RETURNED_DONE 1
#define PROC_ALLPROCLIST 1
#define PROC_NOWAITTRANS 2
#define PROC_NULL NULL
#define SIDL 1
#define SZOMB 5
typedef struct proc { char p_comm[17]; int p_pid, p_stat; } *proc_t;
static struct proc pid_one = { "launchd", 1, 2 };
static proc_t initproc = &pid_one;
static int nprocs = 4;
static char nuwa_pid1_row[224];
static const char nuwa_pid1_stat_names[] = "?IDL RUN SLP STP ZMB";
static volatile uint32_t nuwa_pid1_present, nuwa_pid1_state;
static volatile uint64_t nuwa_sb_public;

enum { MONITOR = 1, INIT = 2, READER = 3 };
enum { NO_PAUSE, INIT_COLLECT, MONITOR_COLLECT, MONITOR_MID };
static _Thread_local int role;
static unsigned init_base, monitor_base, pause_at, paused, released;
static unsigned fields[4], walks[4], keybagd[4], draws;
static uint64_t last_even;
static unsigned publications, accepted;
static int stop_reader;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;

extern volatile uint64_t nuwa_dsv_epoch;
static uint32_t nuwa_dsv_pid[4];
static void nuwa_pid1_sample_internal(unsigned);
void nuwa_pid1_sample(void);

static void pause_here(void) {
  assert(!pthread_mutex_lock(&gate));
  paused = 1;
  assert(!pthread_cond_broadcast(&changed));
  while (!released) assert(!pthread_cond_wait(&changed, &gate));
  assert(!pthread_mutex_unlock(&gate));
}
static void wait_paused(void) {
  assert(!pthread_mutex_lock(&gate));
  while (!paused) assert(!pthread_cond_wait(&changed, &gate));
  assert(!pthread_mutex_unlock(&gate));
}
static void resume(void) {
  assert(!pthread_mutex_lock(&gate));
  released = 1;
  assert(!pthread_cond_broadcast(&changed));
  assert(!pthread_mutex_unlock(&gate));
}
static void arm(unsigned which) {
  assert(!pthread_mutex_lock(&gate));
  pause_at = which; paused = released = 0;
  assert(!pthread_mutex_unlock(&gate));
}

/* Host-only hook after each real atomic store. Production uses the original
 * builtin; this exposes the middle of its publication deterministically. */
static void after_store(const volatile void *, uint64_t);
#define __atomic_store_n(pointer, value, order) \
  __extension__ ({ __auto_type loc_ = (pointer); __auto_type val_ = (value); \
    __atomic_store_n(loc_, val_, (order)); after_store(loc_, (uint64_t)val_); })

static proc_t proc_find(int pid) { assert(pid == 1); return &pid_one; }
static void proc_rele(proc_t p) { assert(p == &pid_one); }
static void nuwa_systemos_fields1(char *row, size_t size) {
  ++fields[role]; snprintf(row, size, "SYSOS");
}
static void nuwa_keybagd_sample(void) { ++keybagd[role]; }
void boot_progress_sync_draw(void) __attribute__((weak));
void boot_progress_sync_draw(void) { ++draws; }

static void proc_iterate(unsigned flags, int (*cb)(proc_t, void *), void *arg,
                         void *filter, void *filterarg) {
  assert(flags == 3 && !filter && !filterarg && (role == MONITOR || role == INIT));
  unsigned base = role == MONITOR ? monitor_base : init_base;
  struct proc p[] = {
    { "backboardd", (int)base, 2 }, { "SpringBoard", (int)base + 1, 2 },
    { "containermanager", (int)base + 2, 2 }, { "lsd", (int)base + 3, 2 },
    { "mobileactivation", (int)base + 4, 2 }
  };
  ++walks[role];
  for (unsigned i = 0; i < 5; ++i) {
    int result = cb(&p[i], arg);
    assert(result == (i == 4 ? PROC_RETURNED_DONE : PROC_RETURNED));
  }
  if ((role == INIT && pause_at == INIT_COLLECT) ||
      (role == MONITOR && pause_at == MONITOR_COLLECT)) pause_here();
}
"""

CASES = r"""
static void after_store(const volatile void *location, uint64_t value) {
  int epoch = location == (const volatile void *)&nuwa_dsv_epoch;
  int pid = 0;
  for (unsigned i = 0; i < 4; ++i)
    if (location == (const volatile void *)&nuwa_dsv_pid[i]) pid = 1;
  if (!epoch && !pid) return;
  assert(role == MONITOR); /* initproc never stores any DSV word */
  if (epoch) {
    if (value & 1) {
      assert(value == last_even + 1);
    } else {
      assert(value == last_even + 2); /* no repeated published generation */
      last_even = value;
      ++publications;
    }
  }
  if (location == (const volatile void *)&nuwa_dsv_pid[1] &&
      pause_at == MONITOR_MID) pause_here();
}

static void expect_row(unsigned base) {
  char row[120], expected[120];
  snprintf(expected, sizeof expected, "DSV bbd=%u sb=%u mcm=%u lsd=%u",
           base, base + 1, base + 2, base + 3);
  assert(nuwa_dsv_row(row, sizeof row));
  if (strcmp(row, expected)) fprintf(stderr, "got %s, expected %s\n", row, expected);
  assert(!strcmp(row, expected));
}
static void *init_entry(void *unused) {
  (void)unused; role = INIT; nuwa_systemos_flush(); return NULL;
}
static void *monitor_entry(void *unused) {
  (void)unused; role = MONITOR; boot_process_capture(); return NULL;
}
static void *reader_entry(void *unused) {
  (void)unused; role = READER;
  do {
    char row[120];
    if (nuwa_dsv_row(row, sizeof row)) {
      unsigned a, b, c, d;
      assert(sscanf(row, "DSV bbd=%u sb=%u mcm=%u lsd=%u", &a, &b, &c, &d) == 4);
      assert(b == a + 1 && c == a + 2 && d == a + 3); /* no mixed census */
      __atomic_fetch_add(&accepted, 1, __ATOMIC_RELAXED);
    }
  } while (!__atomic_load_n(&stop_reader, __ATOMIC_ACQUIRE));
  return NULL;
}
static void start(pthread_t *thread, void *(*entry)(void *)) {
  assert(!pthread_create(thread, NULL, entry, NULL));
}
static void join(pthread_t thread) { assert(!pthread_join(thread, NULL)); }

int main(void) {
  char row[120];
  pthread_t thread;

  /* Actual sync entry retains the work but cannot initialize DSV. */
  init_base = 100; role = INIT; nuwa_systemos_flush();
  assert(!nuwa_dsv_epoch && !nuwa_dsv_row(row, sizeof row));
  assert(walks[INIT] == 1 && fields[INIT] == 1 && keybagd[INIT] == 1 && draws == 1);

  monitor_base = 200; role = MONITOR; boot_process_capture();
  assert(nuwa_dsv_epoch == 2 && publications == 1); expect_row(200);

  /* Older init traversal completes after the monitor's newer publication. */
  init_base = 300; monitor_base = 400; arm(INIT_COLLECT);
  start(&thread, init_entry); wait_paused();
  role = MONITOR; boot_process_capture();
  assert(nuwa_dsv_epoch == 4); expect_row(400);
  resume(); join(thread);
  assert(nuwa_dsv_epoch == 4 && publications == 2); expect_row(400);

  /* Pause halfway through the actual monitor stores. A sync entry must not
   * alter even the intermediate words; readers must refuse the odd epoch. */
  init_base = 500; monitor_base = 600; arm(MONITOR_MID);
  start(&thread, monitor_entry); wait_paused();
  assert(nuwa_dsv_epoch == 5 && !nuwa_dsv_row(row, sizeof row));
  uint32_t mid[4];
  for (unsigned i = 0; i < 4; ++i) mid[i] = __atomic_load_n(&nuwa_dsv_pid[i], __ATOMIC_SEQ_CST);
  role = INIT; nuwa_systemos_flush();
  assert(nuwa_dsv_epoch == 5 && !nuwa_dsv_row(row, sizeof row));
  for (unsigned i = 0; i < 4; ++i)
    assert(mid[i] == __atomic_load_n(&nuwa_dsv_pid[i], __ATOMIC_SEQ_CST));
  resume(); join(thread);
  assert(nuwa_dsv_epoch == 6 && publications == 3); expect_row(600);

  /* The opposite traversal ordering: monitor collected first, sync finishes
   * while it is paused, then monitor alone assigns the next generation. */
  init_base = 700; monitor_base = 800; arm(MONITOR_COLLECT);
  start(&thread, monitor_entry); wait_paused();
  role = INIT; nuwa_systemos_flush();
  assert(nuwa_dsv_epoch == 6 && publications == 3); expect_row(600);
  resume(); join(thread);
  assert(nuwa_dsv_epoch == 8 && publications == 4); expect_row(800);

  /* A reader accepts only whole tuples during repeated publications. */
  arm(NO_PAUSE);
  start(&thread, reader_entry);
  for (unsigned i = 0; i < 2000; ++i) {
    monitor_base = 1000 + 4 * i; role = MONITOR; boot_process_capture();
    init_base = 20000 + 4 * i; role = INIT; nuwa_systemos_flush();
    assert(!(nuwa_dsv_epoch & 1) && nuwa_dsv_epoch == last_even);
  }
  __atomic_store_n(&stop_reader, 1, __ATOMIC_RELEASE);
  join(thread);
  assert(accepted && publications == 2004 && last_even == 4008);
  expect_row(1000 + 4 * 1999);
  assert(walks[INIT] == fields[INIT] && walks[INIT] == keybagd[INIT] &&
         walks[INIT] == draws && walks[MONITOR] == fields[MONITOR] &&
         walks[MONITOR] == keybagd[MONITOR]);
  puts("DSV: forced interleavings, sole publisher, even unique epochs and coherent rows self-checked");
  return 0;
}
"""


def main():
    systemos = (ROOT / "package/nuwa-systemos/nuwa_systemos.c").read_text()
    flush = function(systemos, "static void\nnuwa_systemos_flush(void)\n")
    block = systemos[systemos.index("struct nuwa_sb_local {"):
                     systemos.index("void\nnuwa_pid1_sample(void)")]
    entry = function(systemos, "void\nnuwa_pid1_sample(void)\n")
    internal = function(systemos, "static void\nnuwa_pid1_sample_internal(unsigned publish_dsv)\n")
    stubs = (ROOT / "package/boot-progress-r13/nuwa_boot_progress_stubs.c").read_text()
    capture = function(stubs, "void\nboot_process_capture(void)\n")
    assert "nuwa_pid1_sample_internal(0);" in flush
    assert "nuwa_pid1_sample_internal(1);" in entry
    assert "nuwa_sb_sample(publish_dsv);" in internal
    assert capture.count("nuwa_pid1_sample();") == 1
    assert systemos.count("__atomic_store_n(&nuwa_dsv_epoch,") == 2
    assert systemos.count("__atomic_store_n(&nuwa_dsv_pid[") == 4
    for name in ("package/boot-progress-r12/nuwa_boot_progress_stubs.c",
                 "package/boot-progress-r12/nuwa_boot_progress_stubs_alt.c",
                 "package/boot-progress-r13/nuwa_boot_progress_stubs.c"):
        candidate = (ROOT / name).read_text()
        assert function(candidate, "void\nboot_process_capture(void)\n").count(
            "nuwa_pid1_sample();") == 1
    # The historical renderer base (out/nuwa-cfx-r35l-copy-20261128) is no
    # longer present; the current stubs are checked above. The old renderer
    # test is marked obsolete in docs/nuwa-seed-ownerfix-20261214.md.
    boot_patch = (ROOT / "patches/xnu/8796-nuwa-boot-progress.patch").read_text()
    assert boot_patch.count("+\tboot_progress_start();") == 1

    # Inventory the candidate's production sources, excluding test fixtures.
    writes = re.compile(r"__atomic_(?:store_n|exchange_n|fetch_add|add_fetch)\s*\(\s*&nuwa_dsv_(?:epoch|pid)"
                        r"|\bnuwa_dsv_(?:epoch|pid)(?:\s*\[[^\]]+\])?\s*(?:=(?!=)|\+\+|--|\+=|-=)")
    for directory in ("package", "scripts", "patches"):
        for path in (ROOT / directory).rglob("*"):
            if path.suffix not in (".c", ".h", ".cpp", ".py", ".patch"):
                continue
            if writes.search(path.read_text(errors="replace")):
                assert path == ROOT / "package/nuwa-systemos/nuwa_systemos.c", path

    with tempfile.TemporaryDirectory(prefix="nuwa-dsv-single-") as directory:
        source, binary = Path(directory) / "dsv.c", Path(directory) / "dsv"
        source.write_text(PRELUDE + flush + block + entry + internal + capture + CASES)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-O2", "-Wall",
                        "-Wextra", "-Werror", "-pthread", str(source), "-o", str(binary)],
                       check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
