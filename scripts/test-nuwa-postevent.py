#!/usr/bin/env python3
"""Compile/execute and disassemble the post-event diagnostic code.

This is a host test, not a device or kernel-runtime claim.  It extracts the
actual generated functions from the candidate renderer and the actual
SpringBoard sampler from nuwa_systemos.c, compiles them with small stubs, and
executes them.  It then disassembles the linked native-with-stabs.macho to
confirm the critical calls survived optimisation and their order.

Covered:
  * DATA0 is emitted on page row 7 through line(), not row 0 (line() drops 0);
    disposable counters and trial label are checked, and non-disposable builds
    link without those counters or their fields.
  * the live banner's SB row renders never / gone / <pid>:<state> from the
    same packed word the panic-safe summary reads.
  * the deleted DSP/SC/SVC/PEER/LOAD/TIMER/UFS-L/NEON-HC..PL rows are absent and
    the kept rows (PROC n/SB, PIX, UFS TIME, DATA, S, amfi/SYSOS/PID1) remain.
  * page, banner, self-test, SBTH and critical paint use the same configurable
    vertical margins; critical pixels also stay above y = height/8.
  * an unmatched parent prints pp=?; a matched parent prints pp=<n>.
  * the SpringBoard sample publishes one packed word, so a concurrent reader
    never sees seen=1/live=0 while the walk is still in progress.
  * linked _proc_prepareexit calls capture before sync and paint after sync,
    and _boot_progress_critical_paint calls px_text twice without refresh().
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from generate_nuwa_postevent import SBTH_PAINT, V1_ROWS, generate as generate_postevent
from generate_r35_display_diag import (generate as generate_display, margin_compact_recipe,
                                       margin_display_header)

ROOT = Path(__file__).resolve().parents[1]

XP_STUB = """\
typedef struct { uint64_t pc; } arm_saved_state_t;
struct xp_task { uint64_t mach_header_vm_address; };
static struct xp_task xp_task = { 0x100012340ULL };
static arm_saved_state_t xp_saved = { 0x123456789abcdef0ULL };
static int xp_missing;
static int proc_selfpid(void) { return 17; }
static int current_thread(void) { return 1; }
static struct xp_task *current_task(void) { return &xp_task; }
static const arm_saved_state_t *get_user_regs(int t) { (void)t; return xp_missing ? 0 : &xp_saved; }
static uint64_t get_saved_state_pc(const arm_saved_state_t *s) { return s->pc; }
"""


def check(label, ok, detail=""):
    print(f"{label:46} {'PASS' if ok else 'FAIL'} {detail}")
    if not ok:
        raise SystemExit("FAIL " + label)


def extract_between(text, start, end):
    at = text.index(start)
    stop = text.index(end, at)
    return text[at:stop]


def extract_braced(text, start):
    at = text.index(start)
    brace = text.index("{", at)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[at:i + 1]
    raise SystemExit("unterminated block: " + start)


def host_compile(cc, source, binary, include_dirs, extra=()):
    command = [cc, "-std=c11", "-O0", "-Wall", "-Wextra", "-Wno-unused-function",
               "-Wno-unused-variable", "-Wno-implicit-function-declaration",
               *sum((["-I", str(p)] for p in include_dirs), []), *extra,
               str(source), "-o", str(binary)]
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode:
        print(done.stdout[-4000:])
        raise SystemExit(f"host compile failed: {source}")
    return binary


def compile_and_run(cc, code, include_dirs, work, name, extra=()):
    src = work / (name + ".c")
    src.write_text(code)
    binary = work / name
    host_compile(cc, src, binary, include_dirs, extra)
    done = subprocess.run([str(binary)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(done.stdout.strip())
    return done.returncode


def test_data_row(renderer, cc, work, include_dirs):
    text = renderer.read_text()
    v1 = V1_ROWS.decode() in text
    neutral = "    char data[BP_COLS];" in text
    start = ("  {\n    char rows[3][BP_COLS]; bp_v1_rows(rows);"
             if v1 else "  {\n    char data[BP_COLS];" if neutral else
             "  {\n    char data[BP_COLS],full[BP_COLS];"
             if "  {\n    char data[BP_COLS],full[BP_COLS];" in text else
             "  {\n    char data[80],full[BP_COLS];")
    warning = "dur=?" if neutral else "FUA-EXP-nodur"
    block = extract_between(text, start,
                            "  __asm__ volatile(\"dsb sy\" ::: \"memory\");\n  last_draw=now;")
    has_suffix = "static void bp_fua_suffix(char *buf,size_t size) {" in text
    suffix = extract_braced(text, "static void bp_fua_suffix(char *buf,size_t size) {") \
        if has_suffix else ""
    harness = """\
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define BP_COLS 120
static unsigned calls, last_row;
static struct { unsigned yield_requested; } display;
static void bp_sbth_paint(int critical) { (void)critical; }
static char last_text[160];
static char displayed[9][160];
static char build_tag[32] = "data-trial";
static int mount_state = 2, post_ready = 0;
volatile uint32_t native_data_persist_state=4,native_data_persist_header=9;
volatile uint64_t native_data_persist_present=0,native_data_persist_writes=2,native_data_persist_errors=1;
const char *volatile nuwa_data_persist_open_why="legacy-v3";
volatile uint64_t nuwa_v1_write_failure=(4ull<<32)|1,nuwa_v1_write_failure_attached=(7ull<<32)|2;
volatile uint64_t nuwa_v1_ufs_write_failure=(5ull<<32)|(2ull<<24)|0x123456;
#if defined(NUWA_DISPOSABLE_DATA)
static volatile uint64_t nuwa_disposable_fua_requests = 7, nuwa_disposable_flushes = 3;
#endif
static void line(unsigned row, const char *s, uint32_t c) {
  (void)c; calls++; last_row = row; snprintf(last_text, sizeof last_text, "%s", s);
  if (row < 9) snprintf(displayed[row],sizeof displayed[row],"%s",s);
}
static int nuwa_data_mount_summary(char *b, size_t n) {
  snprintf(b, n, "DATA0 st=4 err=0 ro=0 dev=12345678 seed=1 first-attempt");
  return mount_state;
}
static int bp_post_ready(void) { return post_ready; }
static int bp_post_event_row(char *b, size_t n) { (void)b; (void)n; return 0; }
""" + suffix + (V1_ROWS.decode() if v1 else "") + """
static void run_data_block(void) {
""" + block + """
}
int main(void) {
  unsigned before = calls;
  mount_state = 2; post_ready = 0;
  run_data_block();
  if (!(calls > before && last_row == 7 && strstr(last_text, "DATA0") && strstr(last_text, "first-attempt")))
    return 1;
#if EXPECT_NEUTRAL
  if (strstr(last_text, "data-trial") || strlen(last_text) >= BP_COLS) return 9;
#endif
#if EXPECT_V1_ROWS
  if (!strstr(last_text, "dur=?") || strlen(last_text) > 80) return 12;
  if (!strstr(displayed[4], "D1 st=4 h=9 pres=0 why=legacy-v3") ||
      !strstr(displayed[5], "D2 wr=2 er=1 ufs=5:02:123456") ||
      !strstr(displayed[6], "D3 first=inactive/00000001 after=ufs-w/00000002"))
    return 6;
  nuwa_data_persist_open_why="legacy-disposable";
  native_data_persist_state=UINT32_MAX;
  native_data_persist_header=UINT32_MAX;
  native_data_persist_present=UINT64_MAX;
  native_data_persist_writes=UINT64_MAX;
  native_data_persist_errors=UINT64_MAX;
  char rows[3][BP_COLS]; bp_v1_rows(rows);
  if (!strstr(rows[0], "why=legacy-disposable") || !strstr(rows[1], "ufs=5:02:123456"))
    return 7;
  for (unsigned i=0;i<3;i++) if (strlen(rows[i]) > 80) return 8;
#endif
#if HAVE_FUA_SUFFIX && defined(NUWA_DISPOSABLE_DATA)
  if (!(strstr(last_text, "fua=7") && strstr(last_text, "flush=3")))
    return 3;
#else
  if (strstr(last_text, "fua=") || strstr(last_text, "flush=")) return 5;
#if !EXPECT_V1_ROWS
  if (strstr(last_text, "DURABILITY_WARNING")) return 5;
#endif
#endif
#if EXPECT_FUA_LABEL
  if (!strstr(last_text, "DURABILITY_WARNING"))
    return 4;
#if EXPECT_NEUTRAL
  if (strlen(last_text) > 80) return 11;
#endif
#endif
  before = calls; mount_state = 0; post_ready = 1;
  run_data_block();
  if (!(calls > before && last_row == 7 && strstr(last_text, "DATA0 not run")))
    return 2;
#if EXPECT_NEUTRAL
  if (strstr(last_text, "data-trial") || strstr(last_text, "V1-NODUR")) return 10;
#endif
#if EXPECT_V1_ROWS
  if (!strstr(last_text, "dur=?")) return 13;
#endif
  return 0;
}
"""
    harness = harness.replace("DURABILITY_WARNING", warning)
    common = ((["-DHAVE_FUA_SUFFIX=1"] if has_suffix else []) +
              (["-DEXPECT_V1_ROWS=1"] if v1 else []) +
              (["-DEXPECT_NEUTRAL=1"] if neutral else []))
    profiles = [] if v1 else [("disposable", ["-DNUWA_DISPOSABLE_DATA=1"])]
    if not v1 and "NUWA-FUA-TRIAL-20261127" in text:
        profiles.append(("fua_trial", ["-DNUWA_DISPOSABLE_DATA=1",
                                      "-DNUWA_FUA_TRIAL=1", "-DEXPECT_FUA_LABEL=1"]))
    if not has_suffix or "#if defined(NUWA_DISPOSABLE_DATA)" in suffix:
        profiles.insert(0, ("non_disposable", []))
    for name, flags in profiles:
        rc = compile_and_run(cc, harness, include_dirs, work, "test_data_row_" + name,
                             extra=common + flags)
        check("DATA0 row / " + name, rc == 0,
              "row 7; disposable counters only when available")
        if v1:
            check("v1 diagnostic marker / " + name,
                  b"NUWA-V1-DIAG-20261128\0" in (work / ("test_data_row_" + name)).read_bytes())


def critical_harness(renderer, systemos_globals):
    text = renderer.read_text()
    state = extract_between(text, "// NUWA-POSTEVENT-20261127: event-time summary",
                            "static int bp_post_ready(void) {")
    state += extract_braced(text[text.index("static int bp_post_ready(void) {"):], "static int bp_post_ready(void) {")
    if "static void bp_fua_suffix(char *buf,size_t size) {" in text:
        state += extract_braced(text, "static void bp_fua_suffix(char *buf,size_t size) {")
    critical = extract_braced(text, "void boot_progress_critical_paint(void) {")
    critical = critical.replace('__asm__ volatile("dsb sy" ::: "memory");', ";")
    px = extract_between(text, "static void px_text(unsigned x0",
                         "extern volatile uint64_t native_legacy_copy_n")
    sbth = ""
    if SBTH_PAINT.decode() in text:
        sbth = """
unsigned nuwa_sbth_rows(char (*rows)[120], unsigned limit) {
  if (!limit) return 0;
  for (unsigned i=0;i<limit && i<5;++i) snprintf(rows[i],120,"SBTH %u",i);
  return limit<5?limit:5;
}
""" + SBTH_PAINT.decode()
    v1 = V1_ROWS.decode() in text
    return """\
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "BootProgressCore.h"
#include "BootProgressDisplay.h"
static struct bp_display display;
""" + (XP_STUB if "bp_xp_sample(" in text else "") + """
static char build_tag[32] = "data-trial";
#if defined(NUWA_DISPOSABLE_DATA)
volatile uint64_t nuwa_disposable_fua_requests = 7, nuwa_disposable_flushes = 3;
#endif
volatile uint32_t nuwa_pid1_present = 1, nuwa_pid1_state = 2;
volatile uint64_t nuwa_sb_public = (1ull << 63) | (1ull << 62) | ((uint64_t)95 << 32) | 2;
volatile uint32_t native_data_persist_state=4,native_data_persist_header=9;
volatile uint64_t native_data_persist_present=0,native_data_persist_writes=2,native_data_persist_errors=1;
const char *volatile nuwa_data_persist_open_why="legacy-v3";
volatile uint64_t nuwa_v1_write_failure=0,nuwa_v1_write_failure_attached=0,nuwa_v1_ufs_write_failure=0;
static size_t strlcpy(char *d, const char *s, size_t n) {
  size_t l = strlen(s); if (n) { size_t c = l < n ? l : n - 1; memcpy(d, s, c); d[c] = 0; } return l;
}
int nuwa_data_mount_summary(char *b, size_t n) {
  snprintf(b, n, "DATA0 st=4 err=0 ro=0 dev=12345678 seed=1 first-attempt"); return 2;
}
static void px_text(unsigned, unsigned, const char *, unsigned, uint32_t, uint32_t);
""" + state + "\n" + px + "\n" + sbth + (V1_ROWS.decode() if v1 else "") + critical + """
int main(void) {
  size_t bytes = 1440u * 3200u * 4u;
  unsigned char *fb = calloc(1, bytes);
  if (!fb) return 2;
  display.frame = (uintptr_t)fb;
  display.bound = 0;              /* after boot_progress_prepare_scanout() */
  display.width = 1440; display.height = 3200; display.stride = 5760; display.scale = 3;
#if EXPECT_XP
  boot_progress_critical_capture(18, "other", 45, 0, 0, 1);
  if (bp_critical.pc_valid || bp_critical.image_base_valid) return 6;
  xp_missing=1;
  boot_progress_critical_capture(17, "tzinit", 45, 0, 0, 1);
  if (bp_critical.pc_valid || !bp_critical.image_base_valid ||
      bp_critical.image_base != 0x100012340ULL) return 7;
  xp_missing=0;
#endif
  boot_progress_critical_capture(17, "tzinit", 45, 0, 0, 1);
#if EXPECT_XP
  if (!bp_critical.pc_valid || bp_critical.pc != 0x123456789abcdef0ULL ||
      !bp_critical.image_base_valid || bp_critical.image_base != 0x100012340ULL) return 8;
#endif
  boot_progress_critical_paint();
  unsigned long top = 0, outside = 0;
  unsigned cell=14u*display.scale;
  for (unsigned y = 0; y < 3200; ++y)
    for (unsigned x = 0; x < 1440; ++x) {
      uint32_t v = *(uint32_t *)(fb + (size_t)y * 5760 + x * 4);
      if (!v) continue;
      if (y >= bp_row_y(&display,0) && y < 3200 / 8 &&
          y < bp_row_y(&display,bp_safe_rows(&display))) top++; else outside++;
    }
  printf("critical pixels: safe=%lu outside=%lu\\n", top, outside);
  if (!top) return 3;
  if (outside) return 4;
  if (top != """ + str(2 + bool(sbth) + (3 if v1 else 0)) + """u * cell * 1440u) return 5;
  unsigned limit=3200u/(8u*cell)-BP_MARGIN_ROWS;
  unsigned data=limit>8u?7u:limit-2u, summary=data+1u;
  for(unsigned row=0;row<limit;++row) {
    int expected=(row==data || row==summary);
#if EXPECT_SBTH
    expected |= row==0;
#endif
#if EXPECT_V1
    expected |= row>=data-3u && row<data;
#endif
    for(unsigned y=bp_row_y(&display,row);y<bp_row_y(&display,row+1);++y) {
      uint32_t v=*(uint32_t *)(fb+(size_t)y*5760);
      if (!!v != !!expected) return 9;
    }
  }
#if EXPECT_SBTH
  memset(fb,0,bytes);
  display.bound=1;
  bp_sbth_paint(0);
  for(unsigned row=0;row<bp_safe_rows(&display);++row) {
    int expected=(row==0 || (row>=48 && row<=51));
    uint32_t v=*(uint32_t *)(fb+(size_t)bp_row_y(&display,row)*5760);
    if (!!v != !!expected) return 10;
  }
  memset(fb,0,bytes);
  display.height=(2u*BP_MARGIN_ROWS+50u)*cell+5u;
  bp_sbth_paint(0);
  if(bp_safe_rows(&display)!=50u) return 11;
  for(unsigned y=0;y<display.height;++y) {
    uint32_t v=*(uint32_t *)(fb+(size_t)y*5760);
    if(v && (y<bp_row_y(&display,0) || y>=bp_row_y(&display,50))) return 12;
  }
  if(!*(uint32_t *)(fb+(size_t)bp_row_y(&display,49)*5760)) return 13;
  if(*(uint32_t *)(fb+(size_t)bp_row_y(&display,50)*5760)) return 14;
#endif
  free(fb);
  return 0;
}
"""


def test_critical_paint(renderer, cc, work, include_dirs):
    code = critical_harness(renderer, None)
    text = renderer.read_text()
    has_suffix = "static void bp_fua_suffix(char *buf,size_t size) {" in text
    suffix = extract_braced(text, "static void bp_fua_suffix(char *buf,size_t size) {") if has_suffix else ""
    profiles = [] if V1_ROWS.decode() in text else [("disposable", ["-DNUWA_DISPOSABLE_DATA=1"])]
    if not has_suffix or "#if defined(NUWA_DISPOSABLE_DATA)" in suffix:
        profiles.insert(0, ("non_disposable", []))
    for name, flags in profiles:
        flags = flags + (["-DEXPECT_XP=1"] if "bp_xp_sample(" in text else [])
        flags += (["-DEXPECT_SBTH=1"] if SBTH_PAINT.decode() in text else [])
        flags += (["-DEXPECT_V1=1"] if V1_ROWS.decode() in text else [])
        for margin in (3, 1, 0):
            rc = compile_and_run(cc, code, include_dirs, work,
                                 f"test_critical_paint_{name}_{margin}",
                                 extra=flags + [f"-DBP_MARGIN_ROWS={margin}"])
            check(f"critical paint / {name} / margin {margin}", rc == 0,
                  "DATA0/S and selected diagnostics inside margins and y<h/8")


def test_margin_geometry(renderer, cc, work, include_dirs):
    generated = renderer.read_text()
    sources = [
        ("base", (ROOT / "package/boot-progress/BootProgress.c").read_text()),
        ("r12", (ROOT / "package/boot-progress-r12/BootProgress.c").read_text()),
        ("generated", generated),
    ]
    for name, text in sources:
        wrappers = extract_between(text, "static void line(unsigned row",
                                   "static void draw(unsigned now)" if name == "base"
                                   else "// nuwa r12 (N7)")
        px = extract_braced(text, "static void px_text(unsigned x0")
        harness = r"""
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "BootProgressCore.h"
#include "DISPLAY_HEADER"
static struct bp_display display;
static struct { unsigned ready; } pulse;
static void capture(unsigned row, const char *text) { (void)row; (void)text; }
""" + wrappers + px + r"""
static uint32_t *fb;
static const unsigned width=120, height=3200;
static const uint32_t sentinel=0x11223344;
static void setup(unsigned h,unsigned scale) {
  memset(&display,0,sizeof display);
  display.frame=(uintptr_t)fb; display.width=width; display.height=h;
  display.stride=width*4; display.scale=scale; display.bound=1;
  for(unsigned i=0;i<width*height;++i) fb[i]=sentinel;
}
static int clean_edges(unsigned h,unsigned first,unsigned end) {
  for(unsigned y=0;y<h;++y)
    for(unsigned x=0;x<width;++x)
      if((y<first || y>=end) && fb[y*width+x]!=sentinel) return 0;
  return 1;
}
int main(void) {
  fb=malloc((size_t)width*height*4);
  if(!fb) return 1;
  for(unsigned scale=1;scale<=3;++scale) {
    unsigned cell=14u*scale, h=(2u*BP_MARGIN_ROWS+4u)*cell+(scale%2u?cell/2u:0u);
    setup(h,scale);
    if(bp_safe_rows(&display)!=4u || bp_row_y(&display,0)!=BP_MARGIN_ROWS*cell ||
       bp_row_y(&display,3)!=(BP_MARGIN_ROWS+3u)*cell) return 2;
    bp_clear(&display);
    line(1,"A",0xffffffff); bar(2,"B",0xffffffff,0xff102030);
    line(3,"C",0xffffffff); line(4,"D",0xffffffff);
    px_text(0,bp_row_y(&display,3),"P",1,0xffffffff,0xff000000);
    px_text(0,bp_row_y(&display,4),"X",1,0xffffffff,0xff000000);
    if(!clean_edges(h,bp_row_y(&display,0),bp_row_y(&display,4))) return 3;
    if(fb[bp_row_y(&display,1)*width]==sentinel ||
       fb[bp_row_y(&display,3)*width]==sentinel) return 4;
    if(BP_MARGIN_ROWS) {
      setup(2u*BP_MARGIN_ROWS*cell-1u,scale);
      if(bp_safe_rows(&display)) return 5;
      bp_clear(&display); line(1,"Z",0xffffffff);
      if(!clean_edges(display.height,0,0)) return 6;
    }
    setup(height,scale);
    line(47,"Q",0xffffffff); line(48,"R",0xffffffff);
    if(fb[bp_row_y(&display,47)*width]==sentinel ||
       fb[bp_row_y(&display,48)*width]!=sentinel ||
       !clean_edges(height,bp_row_y(&display,0),bp_row_y(&display,bp_safe_rows(&display)))) return 7;
  }
  setup(height,3);
  struct bp_display p={0};
  p.frame=(uintptr_t)(fb+(height-32u)*width);
  p.bound=1;p.width=width;p.height=32;p.stride=width*4;p.scale=2;
  bp_line(&p,0,"P",0xff00ff00);
  if(!clean_edges(height,BP_MARGIN_ROWS*42u,height-BP_MARGIN_ROWS*42u)) return 8;
  if(fb[(height-32u-BP_MARGIN_ROWS*42u)*width]==sentinel) return 9;
  free(fb);
  return 0;
}
"""
        harness = harness.replace("DISPLAY_HEADER",
                                  "BootProgressDisplay.h" if name == "generated"
                                  else "BootProgressDisplayBase.h")
        for margin in (3, 1, 0):
            for bold in ((0, 1) if name == "generated" else (0,)):
                rc = compile_and_run(cc, harness, include_dirs, work,
                                     f"test_margin_{name}_{margin}_{bold}",
                                     extra=[f"-DBP_MARGIN_ROWS={margin}",
                                            f"-DNUWA_BOLD_GLYPHS={bold}"])
                check(f"page/pulse / {name} / margin {margin} / bold {bold}", rc == 0,
                      "scales 1..3; short, partial and last rows")
        legacy_title = "bp_row_y(&display,fit-n-1)" in text
        optional_title = ("unsigned title_rows=fit>1;" in text and
                          "if(fit<n+title_rows)return;" in text and
                          "bp_row_y(&display,fit-n-title_rows)" in text and
                          "if(title_rows) {\n    px_text(0,title,head,cols" in text)
        check(f"banner row conversion / {name}",
              (legacy_title or optional_title) and
              "px_text(0,bp_row_y(&display,fit-n+i)" in text and
              "bp_safe_rows(&display)" in text)

    st_bar = extract_braced(generated, "static void st_bar(")
    selftest = extract_braced(generated, "static void nuwa_glyph_selftest(")
    harness = r"""
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "BootProgressCore.h"
#include "BootProgressDisplay.h"
#define ST_BAND_PAD 8
static struct bp_display display;
static unsigned bind_count=1,st_last,st_bound;
""" + st_bar + selftest + r"""
int main(void) {
  unsigned width=1440,height=3200,cell=42;
  uint32_t *fb=calloc((size_t)width*height,4);
  if(!fb)return 1;
  display.frame=(uintptr_t)fb;display.width=width;display.height=height;
  display.stride=width*4;display.scale=3;display.bound=1;
  nuwa_glyph_selftest(20);
  unsigned top=bp_row_y(&display,48)+ST_BAND_PAD;
  if(fb[(top+336)*width+4]!=0xffffffff) return 2;
  for(unsigned y=0;y<height;++y)
    if(y<bp_row_y(&display,0) || y>=bp_row_y(&display,bp_safe_rows(&display)))
      for(unsigned x=0;x<width;++x) if(fb[y*width+x]) return 3;
  memset(fb,0,(size_t)width*height*4);
  st_bound=0;display.height=top+420+BP_MARGIN_ROWS*cell-1;
  nuwa_glyph_selftest(30);
  for(unsigned y=0;y<display.height;++y)
    for(unsigned x=0;x<width;++x) if(fb[y*width+x]) return 4;
  free(fb);
  return 0;
}
"""
    for margin in (3, 1, 0):
        rc = compile_and_run(cc, harness, include_dirs, work, f"test_margin_comb_{margin}",
                             extra=[f"-DBP_MARGIN_ROWS={margin}"])
        check(f"self-test comb / margin {margin}", rc == 0,
              "shifted pattern and short-panel suppression")


def test_ppid(renderer, cc, work, include_dirs):
    text = renderer.read_text()
    neutral = 'snprintf(buf,size,"[%s] %s",build_tag,core)' not in text
    state = extract_between(text, "// NUWA-POSTEVENT-20261127: event-time summary",
                            "static int bp_post_ready(void) {")
    state += extract_braced(text[text.index("static int bp_post_ready(void) {"):], "static int bp_post_ready(void) {")
    harness = """\
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
""" + (XP_STUB if "bp_xp_sample(" in text else "") + """
static char build_tag[32] = "data-trial";
volatile uint64_t nuwa_disposable_fua_requests = 7, nuwa_disposable_flushes = 3;
volatile uint32_t nuwa_pid1_present = 1, nuwa_pid1_state = 2;
volatile uint64_t nuwa_sb_public = (1ull << 63) | (1ull << 62) | ((uint64_t)95 << 32) | 2;
static size_t strlcpy(char *d, const char *s, size_t n) {
  size_t l = strlen(s); if (n) { size_t c = l < n ? l : n - 1; memcpy(d, s, c); d[c] = 0; } return l;
}
int nuwa_data_mount_summary(char *b, size_t n) { (void)b; (void)n; return 0; }
""" + state + """
int main(void) {
  char row[96];
  boot_progress_exit_parent(999, 1);           /* different pid */
  bp_post_latch(17, "tzinit", 45, 0);
  if (!bp_post_event_row(row, sizeof row)) return 2;
  if (strcmp(row, "ROW_PREFIX" "S p1=RUN sb=95:RUN EX=17:tzinit:45/0:pp=?")) return 3;
  boot_progress_exit_parent(17, 7);            /* same pid */
  bp_post_latch(17, "tzinit", 45, 0);
  if (!bp_post_event_row(row, sizeof row)) return 4;
  if (strcmp(row, "ROW_PREFIX" "S p1=RUN sb=95:RUN EX=17:tzinit:45/0:pp=7")) return 5;
  return 0;
}
"""
    harness = harness.replace("ROW_PREFIX", "" if neutral else "[data-trial] ")
    rc = compile_and_run(cc, harness, include_dirs, work, "test_ppid")
    check("unmatched parent prints pp=?; matched pp=<n>", rc == 0, "single 64-bit publish")


def test_sb_concurrency(systemos, renderer, cc, work, include_dirs):
    text = systemos.read_text()
    start = text.index("struct nuwa_sb_local {")
    end = text.index("void\nnuwa_pid1_sample(void)", start)
    block = text[start:end]
    helpers = extract_between(renderer.read_text(), "static const char *bp_post_stat",
                              "static int bp_post_format")
    harness = """\
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#define PROC_RETURNED 0
#define PROC_RETURNED_DONE 1
#define PROC_ALLPROCLIST 0
#define PROC_NOWAITTRANS 0
typedef struct proc { char p_comm[17]; int p_pid; int p_stat; } *proc_t;
static volatile uint64_t nuwa_sb_public;
volatile uint32_t nuwa_container_ready __attribute__((weak));
static volatile int walking;
static volatile int present = 1;
static int proc_iterate(int flags, int (*cb)(proc_t, void *), void *arg, void *a, void *b) {
  (void)flags; (void)a; (void)b;
  walking = 1;
  usleep(2000);
  struct proc p = { "SpringBoard", 95, 2 };
  int r = present ? cb(&p, arg) : PROC_RETURNED;
  walking = 0;
  return r;
}
""" + block + "\n" + helpers + """
static int false_gone;
static void *writer(void *arg) {
  (void)arg;
  for (unsigned i = 0; i < 2000; ++i) nuwa_sb_sample(1);
  return NULL;
}
static void *reader(void *arg) {
  (void)arg;
  for (unsigned i = 0; i < 400000; ++i) {
    uint64_t w = __atomic_load_n(&nuwa_sb_public, __ATOMIC_ACQUIRE);
    if ((w & (1ull << 63)) && !(w & (1ull << 62))) {
      if (present) false_gone++;
    }
  }
  return NULL;
}
int main(void) {
  pthread_t w, r;
  char sb[32];
  if (strcmp(bp_post_sb(sb, sizeof sb), "never")) return 7;
  present = 1;
  nuwa_sb_sample(1);
  if (((nuwa_sb_public >> 62) & 3ull) != 3ull) return 8;
  if (strcmp(bp_post_sb(sb, sizeof sb), "95:RUN")) return 9;
  present = 0;
  nuwa_sb_sample(1);
  if (strcmp(bp_post_sb(sb, sizeof sb), "gone")) return 10;
  present = 1;
  nuwa_sb_sample(1);
  if (!(nuwa_sb_public & (1ull << 62))) return 2;
  pthread_create(&w, NULL, writer, NULL);
  pthread_create(&r, NULL, reader, NULL);
  pthread_join(w, NULL);
  pthread_join(r, NULL);
  printf("sb word=%016llx false_gone=%d\\n", (unsigned long long)nuwa_sb_public, false_gone);
  if (false_gone) return 3;
  if (!(nuwa_sb_public & (1ull << 62))) return 4;
  if (((nuwa_sb_public >> 32) & 0x3fffffffu) != 95) return 5;
  if ((nuwa_sb_public & 0xffffffffu) != 2) return 6;
  return 0;
}
"""
    rc = compile_and_run(cc, harness, include_dirs, work, "test_sb", extra=["-pthread"])
    check("SpringBoard never -> 95:RUN -> gone, no false gone", rc == 0,
          "high bits 0xc while present")


def test_sb_row(renderer, cc, work, include_dirs):
    text = renderer.read_text()
    state = extract_braced(text, "static const char *bp_sb_state(unsigned stat) {")
    row = extract_braced(text, "static void bp_sb_row(char *out, size_t size) {")
    harness = """\
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static volatile uint64_t nuwa_sb_public;
""" + state + row + """
static int expect(uint64_t word, const char *want) {
  char row[32];
  __atomic_store_n(&nuwa_sb_public, word, __ATOMIC_RELEASE);
  bp_sb_row(row, sizeof row);
  if (strcmp(row, want)) { printf("got %s want %s\\n", row, want); return 0; }
  return 1;
}
int main(void) {
  if (!expect(0, "SB never")) return 1;
  if (!expect(1ull << 63, "SB gone")) return 2;
  if (!expect((1ull << 63) | (1ull << 62) | ((uint64_t)95 << 32) | 2, "SB 95:RUN")) return 3;
  if (!expect((1ull << 63) | (1ull << 62) | ((uint64_t)7 << 32) | 4, "SB 7:STP")) return 4;
  if (!expect((1ull << 63) | (1ull << 62) | ((uint64_t)7 << 32) | 9, "SB 7:?")) return 5;
  return 0;
}
"""
    rc = compile_and_run(cc, harness, include_dirs, work, "test_sb_row")
    check("live banner SB row: never/gone/pid:state", rc == 0,
          "SB 95:RUN, SB 7:STP, unknown state -> ?")


def test_row_set(renderer, systemos):
    text = renderer.read_text()
    os_text = systemos.read_text()
    for gone in ('"DSP reg=', '"DSP+ ', '"PEER ', '"SVC ', '"SC n=',
                 '"SC unavailable"', '"LOAD  user=', '"TIMER vct=',
                 '"UFS L r=', '"NEON HC ', '"NEON DEV ', '"NEON LU ',
                 '"NEON MS ', '"NEON PL '):
        check(f"deleted row absent {gone}", gone not in text)
    for kept in ('"SB never"', '"SB gone"', '"SB %u:%s"', '"PROC n=%d SB=%s"',
                 '"PIX bk=%u so=%u unk=%u chg=%u"', 'UFS TIME vf=',
                 '"DATA mnt ', '"DATA hdr=', '"S p1='):
        check(f"kept row present {kept}", kept in text)
    for kept in ('"PID1 st=%u(%s)', '"SYSOS st=%u err=%d"', '"amfi=%d cs=0x%x'):
        check(f"kept systemos field {kept}", kept in os_text)


def linked_pid1_body(disassembly):
    def body(name):
        match = re.search(r"(?ms)^[0-9a-f]+ <" + re.escape(name) +
                          r">:\n(.*?)(?=^[0-9a-f]+ <[^>]+>:\n|\Z)", disassembly)
        return match.group(1) if match else None

    entry = body("_nuwa_pid1_sample")
    if entry is None:
        return None
    branch = re.search(r"\b(?:b|bl)\s+0x[0-9a-f]+\s+<_nuwa_pid1_sample_internal>", entry)
    if branch:
        if not re.search(r"\bmov\s+w0,\s*#1\b", entry[:branch.start()]):
            return None
        return body("_nuwa_pid1_sample_internal")
    return entry


def test_disassembly(kernel, objdump, cc):
    if not kernel.is_file():
        check("disassembly", False, f"missing {kernel}")
    out = subprocess.check_output([objdump, "-d", "--disassemble-symbols="
                                   "_proc_prepareexit,_boot_progress_critical_paint,"
                                   "_nuwa_pid1_sample,_nuwa_pid1_sample_internal",
                                   str(kernel)], text=True, stderr=subprocess.STDOUT)
    prep = out[out.index("<_proc_prepareexit>:"):]
    paint = out[out.index("<_boot_progress_critical_paint>:"):]
    order = ["_boot_progress_critical_capture", "_sync", "_boot_progress_critical_paint",
             "_panic_with_options"]
    positions = [prep.find("<" + name + ">") for name in order]
    check("linked critical order", all(p >= 0 for p in positions) and positions == sorted(positions),
          "capture < sync < paint < panic")
    check("critical paint retains DATA0/S px_text calls", paint.count("<_px_text>") >= 2,
          f"px_text calls={paint.count('<_px_text>')}")
    check("critical paint bypasses refresh/prepare_scanout",
          "<_refresh>" not in paint and "<_boot_progress_prepare_scanout>" not in paint,
          "no full-page refresh")
    strings = subprocess.check_output(["strings", str(kernel)], text=True)
    check("linked marker and summary strings",
          "NUWA-POSTEVENT-20261127" in strings and "DATA0 st=" in strings and "pp=?" in strings,
          "marker, DATA0, pp=? present")
    inline = "100 <_nuwa_pid1_sample>:\n orr x8, x8, #0xc000000000000000\n"
    wrapper = ("100 <_nuwa_pid1_sample>:\n mov w0, #1\n"
               " b 0x104 <_nuwa_pid1_sample_internal>\n"
               "104 <_nuwa_pid1_sample_internal>:\n orr x8, x8, #0xc000000000000000\n")
    check("pid1 linked sampler selection",
          "0xc000000000000000" in linked_pid1_body(inline) and
          "0xc000000000000000" in linked_pid1_body(wrapper) and
          linked_pid1_body(wrapper.replace("mov w0, #1", "mov w0, #0")) is None and
          "0xc000000000000000" not in linked_pid1_body(wrapper.replace(
              "b 0x104 <_nuwa_pid1_sample_internal>", "ret")),
          "inline and monitor wrapper, with wrong-argument and missing-branch negatives")
    pid1 = linked_pid1_body(out)
    check("pid1 sample packs seen|live 0xc000000000000000",
          pid1 is not None and "0xc000000000000000" in pid1,
          "seen bit set on the first found sample")
    gate = prep.find("ldr\tw9, [x8, #932]")  # crash_behavior_test_mode
    capture = prep.find("<_boot_progress_critical_capture>")
    check("capture after test-mode gate in disassembly",
          gate >= 0 and capture > gate, f"gate={gate} capture={capture}")
    staged = kernel.parent / "kern_exit.c"
    if staged.is_file():
        src = staged.read_text()
        body = src[src.index("proc_handle_critical_exit(proc_t p"):]
        order = ["proc_should_trigger_panic", "boot_progress_critical_capture",
                 "proc_crash_coredump", "sync(p, (void *)NULL", "boot_progress_critical_paint",
                 "panic_with_options"]
        pos = [body.find(x) for x in order]
        check("capture after panic decision, paint after sync",
              all(p >= 0 for p in pos) and pos == sorted(pos),
              "source order in proc_handle_critical_exit")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--renderer", type=Path, default=None,
                    help="generated renderer; defaults to generating the current combined source")
    ap.add_argument("--systemos", type=Path, default=ROOT / "package/nuwa-systemos/nuwa_systemos.c")
    ap.add_argument("--kernel", type=Path, default=None)
    ap.add_argument("--cc", default=os.environ.get("CC", "cc"))
    ap.add_argument("--objdump", default=os.environ.get("LLVM_OBJDUMP", "llvm-objdump"))
    ap.add_argument("--build-dir", type=Path, default=None)
    ap.add_argument("--r35-dir", type=Path, default=ROOT / "out/nuwa-r35l-regs-full-20261121",
                    help="pinned r35 renderer, header and compact recipe directory")
    ap.add_argument("--source-only", action="store_true",
                    help="test the generated source without auditing a linked kernel")
    a = ap.parse_args()
    if not a.source_only and a.kernel is None:
        ap.error("a matching --kernel is required unless --source-only is specified")
    r35 = a.r35_dir.resolve()
    build_dir = (a.build_dir or (a.renderer.parent if a.renderer else r35)).resolve()
    work = Path(tempfile.mkdtemp(prefix="nuwa-postevent-test-"))
    try:
        if a.renderer is None:
            a.renderer = work / "BootProgress.c"
            text = generate_display((r35 / "BootProgress.c").read_bytes(), mg_reset=True, pixsig=True)
            text, _ = generate_postevent(text, sb_threads=True, v1_nodur=True)
            a.renderer.write_bytes(text)
        header = (build_dir / "BootProgressDisplay.h").read_bytes()
        if b"#ifndef BP_MARGIN_ROWS\n" not in header:
            header = margin_display_header(header)
        (work / "BootProgressDisplay.h").write_bytes(header)
        (work / "BootProgressDisplayBase.h").write_bytes(
            (ROOT / "package/boot-progress/BootProgressDisplay.h").read_bytes())
        recipe = margin_compact_recipe((r35 / "build-boot-progress-compact.py").read_bytes())
        compile(recipe, "build-boot-progress-margin.py", "exec")
        check("staged r35 compiler recipe", b"BP_MARGIN_ROWS" in header,
              "current tracked header pin and generated bold header")
        include_dirs = [work, build_dir, ROOT / "package/boot-progress",
                        ROOT / ".." / "uefi-nuwa/Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib"]
        test_data_row(a.renderer, a.cc, work, include_dirs)
        test_critical_paint(a.renderer, a.cc, work, include_dirs)
        test_margin_geometry(a.renderer, a.cc, work, include_dirs)
        test_ppid(a.renderer, a.cc, work, include_dirs)
        test_sb_row(a.renderer, a.cc, work, include_dirs)
        test_row_set(a.renderer, a.systemos)
        test_sb_concurrency(a.systemos, a.renderer, a.cc, work, include_dirs)
        if not a.source_only:
            test_disassembly(a.kernel, a.objdump, a.cc)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("post-event host source tests: PASS" if a.source_only else
          "post-event host tests and linked disassembly: PASS")


if __name__ == "__main__":
    main()
