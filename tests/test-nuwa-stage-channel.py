#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the actual generated stage observer and patch blocks on the host."""
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from generate_r35_display_diag import generate, stage_channel
from generate_nuwa_crashcap import generate_banner


def between(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


r35l = ROOT / "out/nuwa-r35l-regs-full-20261121"
base = generate_banner(generate((r35l / "BootProgress.c").read_bytes(),
                                mg_reset=True, pixsig=True)).decode()
banner = stage_channel(base.encode()).decode()
assert base.count("STAGE pid=") == 0 and banner.count("STAGE pid=") == 1
fmt = between(banner, "  if(stage) snprintf(rows[n++]", "\n")
sig = between(banner, "  const char *stage_name;", "  if(signature==")
assert "if(stage)" in fmt and "%.40s" in fmt
assert "signature+=stage_sig;" in sig
assert '!strncmp(s,"STAGE ",6)' in banner

build = runpy.run_path(str(ROOT / "scripts/build-nuwa-display-native.py"))
source = (r35l / "tree/bsd/kern/kern_exec.c").read_bytes()
exit_source = (r35l.parent / build["STAGE_EXIT_INPUT"] / "tree/bsd/kern/kern_exit.c").read_bytes()
header = (r35l / "tree/osfmk/kern/boot_progress.h").read_bytes()
src, ex, hdr = build["stage_sources"](build["STAGE_PATCH"].read_text().encode(),
                                    source, exit_source, header)
guard = "#if defined(XNU_BOOT_PROGRESS) && XNU_BOOT_PROGRESS && defined(XNU_NUWA_STAGE_CHANNEL)"
hook = between(src.decode(), guard, "\n\t\tproc_transend(p, 0);") + "\n"
retire = between(ex.decode(), guard, "\n\tboot_progress_exit(") + "\n"
decl = between(hdr.decode(), "#if defined(XNU_NUWA_STAGE_CHANNEL)", "#else")
assert src.decode().replace(hook, "").encode() == source
assert ex.decode().replace(retire, "").encode() == exit_source
assert hdr.decode().replace(decl, "").encode() == header
execve = between(src.decode(), "__mac_execve(proc_t p, struct __mac_execve_args *uap, int32_t *retval __unused)",
                 "\nexit_with_error:")
assert (execve.index("error = exec_activate_image(imgp);") <
        execve.index("error = process_signature(p, imgp);") <
        execve.index("error = proc_transstart(p, 0, 0);") <
        execve.index("\tif (!error) {\n\t\ttask_bank_init(new_task);\n" + guard) <
        execve.index("boot_progress_stage_thread("))
signature = between(src.decode(), "process_signature(proc_t p, struct image_params *imgp)\n{",
                    "/*\n * Typically as soon")
assert signature.index("error = proc_process_signature(") < signature.index("kr = thread_process_signature(")
assert "error = EINVAL;" in signature and "boot_progress_stage_thread(" not in signature
assert "proc_task(p)" in retire and "current_task()" not in retire
functions = between(banner, "static LCK_GRP_DECLARE(stage_group", "void boot_progress_exit")
assert "char snapshot[MAXTHREADNAMESIZE]={0};" in functions and r"snapshot[63]='\0';" in functions

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define XNU_BOOT_PROGRESS 1
#define XNU_NUWA_STAGE_CHANNEL 1
#define MAXTHREADNAMESIZE 64
#define THREAD_NULL ((thread_t)0)
#define P_LTERM_DECRYPTFAIL 1u
#define LCK_GRP_DECLARE(a,b) int a __attribute__((unused))
#define LCK_MTX_DECLARE(a,b) int a
typedef struct task { int copy, active; } *task_t;
typedef struct thread { unsigned refs; char name[MAXTHREADNAMESIZE]; task_t task; } *thread_t;
static void lck_mtx_lock(int *lock) { assert(!(*lock)++); }
static void lck_mtx_unlock(int *lock) { assert((*lock)-- == 1); }
static void thread_reference(thread_t t) { assert(t->refs++); }
static void thread_deallocate(thread_t t);
static task_t get_threadtask(thread_t t) { return t->task; }
static int task_is_exec_copy(task_t t) { return t->copy; }
static int task_is_active(task_t t) { return t->active; }
static void thread_get_thread_name(thread_t t, char *n) { memcpy(n,t->name,MAXTHREADNAMESIZE); }
static const char *arg;
static unsigned queries;
static int PE_parse_boot_argn(const char *key, void *value, size_t size) {
    ++queries;
    assert(!strcmp(key,"nuwa-init"));
    if (!arg) return 0;
    snprintf(value,size,"%s",arg);
    return 1;
}
struct proc { unsigned pid, p_lflag; task_t task; };
static struct task old_task = {0,1}, owner_task = {0,1}, next_task = {0,1};
static struct proc init = {1,0,&owner_task}, shadow = {1,0,&old_task}, other = {2,0,&old_task};
static struct proc *initproc = &init;
#define proc_getpid(p) ((p)->pid)
#define proc_task(p) ((p)->task)
""" + decl + functions + """
static void thread_deallocate(thread_t t) { assert(!stage_lock && t->refs-- > 1); }
static void exec_result(struct proc *p, thread_t t, int exec_error, int proc_sig, int thread_sig, int trans_error) {
    struct { thread_t ip_new_thread; } image = {t}, *imgp=&image;
    task_t new_task=t->task;
    int error=exec_error;
    if (!error) error=proc_sig;
    if (!error) error=thread_sig;
    if (!error) error=trans_error;
    if (!error) {
""" + hook + """
    }
}
static void cleanup(struct proc *p) {
""" + retire + """
}
static uint64_t row(char rows[1][120]) {
    uint64_t signature=0;
    unsigned n=0;
""" + sig + fmt + """
    assert(n<=1);
    return signature;
}
int main(void) {
    struct thread t={1,"",&owner_task}, next={1,"WAIT_OK",&next_task};
    char rows[1][120]={{0}};
    exec_result(&init,&t,0,0,0,0);
    assert(queries==1 && t.refs==1 && !row(rows) && !rows[0][0] && !stage_lock);
    arg="display-client-extra";
    exec_result(&init,&t,0,0,0,0);
    assert(queries==2 && t.refs==1 && !row(rows) && !rows[0][0]);
    puts("PASS: absent / extended nuwa-init leaves STAGE dormant");
    arg="display-client";
    exec_result(&other,&t,0,0,0,0);
    exec_result(&init,&t,1,0,0,0);
    exec_result(&init,&t,0,1,0,0);
    exec_result(&init,&t,0,0,1,0);
    exec_result(&init,&t,0,0,0,1);
    owner_task.copy=1;
    exec_result(&init,&t,0,0,0,0);
    owner_task.copy=0;
    owner_task.active=0;
    exec_result(&init,&t,0,0,0,0);
    owner_task.active=1;
    init.p_lflag=P_LTERM_DECRYPTFAIL;
    exec_result(&init,&t,0,0,0,0);
    init.p_lflag=0;
    assert(queries==2 && t.refs==1 && !row(rows));
    puts("PASS: non-initproc / process signature / thread signature / exec / transition failures do not publish");
    exec_result(&init,&t,0,0,0,0);
    assert(t.refs==2 && row(rows) && !strcmp(rows[0],"STAGE pid=1 name=?"));
    uint64_t unknown=row(rows);
    strcpy(t.name,"WAIT_OK-extra");
    assert(unknown==row(rows) && !strcmp(rows[0],"STAGE pid=1 name=?"));
    strcpy(t.name,"MAIN\\001");
    assert(unknown==row(rows) && !strcmp(rows[0],"STAGE pid=1 name=?"));
    memset(t.name,'a',sizeof(t.name));
    assert(unknown==row(rows) && !strcmp(rows[0],"STAGE pid=1 name=?"));
    const char *const stages[]={"MAIN","SERVICE_ERR","SURFACE_ERR","BEGIN_ERR","LAYER_ERR",
                               "SUBMIT_ERR","WAIT_ENTER","WAIT_ERR","WAIT_OK"};
    for (unsigned i=0;i<sizeof(stages)/sizeof(stages[0]);++i) {
        strcpy(t.name,stages[i]);
        assert(row(rows)!=unknown && !strcmp(rows[0]+strlen("STAGE pid=1 name="),stages[i]));
    }
    strcpy(t.name,"MAIN");
    uint64_t initial=row(rows);
    strcpy(t.name,"WAIT_ENTER");
    assert(initial!=row(rows) && !strcmp(rows[0],"STAGE pid=1 name=WAIT_ENTER"));
    puts("PASS: nine exact names; empty, unknown, nonprinting and 64 non-NUL bytes normalize to ?");
    cleanup(&shadow);
    assert(t.refs==2 && row(rows) && !strcmp(rows[0],"STAGE pid=1 name=WAIT_ENTER"));
    cleanup(&init);
    rows[0][0]=0;
    assert(t.refs==1 && !row(rows) && !rows[0][0]);
    puts("PASS: same-PID shadow exit retains the live row; real owner exit releases it");
    exec_result(&init,&t,0,0,0,0);
    init.task=&next_task;
    exec_result(&init,&next,0,0,0,0);
    assert(t.refs==1 && next.refs==2 && row(rows));
    cleanup(&init);
    rows[0][0]=0;
    assert(next.refs==1 && !row(rows) && !rows[0][0]);
    puts("PASS: replacement releases the old owner outside stage_lock");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    c, exe = Path(tmp) / "fixture.c", Path(tmp) / "fixture"
    c.write_text(fixture)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", c, "-o", exe], check=True)
    subprocess.run([exe], check=True)
print("PASS: stage replay text, exec/exit anchors and name-sensitive repaint")
