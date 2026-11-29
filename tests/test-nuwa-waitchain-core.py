#!/usr/bin/env python3
"""Compile the actual bounded recorder against deterministic host fixtures."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
C = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
static uint64_t wc_test_load(const uint64_t *);
#include "NuwaWaitchainCore.h"

static struct wc_core c;
static unsigned recycle_stage, finish_during_begin;

/* The instrumented WC_LOAD calls this only for deterministic scheduling. */
static uint64_t wc_test_load(const uint64_t *p) {
  if (finish_during_begin && p == &c.enabled) {
    uint64_t before = __atomic_load_n(p, __ATOMIC_SEQ_CST);
    finish_during_begin = 0;
    __atomic_store_n(&c.enabled, WC_FINISHED, __ATOMIC_SEQ_CST);
    return before;
  }
  if ((recycle_stage == 1 || recycle_stage == 2) && p == &c.pending[10].owner) {
    unsigned stage = recycle_stage;
    uint64_t before = __atomic_load_n(p, __ATOMIC_SEQ_CST);
    recycle_stage = 0;
    if (stage == 1) {
      wc_end(&c, 10, 11, 0);
      assert(wc_begin(&c, 74, 25, 1001, 12, 1, 7));
      wc_peer(&c, 74, 3003, 1, 13);
      recycle_stage = 2;
      return before; /* wc_find saw T before its slot was reused by U. */
    }
    wc_end(&c, 74, 14, 0);
    assert(wc_begin(&c, 10, 25, 1001, 15, 1, 8));
    wc_peer(&c, 10, 4004, 2, 16);
    recycle_stage = 3;
  }
  return __atomic_load_n(p, __ATOMIC_SEQ_CST);
}

static unsigned events(unsigned kind) {
  unsigned count = 0;
  for (unsigned i = 0; i < WC_EVENTS; ++i)
    if (c.events[i].state == 2 && c.events[i].detail == kind) ++count;
  return count;
}

int main(void) {
  struct wc_snapshot a, b;
  /* Default-off, then only verified pid+uniqueid may enter. */
  wc_target_set(&c, 0, 25, 1001);
  assert(!wc_begin(&c, 10, 25, 1001, 100, 1, 77));
  c.enabled = 1;
  assert(!wc_begin(&c, 10, 25, 1002, 100, 1, 77));
  assert(wc_begin(&c, 10, 25, 1001, 100, 1, 77));
  assert(!wc_begin(&c, 10, 25, 1001, 101, 1, 88));
  assert(c.drops == 1);
  /* A nested trap is discarded; neither its peer nor its end clears outer. */
  wc_peer(&c, 10, 9999, 55, 102);
  assert(!wc_read(&c, 10, &a));
  wc_end(&c, 10, 103, 0);
  assert(wc_read(&c, 10, &a) && !a.peer_uid);
  wc_peer(&c, 10, 2001, 1234, 110);
  wc_peer(&c, 10, 2002, 9999, 111); /* first destination only */
  wc_mark(&c, 10, WC_SEND_OK, WC_EV_SEND, 112, 0);
  wc_mark(&c, 10, WC_RECV_ENTER, WC_EV_RECV, 113, 0);
  wc_mark(&c, 10, WC_RECV_ARMED, WC_EV_ARM, 114, 0);
  assert(wc_read(&c, 10, &a));
  assert(a.source_pid == 25 && a.source_uid == 1001 && a.peer_uid == 2001 &&
         a.message_id == 1234 && a.armed == 114 && a.port_name == 77);
  assert((a.flags & (WC_HAVE_PEER|WC_SEND_OK|WC_RECV_ENTER|WC_RECV_ARMED)) ==
         (WC_HAVE_PEER|WC_SEND_OK|WC_RECV_ENTER|WC_RECV_ARMED));
  assert(wc_group_add(&c, 48, a.peer_uid));
  wc_target_set(&c, 1, 48, a.peer_uid);
  assert(wc_begin(&c, 20, 48, 2001, 120, 1, 89));
  wc_peer(&c, 20, 3001, 4321, 121);
  wc_mark(&c, 20, WC_RECV_ARMED, WC_EV_ARM, 122, 0);
  assert(wc_read(&c, 20, &b));
  assert(b.source_pid == 48 && b.source_uid == a.peer_uid && b.peer_uid == 3001);
  assert(wc_group_add(&c, 51, b.peer_uid));
  wc_end(&c, 10, 130, 0);
  assert(!wc_read(&c, 10, &a) && events(WC_EV_END) == 1);
  wc_end(&c, 20, 131, 0x10004003);
  assert(!wc_read(&c, 20, &b) && events(WC_EV_END) == 2);
  /* A new generation for the same TID cannot inherit the old peer. */
  assert(wc_begin(&c, 10, 25, 1001, 140, 0, 0));
  assert(wc_read(&c, 10, &a) && !a.peer_uid && !a.armed && !a.flags && !a.port_name);
  wc_end(&c, 10, 141, 0);
  memset(&c, 0, sizeof(c));
  c.enabled = 1;
  wc_target_set(&c, 0, 25, 1001);
  for (unsigned i = 0; i < WC_THREADS; ++i)
    assert(wc_begin(&c, 100 + i, 25, 1001, 100 + i, 1, i+1));
  uint64_t drops = c.drops;
  assert(!wc_begin(&c, 999, 25, 1001, 500, 1, 1));
  assert(c.drops == drops + 1);
  wc_end(&c, 105, 501, 0);
  assert(wc_begin(&c, 999, 25, 1001, 502, 1, 1));
  memset(&c, 0, sizeof(c));
  c.enabled = 1;
  wc_target_set(&c, 0, 25, 1001);
  for (unsigned i = 0; i < WC_PROBES; ++i)
    assert(wc_begin(&c, 1 + 64*i, 25, 1001, i+1, 1, 1));
  assert(!wc_begin(&c, 1 + 64*WC_PROBES, 25, 1001, 100, 1, 1) && c.drops == 1);
  memset(&c, 0, sizeof(c));
  for (unsigned i = 0; i < WC_GROUPS; ++i)
    assert(wc_group_add(&c, 200 + i, 10000 + i));
  assert(wc_group_add(&c, 200, 10000));
  assert(!wc_group_add(&c, 999, 99999));
  assert(c.drops == 1);
  memset(&c, 0, sizeof(c));
  for (unsigned i = 0; i < WC_EVENTS; ++i)
    wc_event(&c, i + 1, i, 1, 2, 3, WC_EV_BEGIN, 0);
  assert(events(WC_EV_BEGIN) == WC_EVENTS);
  wc_event(&c, 999, 0, 1, 2, 3, WC_EV_BEGIN, 0);
  assert(c.drops == 1 && events(WC_EV_BEGIN) == WC_EVENTS);
  wc_event_drain(&c);
  wc_event(&c, 999, 0, 1, 2, 3, WC_EV_END, 0);
  assert(events(WC_EV_END) == 1);
  /* An interrupted write must never be presented as a complete sample. */
  memset(&c, 0, sizeof(c));
  c.enabled = 1; wc_target_set(&c, 0, 25, 1001);
  assert(wc_begin(&c, 10, 25, 1001, 1, 1, 1));
  struct wc_pending *p = wc_find(&c, 10);
  ++p->version;
  assert(!wc_read(&c, 10, &a));
  drops = c.drops;
  assert(!wc_begin(&c, 10, 25, 1001, 2, 1, 2));
  wc_peer(&c, 10, 2001, 7, 2);
  wc_end(&c, 10, 2, 0);
  assert((p->version & 1) && p->owner == 10 && c.drops == drops + 3);
  ++p->version;
  p->detail |= WC_RETURNED;
  assert(!wc_read(&c, 10, &a));
  p->owner = UINT64_MAX;
  drops = c.drops;
  assert(!wc_begin(&c, 74, 25, 1001, 1, 1, 1));
  assert(c.drops == drops + 1);
  /* Same PID/task identity, different TIDs: force T -> U -> T around wc_read. */
  memset(&c, 0, sizeof(c));
  c.enabled = WC_ACTIVE; wc_target_set(&c, 0, 25, 1001);
  assert(wc_begin(&c, 10, 25, 1001, 9, 1, 6));
  wc_peer(&c, 10, 2001, 3, 10);
  recycle_stage = 1;
  int accepted = wc_read(&c, 10, &a);
  assert(recycle_stage == 3);
#ifdef EXPECT_BAD_REUSE
  assert(accepted && a.peer_uid == 3003);
#else
  assert(!accepted);
#endif
  assert(wc_read(&c, 10, &a) && a.source_pid == 25 && a.source_uid == 1001 &&
         a.peer_uid == 4004);
  /* A begin already past its state load may finish after terminal transition.
   * Its scalar slot remains untouched by the worker and is no longer consumed. */
  memset(&c, 0, sizeof(c));
  c.enabled=WC_ACTIVE; wc_target_set(&c,0,25,1001);
  finish_during_begin=1;
  assert(wc_begin(&c,42,25,1001,20,1,9));
  assert(!finish_during_begin && c.enabled==WC_FINISHED && c.pending[42].owner==42);
  return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-core-") as tmp:
        header = (ROOT / "package/nuwa-waitchain/NuwaWaitchainCore.h").read_text()
        original_load = "#define WC_LOAD(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)"
        assert header.count(original_load) == 1
        header = header.replace(original_load, "#define WC_LOAD(p) wc_test_load((p))")
        first = "if ((seq & 1) || WC_LOAD(&p->owner) != tid) {"
        last = ("if (nested || (detail & WC_RETURNED) || WC_LOAD(&p->owner) != tid ||\n"
                "\t    seq != WC_LOAD(&p->version)) {")
        assert header.count(first) == header.count(last) == 1
        old = header.replace(first, "if (seq & 1) {").replace(last,
            "if (nested || (detail & WC_RETURNED) || seq != WC_LOAD(&p->version) ||\n"
            "\t    WC_LOAD(&p->owner) != tid) {")
        for name, content in (("fixed", header), ("old", old)):
            work = Path(tmp) / name
            work.mkdir()
            (work / "NuwaWaitchainCore.h").write_text(content)
            source, binary = work / "fixture.c", work / "fixture"
            source.write_text(C)
            flags = ["-DEXPECT_BAD_REUSE"] if name == "old" else []
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2",
                            "-Wall", "-Wextra", "-Werror", *flags, "-I", str(work),
                            str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
    print("wait-chain recorder: T/U/T negative control, bounds and begin-in-flight at terminal")


if __name__ == "__main__":
    main()
