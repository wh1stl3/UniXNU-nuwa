#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Apply the opt-in wait-chain live-banner layout to the combined renderer."""
from generate_r35_display_diag import SHOT_PROBE, SHOT_ROWS, SHOT_STATE, replace_once


PRIORITY = b"""static unsigned bp_banner_priority(const char *s, unsigned previous) {
  if (s[0]==' ') return previous;
  if (!strncmp(s,"SB ",3) || !strncmp(s,"PROC",4) ||
      !strncmp(s,"PIX",3) || !strncmp(s,"EXIT",4) ||
      !strncmp(s,"XR",2) || !strncmp(s,"XP ",3) ||
      !strncmp(s,"GPU1 ",5) || !strncmp(s,"GPU2 ",5) ||
      !strncmp(s,"SCHED",5) || !strncmp(s,"UFS",3)) return 0;
  if (!strncmp(s,"PANIC",5) || !strncmp(s,"CRASH",5) ||
      !strncmp(s,"REASON",6)) return 1;
  if (!strncmp(s,"GPU",3)) return 3;
  return 2;
}
"""

PREFIX = b"""  char rows[64][120];
  unsigned n=0;
  char data_rows[3][BP_COLS];
  bp_v1_rows(data_rows);
  for(unsigned i=0;i<3 && n<budget;++i)
    snprintf(rows[n++],120,"%.119s",data_rows[i]);
  if(n<budget) bp_rg_row(rows[n++],120);
  if(n<budget) n+=nuwa_waitchain_rows(rows+n,budget-n,cols);
  if(n<budget) n+=nuwa_madf_row(rows[n],cols,now);
  if(n<budget) n+=nuwa_sbu_rows(rows+n,budget-n,cols,now);
  if(n<budget) n+=nuwa_sbf_row(rows[n],cols);
  if(n<budget) n+=nuwa_sbt_row(rows[n],cols,now);
  if(n<budget) n+=bp_cli_row(rows[n],cols);
  if(n<budget && &nuwa_dsv_row && nuwa_dsv_row(rows[n],120)) {
    if(strlen(rows[n])>cols) snprintf(rows[n],120,"DSV trunc");
    ++n;
  }
  if(n<budget) n+=bp_bk_row(rows[n],cols,now);
  unsigned sgd_omitted=0;
  if(&nuwa_container_ready && &nuwa_container_snapshot_row &&
     __atomic_load_n(&nuwa_container_ready,__ATOMIC_ACQUIRE)) {
    for(unsigned i=0;i<4;++i) {
      if(n<budget) n+=nuwa_container_snapshot_row(i,rows[n]);
      else if(i==3) sgd_omitted=1;
    }
  }
  if(n<budget && &nuwa_mcm_row) n+=nuwa_mcm_row(rows[n],120);
  unsigned priority=n;
  if(n<64 && &nuwa_ucrt_row) n+=nuwa_ucrt_row(rows[n],120);
  if(&nuwa_ufs_neon_rows && n<64)
    n+=nuwa_ufs_neon_rows(rows+n,64-n);
"""


def generate(src):
    # Remove the entire one-shot stackshot and its output, not just its rows.
    for part in (SHOT_STATE, SHOT_PROBE, SHOT_ROWS):
        src = replace_once(src, part, b"\n")
    for part in (
        b"  unsigned shot_at=0, shot_used=0;\n",
        b'  PE_parse_boot_argn("nuwa-sb-stack",&shot_at,sizeof(shot_at));\n',
        b"  if (shot_at && shot_at<60) shot_at=60;\n",
        b"    if (shot_at && !shot_used && now>=shot_at) { shot_used=1; bp_shot_arm(now); }\n",
        b"    bp_shot_take(now);",
        b"    bp_shot_paint_row(r);\n",
    ):
        src = replace_once(src, part, b"")
    src = replace_once(src, b"+__atomic_load_n(&bp_shot_beat,__ATOMIC_ACQUIRE)*131071ULL;", b";")
    src = replace_once(src, b"static void process_monitor(void *arg, wait_result_t result) {",
                        b"extern void nuwa_madf_worker(void);\n"
                        b"extern void nuwa_sbu_worker(void);\n"
                        b"static void process_monitor(void *arg, wait_result_t result) {")
    src = replace_once(src, b"    boot_process_capture();\n"
                        b"    assert_wait_timeout((event_t)&process_worker_status",
                        b"    boot_process_capture();\n"
                        b"    nuwa_madf_worker();\n"
                        b"    nuwa_sbu_worker();\n"
                        b"    assert_wait_timeout((event_t)&process_worker_status")

    start = src.index(b"static unsigned bp_banner_priority(")
    end = src.index(b"static unsigned bp_banner_select(", start)
    src = src[:start] + PRIORITY + src[end:]
    src = replace_once(src, b"static void crash_banner(unsigned now) {",
                        b"extern volatile uint64_t nuwa_wc_epoch;\n"
                        b"extern volatile uint32_t nuwa_wc_banner_visible;\n"
                        b"extern unsigned nuwa_waitchain_rows(char (*)[120], unsigned, unsigned);\n"
                        b"extern unsigned nuwa_madf_row(char *,unsigned,unsigned);\n"
                        b"extern unsigned nuwa_sbu_rows(char (*)[120],unsigned,unsigned,unsigned);\n"
                        b"extern unsigned nuwa_sbf_row(char *,unsigned);\n"
                        b"extern unsigned nuwa_sbt_row(char *,unsigned,unsigned);\n"
                        b"extern volatile uint64_t nuwa_dsv_epoch __attribute__((weak_import));\n"
                        b"extern unsigned nuwa_dsv_row(char *,size_t) __attribute__((weak_import));\n"
                        b"extern volatile uint32_t nuwa_container_ready __attribute__((weak_import));\n"
                         b"extern volatile uint64_t nuwa_mcm_public __attribute__((weak_import));\n"
                         b"extern unsigned nuwa_ucrt_row(char *,size_t) __attribute__((weak_import));\n"
                        b"extern unsigned nuwa_container_snapshot_row(unsigned,char *) __attribute__((weak_import));\n"
                        b"extern unsigned nuwa_mcm_row(char *,size_t) __attribute__((weak_import));\n"
                        b"""static unsigned bp_bk_row(char *row,unsigned cols,unsigned now) {
  struct nuwa_pix_blank_event e; uint32_t total=0; uint64_t ns=0;
  unsigned inexact=0;
  uint32_t dropped=nuwa_pix_dropped(&nuwa_pix_state,&inexact);
  if(!nuwa_pix_blank_read(&nuwa_pix_state,0,&e,&total)) {
    if(!dropped && !inexact)return 0;
    int len=snprintf(row,120,"BK drop=%u%s sample=?",dropped,inexact?"+":"");
    if(len>(int)cols)snprintf(row,120,"BK trunc");
    return 1;
  }
  unsigned count=total<NUWA_PIX_BLANK_HISTORY?total:NUWA_PIX_BLANK_HISTORY;
  unsigned age=(now/2)%count;
  if(age && !nuwa_pix_blank_read(&nuwa_pix_state,age,&e,&total)) return 0;
  absolutetime_to_nanoseconds(e.ticks,&ns);
  char bc[9],ac[9],bn[12],an[12],bu[12],au[12];
  if(e.before.valid) {
    snprintf(bc,sizeof bc,"%08x",e.before.crc);
    snprintf(bn,sizeof bn,"%u",e.before.nz);
    snprintf(bu,sizeof bu,"%u",e.before.uc);
  } else { snprintf(bc,sizeof bc,"?"); snprintf(bn,sizeof bn,"?"); snprintf(bu,sizeof bu,"?"); }
  if(e.after.valid) {
    snprintf(ac,sizeof ac,"%08x",e.after.crc);
    snprintf(an,sizeof an,"%u",e.after.nz);
    snprintf(au,sizeof au,"%u",e.after.uc);
  } else { snprintf(ac,sizeof ac,"?"); snprintf(an,sizeof an,"?"); snprintf(au,sizeof au,"?"); }
  int len=snprintf(row,120,"BK #%u t=%llus so=%u%s crc=%s>%s nz=%s/%s uc=%s/%s bks=%u%s bkn=? cli=? drop=%u%s",
    e.ordinal,(unsigned long long)(ns/1000000000ull),e.so,e.so_changed?"+so":"",
    bc,ac,bn,an,bu,au,total,total>NUWA_PIX_BLANK_HISTORY?"+":"",dropped,inexact?"+":"");
  if(len>(int)cols)
    len=snprintf(row,120,"BK #%u t=%llus so=%u%s crc=%s>%s nz=%s/%s bks=%u%s bkn=? cli=? drop=%u%s",
      e.ordinal,(unsigned long long)(ns/1000000000ull),e.so,e.so_changed?"+so":"",
      bc,ac,bn,an,total,total>NUWA_PIX_BLANK_HISTORY?"+":"",dropped,inexact?"+":"");
  if(len>(int)cols)
    len=snprintf(row,120,"BK #%u drop=%u%s trunc",e.ordinal,dropped,inexact?"+":"");
  if(len>(int)cols)snprintf(row,120,"BK trunc");
  return 1;
}
static unsigned bp_cli_row(char *row,unsigned cols) {
  uint32_t count=__atomic_load_n(&nuwa_cli_state.count,__ATOMIC_ACQUIRE);
  unsigned lost=__atomic_load_n(&nuwa_cli_state.lost,__ATOMIC_RELAXED);
  unsigned cap=count<NUWA_CLI_LIMIT?count:NUWA_CLI_LIMIT;
  if(cap>3)cap=3;
  char part[3][64];
  for(unsigned i=0;i<cap;++i) {
    struct nuwa_cli_entry e;
    if(!nuwa_cli_read(&nuwa_cli_state,i,&e))
      snprintf(part[i],sizeof part[i]," [c%u/k%u:pending]",i,i+1);
    else if(e.pid)
      snprintf(part[i],sizeof part[i]," [c%u/k%u:p%u(%.10s) so=? bk=?]",
        i,i+1,e.pid,e.name[0]?e.name:"?");
    else
      snprintf(part[i],sizeof part[i]," [c%u/k%u:p? so=? bk=?]",i,i+1);
  }
  for(unsigned take=cap;;--take) {
    char candidate[120];
    int len=snprintf(candidate,sizeof candidate,"CLI n=%u%s",count,lost?"+":"");
    for(unsigned i=0;i<take && len>=0 && len<(int)sizeof candidate;++i) {
      int add=snprintf(candidate+len,sizeof candidate-(unsigned)len,"%s",part[i]);
      if(add<0)return 0;
      len+=add;
    }
    if(count>take && len>=0 && len<(int)sizeof candidate) {
      int add=snprintf(candidate+len,sizeof candidate-(unsigned)len," +%u",count-take);
      if(add<0)return 0;
      len+=add;
    }
    if(len>=0 && len<(int)sizeof candidate && len<=(int)cols) {
      memcpy(row,candidate,(unsigned)len+1);
      return 1;
    }
    if(!take) { snprintf(row,120,"CLI trunc"); return 1; }
  }
}
"""
                        b"static void bp_wc_note_paint(const char *row,unsigned budget,unsigned cols) {\n"
                        b"  if(budget>=6 && cols>=40 && !strncmp(row,\"SBW \",4) && strcmp(row,\"SBW trunc\"))\n"
                        b"    __atomic_store_n(&nuwa_wc_banner_visible,1,__ATOMIC_RELEASE);\n"
                        b"}\n"
                        b"static void crash_banner(unsigned now) {")
    src = replace_once(src, b"  if(signature==banner_signature)return;",
                        b"  signature+=__atomic_load_n(&nuwa_wc_epoch,__ATOMIC_ACQUIRE)*16777213ULL;\n"
                        b"  if(&nuwa_dsv_epoch) signature+=__atomic_load_n(&nuwa_dsv_epoch,__ATOMIC_SEQ_CST)*123457ULL;\n"
                        b"  signature+=(now/2)*76543ULL;\n"
                        b"  if(&nuwa_container_ready) signature+=__atomic_load_n(&nuwa_container_ready,__ATOMIC_ACQUIRE)*33554393ULL;\n"
                        b"  if(&nuwa_mcm_public) signature+=__atomic_load_n(&nuwa_mcm_public,__ATOMIC_ACQUIRE)*67108859ULL;\n"
                        b"  if(signature==banner_signature)return;")
    src = replace_once(src,
        b"  char rows[64][120];\n"
        b"  unsigned neon=&nuwa_ufs_neon_rows ? nuwa_ufs_neon_rows(rows,budget) : 0;\n"
        b"  unsigned cr=neon+bp_cr_rows(rows+neon,budget-neon),n=cr;\n", PREFIX)
    src = replace_once(src,
        b"  if(half<2)return;\n  unsigned budget=half-2;\n",
        b"  if(!fit)return;\n  unsigned budget=half>2?half-2:0;\n")
    src = replace_once(src, b"  if(!n || fit<n+2)return;",
                       b"  if(fit<n+1)return;")
    src = replace_once(src,
        b'  snprintf(head,sizeof head," UniXNU live diagnostics  t=%us  crashes=%u exits=%u",now,crashes,failed);',
        b'  if(budget<5 || cols<10) snprintf(head,sizeof head,"%s",sgd_omitted && cols>=14 ? "SBW trunc SGD-" : "SBW trunc");\n'
        b'  else if(sgd_omitted) snprintf(head,sizeof head,"SGD-");\n'
        b'  else snprintf(head,sizeof head," UniXNU live diagnostics  t=%us  crashes=%u exits=%u",now,crashes,failed);')
    src = replace_once(src, b"  bp_rg_row(rows[n++],120);\n", b"")
    src = replace_once(src, b"  n=cr+bp_banner_select(rows+cr,n-cr,budget-cr);",
        b"""  n=priority+bp_banner_select(rows+priority,n-priority,budget-priority);
  unsigned cr_start=n;
  if(n<budget) n+=bp_cr_rows(rows+n,budget-n);
  unsigned cr=n-cr_start;""")
    # Preserve the original crash-group yield contract after moving the group:
    # check before its first row, do not interrupt the group, check elsewhere.
    src = replace_once(src,
        b"    if(bp_cr_check_yield(i,cr) && __atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;",
        b"    if((i<cr_start || i>=cr_start+cr || bp_cr_check_yield(i-cr_start,cr)) &&\n"
        b"       __atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;")
    src = replace_once(src,
        b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);",
        b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);\n"
        b"    bp_wc_note_paint(r,budget,cols);")
    forbidden = (b"bp_shot_", b'"SHOT', b'"T0 ', b'"T1 ', b'"T2 ', b'"T3 ',
                 b'"T0+', b'"T1+', b'"T2+', b'"T3+')
    for marker in forbidden:
        if marker in src:
            raise ValueError(f"waitchain renderer retains removed marker: {marker!r}")
    return src
