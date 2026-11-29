#!/usr/bin/env python3
"""Generate the actual opt-in renderer and test its banner priority and bounds."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from generate_r35_display_diag import generate, data_persist_row, replace_once  # noqa: E402
from generate_nuwa_postevent import generate as postevent, SBTH_PAINT, V1_ROWS  # noqa: E402
from generate_nuwa_crashcap import generate_banner  # noqa: E402
from generate_nuwa_waitchain import generate as waitchain, PREFIX, PRIORITY  # noqa: E402


def renderer():
    base = ROOT / "out/nuwa-cfx-r35l-copy-20261128/BootProgress.c"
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
#define BP_COLS 120
volatile uint32_t nuwa_wc_banner_visible;
static void bp_v1_rows(char rows[3][BP_COLS]) {
  strcpy(rows[0],"D1"); strcpy(rows[1],"D2"); strcpy(rows[2],"D3");
}
static void bp_rg_row(char *s, size_t n) { snprintf(s,n,"RG active"); }
static unsigned nuwa_waitchain_rows(char (*rows)[120], unsigned cap, unsigned cols) {
  assert(cols <= 119);
  if (cap < 4) { strcpy(rows[0],"SBW trunc"); return 1; }
  strcpy(rows[0],"SBW 25 RECV"); strcpy(rows[1],"SBW1 >48");
  strcpy(rows[2],"SBW2 >51"); strcpy(rows[3],"SBW! t=1"); return 4;
}
static unsigned nuwa_madf_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now; strcpy(row,"MADF p112 W pc=123 0:456"); return 1;
}
static unsigned nuwa_sbu_rows(char (*rows)[120],unsigned cap,unsigned cols,unsigned now) {
  (void)cols; (void)now;
  if(!cap)return 0;
  strcpy(rows[0],"SBU0 n=12 chain=12 img=? 0:123 1:456");
  if(cap<2)return 1;
  strcpy(rows[1],"SBU1 n=12 6:abc 7:def"); return 2;
}
static unsigned nuwa_sbf_row(char *row,unsigned cols) {
  (void)cols; strcpy(row,"SBF pc=123 lr=456 fp=789 img=? chain=?"); return 1;
}
static unsigned nuwa_sbt_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now; strcpy(row,"SBT n=1 t0=R pc=123"); return 1;
}
static unsigned bp_cli_row(char *row,unsigned cols) {
  (void)cols; strcpy(row,"CLI n=1 [c0/k1:p71(backboardd) so=? bk=?]"); return 1;
}
unsigned nuwa_dsv_row(char *,size_t) __attribute__((weak));
unsigned nuwa_dsv_row(char *row,size_t size) {
  snprintf(row,size,"DSV bbd=71 sb=25 mcm=44 mad=-"); return 1;
}
static unsigned bp_bk_row(char *row,unsigned cols,unsigned now) {
  (void)cols; (void)now;
  strcpy(row,"BK #1 t=2s so=3 crc=?>? nz=?/? uc=?/? bks=1 bkn=? cli=? drop=0"); return 1;
}
volatile uint32_t nuwa_container_ready __attribute__((weak)) = 1;
unsigned nuwa_ucrt_row(char *,size_t) __attribute__((weak));
unsigned nuwa_ucrt_row(char *row,size_t size) {
  snprintf(row,size,"UCRT uuid=12345678 plist=1/1 act=mk err=0"); return 1;
}
unsigned nuwa_container_snapshot_row(unsigned, char *) __attribute__((weak));
unsigned nuwa_container_snapshot_row(unsigned i, char *row) {
  static const char *const values[]={"SGM hit=32/34","miss a=2 c=2",
                                    "SGT ucrt=1","SGD tot=34 ext=1"};
  strcpy(row,values[i]); return 1;
}
unsigned nuwa_mcm_row(char *,size_t) __attribute__((weak));
unsigned nuwa_mcm_row(char *row,size_t size) {
  snprintf(row,size,"MCM 44:RUN"); return 1;
}
unsigned nuwa_ufs_neon_rows(char (*)[120], unsigned) __attribute__((weak));
unsigned nuwa_ufs_neon_rows(char (*rows)[120], unsigned cap) {
  if (!cap) return 0;
  strcpy(rows[0],"UFS live"); return 1;
}
struct mock_display { unsigned width, scale, fit, yield_requested; };
static struct mock_display display;
static unsigned painted, stop_after;
static unsigned bp_safe_rows(const struct mock_display *d) { return d->fit; }
static unsigned bp_row_y(const struct mock_display *d, unsigned row) { (void)d; return row; }
static int bp_cr_check_yield(unsigned i,unsigned n) { (void)i; (void)n; return 1; }
static void px_text(unsigned x,unsigned y,const char *row,unsigned cols,unsigned fg,unsigned bg) {
  (void)x; (void)y; (void)cols; (void)fg; (void)bg;
  if(!strncmp(row,"SBW ",4)) assert(!nuwa_wc_banner_visible);
  ++painted;
  if(stop_after && painted==stop_after) display.yield_requested=1;
}
"""
C_PROGRAM = r"""
static void test(unsigned budget) {
  unsigned cols=79,now=10;
"""
C_END = r"""
  assert(n<=64 && priority<=budget);
  static const char *const prefix[]={"D1","D2","D3","RG active"};
  for(unsigned i=0;i<priority && i<4;++i) assert(!strcmp(rows[i],prefix[i]));
  if (budget==5) assert(!strcmp(rows[4],"SBW trunc"));
  if (budget>=8) assert(!strcmp(rows[4],"SBW 25 RECV") && !strcmp(rows[7],"SBW! t=1"));
  static const char *const snapshot[]={"MADF p112 W pc=123 0:456",
                                      "SBU0 n=12 chain=12 img=? 0:123 1:456",
                                      "SBU1 n=12 6:abc 7:def",
                                      "SBF pc=123 lr=456 fp=789 img=? chain=?",
                                      "SBT n=1 t0=R pc=123",
                                      "CLI n=1 [c0/k1:p71(backboardd) so=? bk=?]",
                                      "DSV bbd=71 sb=25 mcm=44 mad=-",
                                      "BK #1 t=2s so=3 crc=?>? nz=?/? uc=?/? bks=1 bkn=? cli=? drop=0",
                                      "SGM hit=32/34","miss a=2 c=2",
                                       "SGT ucrt=1","SGD tot=34 ext=1","MCM 44:RUN"};
  for(unsigned i=8;i<priority && i<21;++i) assert(!strcmp(rows[i],snapshot[i-8]));
  assert(sgd_omitted == (budget<20));
  for(unsigned i=0;i<priority;++i) assert(strlen(rows[i])<BP_COLS);
  strcpy(rows[n++],"SB 25:RUN");
  strcpy(rows[n++],"PROC n=8");
  strcpy(rows[n++],"PIX bk=1");
  strcpy(rows[n++],"GPU1 state");
  strcpy(rows[n++],"GPU2 state");
  strcpy(rows[n++],"EXIT failure");
  strcpy(rows[n++],"XR p1");
  strcpy(rows[n++],"XP p1");
  strcpy(rows[n++],"SCHED n=1");
  n=priority+bp_banner_select(rows+priority,n-priority,budget-priority);
  assert(n<=budget);
  if(budget==32) {
    static const char *const required[]={"SB ","PROC","PIX","GPU1 ","GPU2 ","EXIT","XR ","XP ","SCHED","UCRT"};
    for(unsigned i=0;i<sizeof(required)/sizeof(required[0]);++i) {
      unsigned found=0;
      for(unsigned j=priority;j<n;++j) if(!strncmp(rows[j],required[i],strlen(required[i]))) found=1;
      assert(found);
    }
  }
}
int main(void) {
  display.yield_requested=1; painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(); assert(!painted && !nuwa_wc_banner_visible);
  display.yield_requested=0; painted=nuwa_wc_banner_visible=0; stop_after=4;
  run_paint(); assert(painted==4 && !nuwa_wc_banner_visible);
  display.yield_requested=painted=stop_after=nuwa_wc_banner_visible=0;
  run_paint(); assert(painted==5 && nuwa_wc_banner_visible);
  nuwa_wc_banner_visible=0;
  bp_wc_note_paint("SBW pending",5,79);
  bp_wc_note_paint("SBW trunc",6,79);
  bp_wc_note_paint("SBW pending",6,39);
  bp_wc_note_paint("SGM hit=34/34",6,79);
  assert(!nuwa_wc_banner_visible);
  bp_wc_note_paint("SBW pending",6,40);
  assert(nuwa_wc_banner_visible);
  for(unsigned budget=0;budget<=24;++budget) test(budget);
  test(32);
  for(unsigned fit=0;fit<=80;++fit) test_geometry(fit);
  for(unsigned budget=0;budget<=24;++budget) {
    for(unsigned omitted=0;omitted<=1;++omitted) {
      test_title(budget,9,omitted);
      test_title(budget,10,omitted);
      test_title(budget,14,omitted);
      test_title(budget,79,omitted);
    }
  }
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
    assert b"i<cr_start || i>=cr_start+cr || bp_cr_check_yield(i-cr_start,cr)" in new
    start = new.index(b"static unsigned bp_banner_select(")
    end = new.index(b"\n}\n", start) + 3
    banner = new.index(b"static void crash_banner(")
    geom_start = new.index(b"  unsigned cols=", banner)
    geom_end = new.index(b"  char rows[64][120];", geom_start)
    head_start = new.index(b"  char head[120];", banner)
    head_end = new.index(b"  px_text(0,title,head,cols", head_start)
    helper_start = new.index(b"static void bp_wc_note_paint(")
    helper_end = new.index(b"\n}\n", helper_start) + 3
    bk_start = new.index(b"static unsigned bp_bk_row(")
    bk_end = new.index(b"\n}\n", bk_start) + 3
    cli_start = new.index(b"static unsigned bp_cli_row(")
    cli_end = new.index(b"\n}\n", cli_start) + 3
    paint = b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);\n"
    assert paint + b"    bp_wc_note_paint(r,budget,cols);" in new
    assert new.index(b"bp_cr_check_yield(i-cr_start,cr)", banner) < new.index(paint, banner)
    loop_start = new.index(b"  for(unsigned i=0;i<n;++i) {", new.index(
        b"  boot_progress_banner_rows=n+1;", head_end))
    loop_end = new.index(b"\n  }\n}", loop_start) + len(b"\n  }")
    paint_test = (b"static void run_paint(void) {\n"
                  b'  char rows[5][120]={"D1","D2","D3","RG","SBW pending"};\n'
                  b"  unsigned n=5,fit=20,budget=6,cols=79,cr_start=5,cr=0;\n" +
                  new[loop_start:loop_end] + b"\n}\n")
    assert b"  if(fit<n+1)return;" in new[banner:head_start]
    geometry = (b"static void test_geometry(unsigned input) {\n"
                b"  struct mock_display display={.width=480,.scale=1,.fit=input};\n" +
                new[geom_start:geom_end] +
                b"  unsigned expected=input/2>2?input/2-2:0;\n"
                b"  if(expected>24)expected=24;\n"
                b"  assert(input && fit==input && cols==80 && budget==expected);\n"
                b"  unsigned n=budget<4?budget:4;\n"
                b"  assert(fit>=n+1 && fit-n-1<fit);\n}\n")
    title = (b"static void test_title(unsigned budget,unsigned cols,unsigned sgd_omitted) {\n"
              b"  unsigned now=1,crashes=2,failed=3;\n" + new[head_start:head_end] +
              b'  if(budget<5 || cols<10) assert(!strcmp(head,sgd_omitted && cols>=14 ? "SBW trunc SGD-" : "SBW trunc"));\n'
              b'  else if(sgd_omitted) assert(!strcmp(head,"SGD-"));\n'
              b'  else assert(strstr(head,"UniXNU live diagnostics"));\n}\n')
    code = (C_PRELUDE.encode() + new[helper_start:helper_end] + PRIORITY +
            new[start:end] + geometry + title + paint_test +
            C_PROGRAM.encode() + PREFIX + C_END.encode())
    with tempfile.TemporaryDirectory(prefix="nuwa-waitchain-renderer-") as tmp:
        source, exe = Path(tmp) / "renderer.c", Path(tmp) / "renderer"
        source.write_bytes(code)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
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
    print("wait-chain renderer: priorities, budgets 0..24, short-title truncation, preserved page geometry")


if __name__ == "__main__":
    main()
