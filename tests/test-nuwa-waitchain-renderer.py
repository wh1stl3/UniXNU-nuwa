#!/usr/bin/env python3
"""Generate the actual opt-in renderer and test its banner priority and bounds."""
import argparse
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
BASE = ROOT / "out/nuwa-cfx-r35l-copy-20261128/BootProgress.c"
if not BASE.is_file():
    print("SKIP: historical renderer base out/nuwa-cfx-r35l-copy-20261128/BootProgress.c is no longer present; "
          "this renderer test is obsolete (recorded in docs/nuwa-seed-ownerfix-20261214.md)", file=sys.stderr)
    raise SystemExit(0)
from generate_r35_display_diag import generate, data_persist_row, margin_display_header, replace_once  # noqa: E402
from generate_nuwa_postevent import generate as postevent, SBTH_PAINT, V1_ROWS  # noqa: E402
from generate_nuwa_crashcap import generate_banner  # noqa: E402
from generate_nuwa_waitchain import generate as waitchain, COMPACT, PREFIX, PRIORITY  # noqa: E402


def renderer():
    base = BASE
    src = generate(base.read_bytes(), mg_reset=True, pixsig=True)
    src, _ = postevent(src, sb_threads=True, v1_nodur=True)
    src = generate_banner(src)
    src = data_persist_row(src)
    src = replace_once(src, b"static unsigned bp_banner_priority(",
                       b"extern unsigned nuwa_ufs_desc_row(char *, size_t) __attribute__((weak_import));\n"
                       b"extern unsigned nuwa_ufs_mode_row(char *, size_t) __attribute__((weak_import));\n"
                       b"static unsigned bp_banner_priority(")
    src = replace_once(src, b"extern void native_ufs_progress_text(char *, size_t);",
                       b"extern void native_ufs_progress_text(char *, size_t);\n"
                       b"extern unsigned nuwa_ufs_neon_rows(char (*)[120], unsigned) __attribute__((weak_import));")
    src = replace_once(src, b"#if NUWA_GLYPH_SELFTEST\n  nuwa_glyph_selftest(now);",
                       b"  if (&nuwa_ufs_neon_rows) {\n"
                       b"    char evidence[6][120]; unsigned used=nuwa_ufs_neon_rows(evidence,6);\n"
                       b"    for (unsigned i=0;i<used;++i) line(37+i,evidence[i],0xff00ffcc);\n"
                       b"  }\n#if NUWA_GLYPH_SELFTEST\n  nuwa_glyph_selftest(now);")
    src = replace_once(src, b"  unsigned cr=bp_cr_rows(rows,budget),n=cr;",
                       b"  unsigned neon=&nuwa_ufs_neon_rows ? nuwa_ufs_neon_rows(rows,budget) : 0;\n"
                       b"  unsigned cr=neon+bp_cr_rows(rows+neon,budget-neon),n=cr;")
    src = replace_once(src, b'!strncmp(s,"PROC",4) ||',
                       b'!strncmp(s,"UFS lu=",7) || !strncmp(s,"UFS err=",8) || !strncmp(s,"UFS2 ",5) || !strncmp(s,"PROC",4) ||')
    src = replace_once(src, b'    snprintf(rows[n++],120,"PROC n=%d SB=%s",nprocs,value);\n',
                       b'    snprintf(rows[n++],120,"PROC n=%d SB=%s",nprocs,value);\n'
                       b'    if (n < 64 && &nuwa_ufs_desc_row)\n'
                       b'      n += nuwa_ufs_desc_row(rows[n], sizeof rows[0]);\n'
                       b'    if (n < 64 && &nuwa_ufs_mode_row)\n'
                       b'      n += nuwa_ufs_mode_row(rows[n], sizeof rows[0]);\n')
    return src, waitchain(src)


C_PRELUDE = r"""
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "BootProgressLifecycle.h"
#define BP_COLS 120
static const char *strnstr(const char *text,const char *key,size_t limit) {
  size_t n=strlen(key);
  if(!n)return text;
  for(size_t i=0;i<limit && text[i];++i)
    if(n<=limit-i && !strncmp(text+i,key,n))return text+i;
  return 0;
}
struct bp_exit_ring_entry {
  char comm[33];
  unsigned pid,sig,ns,nprocs,aks_calls,aks_opens,count,pc_valid;
  uint64_t code,pc,image_base;
  unsigned image_base_valid;
};
static struct bp_exits exit_records;
static struct bp_exit_ring_entry exit_ring[4];
static unsigned exit_ring_count;
volatile uint32_t nuwa_wc_banner_visible;
static unsigned fixture_stale,fixture_missing,fixture_mismatch,fixture_sgd_error,fixture_no_wait,fixture_cr_full,fixture_ucrt_reverify;
uint64_t native_data_persist_writes __attribute__((weak))=123456;
uint64_t native_data_persist_errors __attribute__((weak))=0;
static uint32_t processor_avail_count=1;
struct nuwa_pix { unsigned so,bk; };
static struct nuwa_pix nuwa_pix_state={7,2};
static int nuwa_pix_read(const struct nuwa_pix *state,struct nuwa_pix *out) {
  *out=*state; return 1;
}
static void bp_v1_rows(char rows[3][BP_COLS]) {
  strcpy(rows[0],"D1 st=4 h=1 pres=1 why=window rst=read");
  strcpy(rows[1],"D2"); strcpy(rows[2],"D3");
}
static int nuwa_data_mount_summary(char *row,size_t size) {
  snprintf(row,size,"DATA0 st=4 err=0 ro=0 dev=1234 seed=1"); return 1;
}
static void bp_fua_suffix(char *row,size_t size) { (void)row; (void)size; }
static void bp_v1_status_suffix(char *row,size_t size) {
  size_t n=strlen(row); snprintf(row+n,size-n," dur=?");
}
static void bp_rg_row(char *row,size_t size) { snprintf(row,size,"RG"); }
static unsigned nuwa_waitchain_rows(char (*rows)[120], unsigned cap, unsigned cols) {
  assert(cap>=4 && cols<=119);
  if(fixture_no_wait || cols<10)return 0;
  if(cols<40) { strcpy(rows[0],"SBW trunc"); return 1; }
  snprintf(rows[0],120,"SBW 25 RECV pc=abc age=123ms%s",fixture_stale?" ~":"");
  strcpy(rows[1],"SBW1 >48"); strcpy(rows[2],"SBW2 >51");
  strcpy(rows[3],"SBW! t=1"); return 4;
}
static unsigned nuwa_madf_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now;
  if(fixture_missing)return 0;
  strcpy(row,"MADF p112 W pc=123 0:456"); return 1;
}
static unsigned nuwa_sbu_rows(char (*rows)[120],unsigned cap,unsigned cols,unsigned now) {
  (void)now; assert(cap>=2 && cols<=119);
  strcpy(rows[0],"SBU0 n=12 chain=12 img=? 0:123 1:456");
  strcpy(rows[1],"SBU1 n=12 6:abc 7:def"); return 2;
}
static unsigned nuwa_sbf_row(char *row,unsigned cols) {
  (void)cols; strcpy(row,"SBF pc=123"); return 1;
}
static unsigned nuwa_sbt_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now; strcpy(row,"SBT n=1"); return 1;
}
static unsigned bp_cli_row(char *row,unsigned cols) {
  (void)cols; strcpy(row,"CLI n=1"); return 1;
}
static unsigned bp_bk_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now; strcpy(row,"BK #1"); return 1;
}
unsigned nuwa_dsv_row(char *,size_t) __attribute__((weak));
unsigned nuwa_dsv_row(char *row,size_t size) {
  snprintf(row,size,"DSV bbd=71 sb=25 mcm=44 mad=-"); return 1;
}
static void bp_sb_row(char *row,size_t size) {
  snprintf(row,size,fixture_mismatch?"SB 26:RUN":"SB 25:RUN");
}
volatile uint32_t nuwa_container_ready __attribute__((weak)) = 1;
unsigned nuwa_ucrt_row(char *,size_t) __attribute__((weak));
unsigned nuwa_ucrt_row(char *row,size_t size) {
  snprintf(row,size,fixture_ucrt_reverify?"UCRT uuid=12345678 reverify=mismatch act=-":
           "UCRT uuid=12345678 plist=1/1 act=mk err=0"); return 1;
}
unsigned nuwa_ark_row(char *,size_t) __attribute__((weak));
unsigned nuwa_ark_row(char *row,size_t size) {
  snprintf(row,size,"ARK c=a u=12345678 act=attrs fmt=x len=452"); return 1;
}
unsigned nuwa_crash_rows(char (*)[120],unsigned,unsigned) __attribute__((weak));
unsigned nuwa_crash_rows(char (*rows)[120],unsigned cap,unsigned now) {
  (void)now;
  assert(cap>0 && cap<=4);
  if(!fixture_cr_full) { strcpy(rows[0],"CR n=0 sb=-"); return 1; }
  strcpy(rows[0],"CR n=1 sz=300 f=SpringBo sb=300/12");
  for(unsigned i=1;i<cap;++i) snprintf(rows[i],120,"CR p1/6 field%u=value",i);
  return cap;
}
unsigned nuwa_container_snapshot_row(unsigned, char *) __attribute__((weak));
unsigned nuwa_container_snapshot_row(unsigned i, char *row) {
  if(fixture_sgd_error && i==2) { strcpy(row,"SGT err=5"); return 1; }
  if(fixture_sgd_error && i==3) { strcpy(row,"SGD err=13"); return 1; }
  static const char *const values[]={"SGM hit=32/34","miss a=2 c=2",
                                     "SGT ucrt=1","SGD tot=34 ext=1 u=0:0/0755 ex=EEF75A41TAIL"};
  strcpy(row,values[i]); return 1;
}
unsigned nuwa_mcm_row(char *,size_t) __attribute__((weak));
unsigned nuwa_mcm_row(char *row,size_t size) {
  snprintf(row,size,fixture_mismatch?"MCM 45:RUN":"MCM 44:RUN"); return 1;
}
unsigned nuwa_ufs_neon_rows(char (*)[120],unsigned) __attribute__((weak));
unsigned nuwa_ufs_neon_rows(char (*rows)[120],unsigned cap) {
  if(!cap)return 0;
  strcpy(rows[0],"UFS live"); return 1;
}
struct mock_display { unsigned width, scale, fit, yield_requested; };
static struct mock_display display;
static unsigned painted, stop_after;
static char painted_rows[12][120];
static unsigned painted_y[12];
static unsigned geometry_admitted;
static unsigned bp_safe_rows(const struct mock_display *d) { return d->fit; }
static unsigned bp_row_y(const struct mock_display *d, unsigned row) { (void)d; return row; }
static int bp_cr_check_yield(unsigned i,unsigned n) { (void)i; (void)n; return 1; }
static unsigned bp_cr_rows(char rows[][120],unsigned budget) {
  (void)rows; (void)budget; assert(0); return 0;
}
static void px_text(unsigned x,unsigned y,const char *row,unsigned cols,unsigned fg,unsigned bg) {
  (void)x; (void)cols; (void)fg; (void)bg;
  if(!strncmp(row,"SBW ",4)) assert(!nuwa_wc_banner_visible);
  assert(painted<12);
  snprintf(painted_rows[painted],120,"%s",row);
  painted_y[painted]=y;
  ++painted;
  if(stop_after && painted==stop_after) display.yield_requested=1;
}
"""
C_PROGRAM = r"""
static unsigned compact(char out[][120],unsigned budget,unsigned cols) {
  unsigned now=10,failed=exit_records.failed;
 """
C_END = r"""
  assert(n==priority && n<=budget && n<=11);
  for(unsigned i=0;i<n;++i) {
    bp_trim_row(rows[i],cols);
    assert(strlen(rows[i])<=60 && strlen(rows[i])<=cols);
    memcpy(out[i],rows[i],120);
  }
  return n;
}
static void reset_exits(void) {
  memset(&exit_records,0,sizeof(exit_records));
  memset(exit_ring,0,sizeof(exit_ring)); exit_ring_count=0;
  memset(bp_exit_groups,0,sizeof(bp_exit_groups));
  bp_exit_groups_n=bp_exit_seen=bp_exit_lower=0;
}
static void add_exit(unsigned pid,const char *name,unsigned sig,unsigned pc,unsigned base) {
  bp_exit_add(&exit_records,(int)pid,name,(int)sig,0,0);
  for(unsigned i=3;i>0;--i) exit_ring[i]=exit_ring[i-1];
  memset(&exit_ring[0],0,sizeof(exit_ring[0]));
  snprintf(exit_ring[0].comm,sizeof(exit_ring[0].comm),"%s",name);
  exit_ring[0].pid=pid; exit_ring[0].sig=sig;
  exit_ring[0].pc_valid=pc; exit_ring[0].pc=0x12345678;
  exit_ring[0].image_base_valid=base; exit_ring[0].image_base=0x10000000;
  if(exit_ring_count<4) ++exit_ring_count;
}
int main(void) {
  char rows[64][120];
  char choices[2][120]={"PIX sample","PROC sample"};
  assert(bp_banner_select(choices,2,0)==0);
  reset_exits();
  unsigned n=compact(rows,11,79);
  assert(n==(NUWA_BANNER_VERBOSE?9u:11u) && !strcmp(rows[0],"EXIT -") && !strcmp(rows[1],"XP -") &&
         !strcmp(rows[2],"XR -"));
  assert(!strcmp(rows[3],"SBW 25 RECV pc=abc age=123ms chain=12"));
  assert(!strcmp(rows[4],"D2 wr=123456 er=0") && !strcmp(rows[5],"PIX so=7 bk=2") &&
         !strcmp(rows[6],"CPU n=1 UCRT p=1/1 e=0") && !strcmp(rows[7],"CR n=0 sb=-") &&
         !strncmp(rows[8],"MADF ",5));
  if(!NUWA_BANNER_VERBOSE)
    assert(!strcmp(rows[9],"DSV bbd=71 sb=25:RUN mcm=44:RUN mad=-") &&
           !strncmp(rows[10],"ARK ",4));
  fixture_cr_full=1; n=compact(rows,11,79);
  assert(!strcmp(rows[7],"CR n=1 sz=300 f=SpringBo sb=300/12") &&
         !strcmp(rows[4],"D2 wr=123456 er=0") &&
         !strcmp(rows[5],"PIX so=7 bk=2") && !strcmp(rows[6],"CPU n=1 UCRT p=1/1 e=0"));
  assert(!strncmp(rows[0],"EXIT ",5) && !strncmp(rows[1],"XP ",3) &&
         !strncmp(rows[2],"XR ",3) && !strncmp(rows[3],"SBW ",4));
  if(!NUWA_BANNER_VERBOSE)
    assert(!strncmp(rows[8],"MADF ",5) && !strncmp(rows[9],"DSV ",4) &&
           !strncmp(rows[10],"ARK ",4));
  fixture_cr_full=0;
  fixture_ucrt_reverify=1; compact(rows,11,79);
  assert(!strcmp(rows[6],"CPU n=1 UCRT rv=mismatch"));
  fixture_ucrt_reverify=0;
  fixture_stale=fixture_missing=1; compact(rows,11,79);
  assert(!strcmp(rows[8],"MADF -") && strstr(rows[3],"chain=12 stale"));
  fixture_stale=fixture_missing=0;
  fixture_mismatch=fixture_sgd_error=1; compact(rows,11,79);
  char auxiliary[120];
  bp_compact_sgd(auxiliary);
  assert(!strcmp(auxiliary,"SGD hit=32/34 ucrt=e5 err=13"));
  bp_compact_dsv(auxiliary);
  assert(!strcmp(auxiliary,"DSV bbd=71 sb=25 mcm=44 mad=-"));
  if(!NUWA_BANNER_VERBOSE) assert(!strcmp(rows[9],auxiliary));
  fixture_mismatch=fixture_sgd_error=0;
  n=compact(rows,2,39);
  assert(n==2 && !strcmp(rows[1],"SBW trunc"));
  display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(rows,n,1,39,n+1);
  assert(painted==2 && nuwa_wc_banner_visible && !strcmp(painted_rows[1],"SBW trunc"));

  for(unsigned i=1;i<=8;++i) {
    add_exit(100+i,"mobileactivationd",5,1,1);
    n=compact(rows,11,79);
    char expected[16]; snprintf(expected,sizeof(expected),"xN=%u",i);
    assert(n==(NUWA_BANNER_VERBOSE?9u:11u) && strstr(rows[0],expected) && !strstr(rows[0],"+"));
    assert(strstr(rows[1],"pc=0000000012345678") &&
           strstr(rows[2],"b=0000000010000000"));
  }
  add_exit(200,"other",6,1,0); compact(rows,11,79);
  assert(strstr(rows[0],"p200 other") && strstr(rows[1],"p200") &&
         !strcmp(rows[2],"XR -") && strstr(rows[0],"other=1"));
  add_exit(201,"third",5,0,1); compact(rows,11,79);
  assert(strstr(rows[0],"third") && !strcmp(rows[1],"XP -") &&
         strstr(rows[2],"p201") && strstr(rows[0],"other=2"));
  add_exit(202,"fourth",5,1,1); compact(rows,11,79);
  assert(strstr(rows[0],"fourth") && strstr(rows[0],"other=3"));
  add_exit(203,"fifth",5,1,1); compact(rows,11,79);
  assert(strstr(rows[0],"fifth") && strstr(rows[0],"other=3+"));
  for(unsigned budget=1;budget<=11;++budget) {
    n=compact(rows,budget,79);
    unsigned slot=budget<4?budget-1:3;
    unsigned expected=NUWA_BANNER_VERBOSE && budget>9?9:budget;
    assert(n==expected && n+1<=12 && !strncmp(rows[slot],"SBW ",4));
    test_cap(budget);
    if(budget>=2) assert(!strncmp(rows[0],"EXIT ",5));
    if(budget>=3) assert(!strncmp(rows[1],"XP ",3));
    if(budget>=4) assert(!strncmp(rows[2],"XR ",3));
    display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
    run_paint(rows,n,slot,79,n+1);
    assert(painted==n && nuwa_wc_banner_visible &&
           !strncmp(painted_rows[slot],"SBW ",4));
  }
  n=compact(rows,2,79);
  assert(n==2 && strstr(rows[0],"other=3+") && !strncmp(rows[1],"SBW ",4));
  display.yield_requested=painted=nuwa_wc_banner_visible=0; stop_after=1;
  run_paint(rows,n,1,79,n+1);
  assert(painted==1 && !nuwa_wc_banner_visible);
  display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(rows,n,1,79,n+1);
  assert(painted==2 && nuwa_wc_banner_visible && !strncmp(painted_rows[1],"SBW ",4));
  fixture_no_wait=1;
  n=compact(rows,1,5);
  assert(n==1 && !strcmp(rows[0],"SBW -"));
  display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(rows,n,0,5,1);
  assert(painted==1 && painted_y[0]==0 && nuwa_wc_banner_visible &&
         !strcmp(painted_rows[0],"SBW -"));
  display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(rows,n,0,5,2);
  assert(painted==1 && painted_y[0]==1 && nuwa_wc_banner_visible);
  fixture_no_wait=0;

  reset_exits();
  for(unsigned i=0;i<5;++i) add_exit(300+i,"missed",5,1,1);
  compact(rows,11,79); assert(strstr(rows[0],"xN=3+"));
  add_exit(305,"missed",5,1,1); compact(rows,11,79);
  assert(strstr(rows[0],"xN=4+"));
  add_exit(400,"term only",15,1,1); compact(rows,11,79);
  assert(strstr(rows[0],"p305 missed") && strstr(rows[1],"p305") &&
         strstr(rows[2],"p305") && strstr(rows[0],"other=1+"));
  add_exit(401,"term other",15,1,1); compact(rows,11,79);
  assert(strstr(rows[0],"other=2+"));
  add_exit(402,"term third",15,1,1); compact(rows,11,79);
  add_exit(403,"term fourth",15,1,1); compact(rows,11,79);
  assert(!strcmp(rows[1],"XP -") && !strcmp(rows[2],"XR -"));
  char maximum[120];
  bp_exit_format(maximum,"p4294967295 alpha status=ffffffff sig=127",
                 UINT32_MAX,1,3,60);
  assert(strlen(maximum)<=60 && strstr(maximum,"xN=4294967295+") &&
         strstr(maximum,"other=3+"));
  for(unsigned cols=5;cols<=119;++cols) compact(rows,11,cols);

  test_verbose();
  display.yield_requested=1; painted=stop_after=nuwa_wc_banner_visible=0;
  n=compact(rows,4,79);
  run_paint(rows,n,3,79,n+1); assert(!painted && !nuwa_wc_banner_visible);
  display.yield_requested=0; painted=nuwa_wc_banner_visible=0; stop_after=3;
  run_paint(rows,n,3,79,n+1); assert(painted==3 && !nuwa_wc_banner_visible);
  display.yield_requested=painted=nuwa_wc_banner_visible=0; stop_after=4;
  run_paint(rows,n,3,79,n+1); assert(painted==4 && nuwa_wc_banner_visible);
  geometry_admitted=0;
  test_geometry(0,480); test_geometry(12,24);
  assert(!geometry_admitted);
  for(unsigned fit=1;fit<=80;++fit) test_geometry(fit,480);
  assert(geometry_admitted==80);
  test_title(79); test_title(40);
  puts("reserved SBW: full groups, budgets 1..11, yield and 12-row cap self-checked");
  return 0;
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--write-renderer", type=Path)
    args = parser.parse_args()
    old, new = renderer()
    assert old.count(SBTH_PAINT) == new.count(SBTH_PAINT) == 1
    assert old.count(V1_ROWS) == new.count(V1_ROWS) == 1
    assert b"line(4u+i,rows[i]" in new and b"line(9,b" in new
    assert b"bp_safe_rows(&display)" in new and b"bp_row_y(&display,48u+i)" in new
    monitor = new[new.index(b"static void process_monitor("):new.index(
        b"static void touch_monitor(", new.index(b"static void process_monitor("))]
    assert monitor.count(b"nuwa_madf_worker();") == monitor.count(b"nuwa_sbu_worker();") == 1
    assert b"boot_process_capture();\n    nuwa_madf_worker();\n    nuwa_sbu_worker();" in monitor
    assert b"bp_shot_" not in new and b'"SHOT' not in new
    for name in (b'"EXIT', b'"XR', b'"XP ', b'"PROC', b'"PIX', b'"SCHED', b'"GPU%u'):
        assert name in new, name
    exit_start = b"void boot_progress_exit(int pid,const char *name,int status,unsigned ns,uint64_t code) {"
    exit_end = b"// The log's [spawn] section"
    assert old[old.index(exit_start):old.index(exit_end)] == new[new.index(exit_start):new.index(exit_end)]
    assert b"NUWA_BANNER_VERBOSE?budget-priority:0" in new
    assert b"if(NUWA_BANNER_VERBOSE)" in new
    assert b"(now-banner_second<2 && now/3==banner_second/3)" in new
    assert b"signature+=(now/3)*153079ULL;" in new
    assert b"i<cr_start || i>=cr_start+cr || bp_cr_check_yield(i-cr_start,cr)" in new
    start = new.index(b"static unsigned bp_banner_select(")
    end = new.index(b"\n}\n", start) + 3
    banner = new.index(b"static void crash_banner(")
    geom_start = new.index(b"  unsigned cols=", banner)
    geom_end = new.index(b"  char rows[64][120];", geom_start)
    head_start = new.index(b"  char head[120];", banner)
    head_end = new.index(b"  if(title_rows) {", head_start)
    helper_start = new.index(b"static void bp_wc_note_paint(")
    helper_end = new.index(b"\n}\n", helper_start) + 3
    bk_start = new.index(b"static unsigned bp_bk_row(")
    bk_end = new.index(b"\n}\n", bk_start) + 3
    cli_start = new.index(b"static unsigned bp_cli_row(")
    cli_end = new.index(b"\n}\n", cli_start) + 3
    paint = b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);\n"
    assert paint + b"    bp_wc_note_paint(i,sbw_slot);" in new
    assert new.index(b"bp_cr_check_yield(i-cr_start,cr)", banner) < new.index(paint, banner)
    loop_start = new.index(b"  for(unsigned i=0;i<n;++i) {", new.index(
        b"  boot_progress_banner_rows=n+title_rows;", head_end))
    loop_end = new.index(b"\n  }\n}", loop_start) + len(b"\n  }")
    paint_test = (b"static void run_paint(char rows[][120],unsigned n,unsigned sbw_slot,unsigned cols,unsigned fit) {\n"
                  b"  unsigned cr_start=n,cr=0;\n" +
                  new[loop_start:loop_end] + b"\n}\n")
    assert b"  if(fit<n+title_rows)return;" in new[banner:head_start]
    geometry = (b"static void test_geometry(unsigned input,unsigned width) {\n"
                b"  struct mock_display display={.width=width,.scale=1,.fit=input};\n" +
                new[geom_start:geom_end] +
                b"  ++geometry_admitted;\n"
                b"  unsigned expected=input/2>2?input/2-2:0;\n"
                b"  if(!expected)expected=1;\n"
                b"  if(expected>11)expected=11;\n"
                b"  assert(input && fit==input && cols==80 && budget==expected);\n"
                b"  assert(title_rows==(input>1) && fit>=budget+title_rows);\n"
                b"  assert(fit-budget-title_rows<fit && budget+title_rows<=12);\n}\n")
    title = (b"static void test_title(unsigned cols) {\n"
              b"  unsigned now=1,crashes=2,failed=3,n=0; char rows[1][120]={{0}};\n" +
              new[head_start:head_end] +
              b'  assert(!strcmp(head,"UniXNU t=1s crashes=2 exits=3"));\n}\n')
    cap_start = new.index(b"  n=priority+bp_banner_select(", banner)
    cap_end = new.index(b"  // Existing diagnostic rows own", cap_start)
    cap_test = (b"static void test_cap(unsigned budget) {\n"
                b"  char rows[64][120]={{0}};\n"
                b"  unsigned priority=NUWA_BANNER_VERBOSE && budget>9?9:budget,n=priority+20;\n"
                b'  for(unsigned i=priority;i<n;++i) snprintf(rows[i],120,"SB fixture");\n' +
                new[cap_start:cap_end] +
                b"  assert(n==budget && n+1<=12 && cr_start==n && !cr);\n"
                b'  if(NUWA_BANNER_VERBOSE && budget>9) assert(!strcmp(rows[priority],"SB fixture"));\n}\n')
    exit_logic_start = new.index(b"  bp_exit_update(failed,exit_records.failures);", banner)
    exit_logic_end = new.index(b"  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);", exit_logic_start)
    verbose_start = new.index(b"  if(NUWA_BANNER_VERBOSE) {", exit_logic_end)
    verbose_end = new.index(b"  // PROC keeps only", verbose_start)
    verbose_test = (b"static void test_verbose(void) {\n"
                    b"  char rows[64][120]; unsigned n=0,cols=79,now=10;\n" +
                    new[verbose_start:verbose_end] +
                    b'  strcpy(rows[n++],"PIX bk=1"); strcpy(rows[n++],"PIX+ w=1");\n'
                    b'  strcpy(rows[n++],"PROC n=1"); strcpy(rows[n++],"SCHED n=1");\n'
                    b'  strcpy(rows[n++],"GPU1 a"); strcpy(rows[n++],"GPU2 b");\n'
                    b'  n=bp_banner_select(rows,n,NUWA_BANNER_VERBOSE?24:0);\n'
                    b'  if(!NUWA_BANNER_VERBOSE) { assert(n==0); return; }\n'
                    b'  const char *need[]={"SB ","SBW1 ","SBU0 ","SBF ","SBT ",'
                    b'"CLI ","BK ","SGM ","SGT ","MCM ","UFS ","PIX ","PIX+",'
                    b'"PROC ","SCHED ","GPU1 ","GPU2 "};\n'
                    b'  for(unsigned i=0;i<sizeof(need)/sizeof(need[0]);++i) {\n'
                    b'    unsigned found=0;\n'
                    b'    for(unsigned j=0;j<n;++j) if(!strncmp(rows[j],need[i],strlen(need[i]))) found=1;\n'
                    b'    assert(found);\n  }\n}\n')
    code = (C_PRELUDE.encode() + COMPACT + new[helper_start:helper_end] + PRIORITY +
             new[start:end] + geometry + title + paint_test + verbose_test + cap_test +
             C_PROGRAM.encode() + PREFIX + new[exit_logic_start:exit_logic_end] + C_END.encode())
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-renderer-") as tmp:
        source, exe = Path(tmp) / "renderer.c", Path(tmp) / "renderer"
        source.write_bytes(code)
        for verbose in (0, 1):
            subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                            "-Werror", f"-DNUWA_BANNER_VERBOSE={verbose}",
                            "-I", str(ROOT / "package/boot-progress"),
                            str(source), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
        header = margin_display_header((ROOT / "out/nuwa-cfx-r35l-copy-20261128/BootProgressDisplay.h").read_bytes())
        header_start = header.index(b"#ifndef BP_MARGIN_ROWS\n")
        header_end = header.index(b"static void bp_clear(", header_start)
        px_start = new.index(b"static void px_text(unsigned x0")
        px_end = new.index(b"\n}\n", px_start) + 3
        pixels = b"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct bp_display { uintptr_t frame; unsigned width,height,stride,scale,yield_requested; };
static struct bp_display display;
static uint64_t font[95];
volatile uint32_t nuwa_wc_banner_visible;
static int bp_cr_check_yield(unsigned row,unsigned count) { (void)row; (void)count; return 1; }
""" + header[header_start:header_end] + new[px_start:px_end] + new[helper_start:helper_end] + paint_test + b"""
int main(void) {
  enum { WIDTH=79*6, HEIGHT=(8+6)*14 };
  static uint32_t fb[WIDTH*HEIGHT];
  char rows[2][120]={"EXIT p42 alpha other=3","SBW -"};
  display=(struct bp_display){.frame=(uintptr_t)fb,.width=WIDTH,.height=HEIGHT,
    .stride=WIDTH*4,.scale=1};
  font['S'-32]=1ull<<32;
  unsigned y=bp_row_y(&display,7);
  display.yield_requested=1;
  run_paint(rows,2,1,79,8);
  assert(!nuwa_wc_banner_visible && !fb[y*WIDTH]);
  display.yield_requested=0;
  run_paint(rows,2,1,79,8);
  assert(nuwa_wc_banner_visible && fb[y*WIDTH]==0xffb4bcc6);
  memset(fb,0,sizeof(fb));
  nuwa_wc_banner_visible=0;
  display.width=5*6;
  display.height=(1+6)*14;
  y=bp_row_y(&display,0);
  run_paint(rows+1,1,0,5,1);
  assert(nuwa_wc_banner_visible && fb[y*WIDTH]==0xffb4bcc6);
  puts("reserved SBW actual pixel stores: budget 2 and one safe row self-checked");
  return 0;
}
"""
        pixel_src, pixel_exe = Path(tmp) / "pixels.c", Path(tmp) / "pixels"
        pixel_src.write_bytes(pixels)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", str(pixel_src), "-o", str(pixel_exe)], check=True)
        subprocess.run([str(pixel_exe)], check=True)
        worker = runpy.run_path(str(ROOT / "tests/test-nuwa-waitchain.py"))["C"]
        worker = worker[:worker.index("static void test_thread_census(void) {")]
        bridge = worker.encode() + b"""
static struct { unsigned yield_requested; } display;
static unsigned painted;
static unsigned bp_row_y(const void *display,unsigned row) { (void)display; return row; }
static int bp_cr_check_yield(unsigned row,unsigned count) { (void)row; (void)count; return 1; }
static void px_text(unsigned x,unsigned y,const char *row,unsigned cols,unsigned fg,unsigned bg) {
  (void)x; (void)y; (void)row; (void)cols; (void)fg; (void)bg; ++painted;
}
""" + new[helper_start:helper_end] + paint_test + b"""
int main(void) {
  char rows[2][120]={"EXIT p42 alpha other=3","SBW pending"};
  reset_worker(); init_proc(0,26,1001,"SpringBoard");
  now=1000000000ull;
  nuwa_wc_worker(26);
  assert(!nuwa_wc_started && !find_calls && !nuwa_wc_banner_visible);
  display.yield_requested=1;
  run_paint(rows,2,1,79,3);
  nuwa_wc_worker(26);
  assert(!painted && !nuwa_wc_started && !find_calls && !nuwa_wc_banner_visible);
  display.yield_requested=0;
  run_paint(rows,2,1,79,3);
  assert(painted==2 && nuwa_wc_banner_visible);
  nuwa_wc_worker(26);
  assert(nuwa_wc_started && find_calls && core.enabled==WC_ACTIVE && !refs);
  puts("narrow SBW paint opens real waitchain worker gate self-checked");
  return 0;
}
"""
        bridge_src, bridge_exe = Path(tmp) / "bridge.c", Path(tmp) / "bridge"
        bridge_src.write_bytes(bridge)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-function",
                        "-I", str(ROOT / "package/nuwa-waitchain"), str(bridge_src),
                        "-o", str(bridge_exe)], check=True)
        subprocess.run([str(bridge_exe)], check=True)
        bk = Path(tmp) / "bk.c"
        bk.write_bytes(b"""#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "NuwaPixelSig.h"
struct nuwa_pix_state nuwa_pix_state;
struct nuwa_cli_state nuwa_cli_state;
static void absolutetime_to_nanoseconds(uint64_t ticks,uint64_t *ns) { *ns=ticks; }
""" + new[bk_start:bk_end] + new[cli_start:cli_end] + b"""
int main(void) {
  char row[120]; unsigned char black[4]={0};
  struct nuwa_pix_signature missing={0},before={0},after={0};
  uint32_t frame[1]={0xff123456};
  assert(nuwa_pix_scanout(frame,sizeof frame,4,1,1,&before));
  frame[0]=0xff000000;
  assert(nuwa_pix_scanout(frame,sizeof frame,4,1,1,&after));
  assert(!bp_bk_row(row,79,0));
  nuwa_pix_blank(&nuwa_pix_state,1000000000ull,&missing,&missing);
  assert(bp_bk_row(row,79,0)==1 && strstr(row,"BK #1 t=1s so=0") &&
         strstr(row,"crc=?>? nz=?/? uc=?/?") && strstr(row,"bkn=? cli=? drop=0"));
  nuwa_pix_surface(&nuwa_pix_state,black,4,1,1,4,0x42475241,0,2000000000ull);
  nuwa_pix_blank(&nuwa_pix_state,3000000000ull,&before,&after);
  assert(bp_bk_row(row,79,0)==1 && strstr(row,"BK #2 t=3s so=1+so") &&
         strstr(row," nz=1/0") && strstr(row,"drop=0") &&
         strstr(row,"crc=") && !strstr(row,"crc=?>?"));
  assert(bp_bk_row(row,119,0)==1 && strstr(row," nz=1/0 uc=1/1"));
  assert(bp_bk_row(row,79,2)==1 && strstr(row,"BK #1 t=1s"));
  assert(bp_bk_row(row,12,0)==1 && !strcmp(row,"BK trunc"));
  for(unsigned i=0;i<8;++i) nuwa_pix_blank(&nuwa_pix_state,4000000000ull+i,&before,&after);
  assert(bp_bk_row(row,79,0)==1 && strstr(row,"bks=10+"));
  assert(nuwa_pix_try_acquire(&nuwa_pix_state));
  nuwa_pix_blank(&nuwa_pix_state,9000000000ull,&before,&after);
  nuwa_pix_release(&nuwa_pix_state);
  assert(bp_bk_row(row,79,0)==1 && strstr(row,"drop=1"));
  memset(&nuwa_pix_state,0,sizeof nuwa_pix_state);
  assert(nuwa_pix_try_acquire(&nuwa_pix_state));
  nuwa_pix_surface(&nuwa_pix_state,black,4,1,1,4,0x42475241,0,1);
  nuwa_pix_release(&nuwa_pix_state);
  assert(bp_bk_row(row,79,0)==1 && !strcmp(row,"BK drop=1 sample=?"));
  __atomic_store_n(&nuwa_pix_state.drop_inexact,1,__ATOMIC_RELAXED);
  assert(bp_bk_row(row,79,0)==1 && !strcmp(row,"BK drop=1+ sample=?"));
  assert(bp_cli_row(row,79) && !strcmp(row,"CLI n=0"));
  nuwa_cli_record_open(&nuwa_cli_state,71,"backboardd");
  assert(bp_cli_row(row,79) && strstr(row,"c0/k1:p71(backboardd)") &&
         strstr(row,"so=? bk=?"));
  nuwa_cli_record_open(&nuwa_cli_state,0,"");
  assert(bp_cli_row(row,119) && strstr(row,"c1/k2:p? so=? bk=?"));
  for(unsigned i=0;i<9;++i) nuwa_cli_record_open(&nuwa_cli_state,100+i,"other");
  assert(bp_cli_row(row,79) && strstr(row,"CLI n=11") && strstr(row," +"));
  __atomic_store_n(&nuwa_cli_state.lost,1,__ATOMIC_RELAXED);
  assert(bp_cli_row(row,79) && strstr(row,"CLI n=11+"));
  assert(bp_cli_row(row,9) && strlen(row)<=9);
  return 0;
}
""")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-I", str(ROOT / "package"), str(bk), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)
    if args.write_renderer:
        args.write_renderer.write_bytes(new)
    print("wait-chain renderer: grouped exits, fixed XP/XR, compact rows, widths and budgets")


if __name__ == "__main__":
    main()
