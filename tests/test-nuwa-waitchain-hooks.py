#!/usr/bin/env python3
"""Exercise the actual IPC hook adapter and patched receive gate on host."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

PRELUDE = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "NuwaWaitchain.h"

struct mock_task { uint64_t task_uniqueid; int pid; };
struct mock_thread { uint64_t tid; };
struct mock_space { struct mock_task *is_task; };
struct mock_port { struct mock_space *ip_receiver; int in_space; };
typedef struct mock_task *task_t;
typedef struct mock_thread *thread_t;
typedef struct mock_port *ipc_port_t;
#define TASK_NULL ((task_t)0)
#define NUWA_WAITCHAIN 1
#define THREAD_WAITING 1
#define ip_in_a_space(p) ((p)->in_space)
#define ip_in_space(p,s) ((p)->ip_receiver == (s))

static struct mock_space kernel_space, reply_space;
static struct mock_space *ipc_space_kernel=&kernel_space, *ipc_space_reply=&reply_space;
static struct mock_task sender={.task_uniqueid=1001,.pid=25}, receiver={.task_uniqueid=2001,.pid=48};
static struct mock_thread thread={.tid=10};
static uint64_t ticks=100;
static unsigned loads, threads, tids, tasks, pids, clocks;
static uint64_t counted_load(const uint64_t *p, int order) {
  ++loads; return __atomic_load_n(p,order);
}
static thread_t current_thread(void) { ++threads; return &thread; }
static task_t current_task(void) { ++tasks; return &sender; }
static uint64_t thread_tid(thread_t t) { ++tids; return t->tid; }
static int task_pid(task_t t) { ++pids; assert(t==&sender); return t->pid; }
static uint64_t mach_absolute_time(void) { ++clocks; return ticks++; }
#define __atomic_load_n(p, order) counted_load((p), (order))
"""

POSTLUDE = r"""
static void closed_hooks(void) {
  unsigned l, t, i, a, p, c;
#define CLOSED(call) do { \
  l=loads; t=threads; i=tids; a=tasks; p=pids; c=clocks; \
  call; \
  assert(loads==l+1 && threads==t && tids==i && tasks==a && pids==p && clocks==c); \
} while(0)
  CLOSED(nuwa_wc_begin(1,77));
  CLOSED(nuwa_wc_peer_locked(NULL,99));
  CLOSED(nuwa_wc_send_result(0));
  CLOSED(nuwa_wc_receive_enter());
  CLOSED(nuwa_wc_receive_armed());
  CLOSED(nuwa_wc_end(0));
#undef CLOSED
}

int main(void) {
  struct wc_snapshot before, after;
  struct mock_space user_space={.is_task=&receiver};
  struct mock_port port={.ip_receiver=&user_space,.in_space=1};
  closed_hooks();
  nuwa_wc_target(0,25,1001);
  assert(nuwa_wc_start());
  nuwa_wc_begin(1,77);
  /* The peer has no mock proc: only its task-owned ID may be read here. */
  nuwa_wc_peer_locked(&port,123);
  nuwa_wc_send_result(0);
  nuwa_wc_receive_enter();
  assert(wc_read(&nuwa_wc,10,&before) && before.peer_uid==2001 &&
         !(before.flags & WC_RECV_ARMED) && !before.armed);
  unsigned c=clocks;
  simulated_receive(THREAD_WAITING,0); /* nested kernel RPC */
  assert(clocks==c && wc_read(&nuwa_wc,10,&after));
  assert(after.flags==before.flags && after.armed==before.armed && after.started==before.started);
  nuwa_wc_end(0);                    /* outer receive returns immediately */
  assert(!wc_read(&nuwa_wc,10,&after));

  nuwa_wc_begin(1,78);
  nuwa_wc_receive_enter();
  simulated_receive(THREAD_WAITING,1); /* user receive with continuation */
  assert(wc_read(&nuwa_wc,10,&after) && (after.flags & WC_RECV_ARMED) && after.armed);
  struct wc_pending saved[WC_THREADS];
  memcpy(saved,nuwa_wc.pending,sizeof(saved));
  nuwa_wc_finish();
  assert(!nuwa_wc_start());          /* the terminal window cannot restart */
  closed_hooks();
  assert(!memcmp(saved,nuwa_wc.pending,sizeof(saved)));
  return 0;
}
"""


def main():
    source = (ROOT / "package/nuwa-waitchain/NuwaWaitchain.c").read_text()
    start = source.index("static struct wc_core nuwa_wc;")
    end = source.index("void\nnuwa_wc_thread_sample(", start)
    adapter = source[start:end]
    assert "ipc_port_get_receiver_task_locked" not in adapter
    assert "get_task_uniqueid" not in adapter
    patch = (ROOT / "patches/xnu/8796-nuwa-waitchain.patch").read_text()
    hunk = patch.split("--- a/osfmk/ipc/ipc_mqueue.c", 1)[1].splitlines()
    start = hunk.index(" \tif (wresult == THREAD_WAITING) {")
    end = hunk.index(" \t\t\twresult = thread_block(ipc_mqueue_receive_continue);", start)
    fragment = "\n".join(line[1:] for line in hunk[start:end]) + "\n"
    assert fragment.count("nuwa_wc_receive_armed();") == 1
    assert fragment.index("if (has_continuation)") < fragment.index("nuwa_wc_receive_armed();")
    receive = "static void simulated_receive(int wresult,int has_continuation) {\n" + fragment + "    }\n  }\n}\n"
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-hooks-") as tmp:
        source, binary = Path(tmp) / "hooks.c", Path(tmp) / "hooks"
        source.write_text(PRELUDE + adapter + receive + POSTLUDE)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall",
                        "-Wextra", "-Werror", "-I", str(ROOT / "package/nuwa-waitchain"),
                        str(source), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print("wait-chain hooks: kernel RPC cannot arm, task-only peer, one terminal gate read per hook")


if __name__ == "__main__":
    main()
