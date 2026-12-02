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
  for(unsigned i=0;i<3;++i)
    snprintf(rows[i],120,"%s",i==0?"EXIT -":i==1?"XP -":"XR -");
  unsigned n=budget-1;
  if(n>3)n=3;
  unsigned sbw_slot=n++;
  char sbw_row[120]={0};
  bp_compact_sbw(sbw_row,cols,now);
  unsigned compact_budget=budget;
  if(NUWA_BANNER_VERBOSE && compact_budget>9)compact_budget=9;
  if(n<compact_budget) {
    if(&native_data_persist_writes && &native_data_persist_errors)
      snprintf(rows[n],120,"D2 wr=%llu er=%llu",
        (unsigned long long)__atomic_load_n(&native_data_persist_writes,__ATOMIC_RELAXED),
        (unsigned long long)__atomic_load_n(&native_data_persist_errors,__ATOMIC_RELAXED));
    else snprintf(rows[n],120,"D2 -");
    ++n;
  }
  if(n<compact_budget) {
    struct nuwa_pix p;
    if(nuwa_pix_read(&nuwa_pix_state,&p))
      snprintf(rows[n],120,"PIX so=%u bk=%u",p.so,p.bk);
    else snprintf(rows[n],120,"PIX -");
    ++n;
  }
  if(n<compact_budget) {
    char ucrt[120]="",plist[16]="",error[16]="",reverify[16]="";
    if(&nuwa_ucrt_row) (void)nuwa_ucrt_row(ucrt,sizeof(ucrt));
    bp_token(plist,sizeof(plist),ucrt,"plist=");
    bp_token(error,sizeof(error),ucrt,"err=");
    bp_token(reverify,sizeof(reverify),ucrt,"reverify=");
    if(reverify[0])
      snprintf(rows[n],120,"CPU n=%u UCRT rv=%.15s",
        __atomic_load_n(&processor_avail_count,__ATOMIC_RELAXED),reverify);
    else
      snprintf(rows[n],120,"CPU n=%u UCRT p=%.15s e=%.15s",
        __atomic_load_n(&processor_avail_count,__ATOMIC_RELAXED),
        plist[0]?plist:"-",error[0]?error:"-");
    ++n;
  }
  if(n<compact_budget) {
    unsigned used=&nuwa_crash_rows?nuwa_crash_rows(rows+n,1,now):0;
    if(!used) { snprintf(rows[n],120,"CR -"); used=1; }
    n+=used;
  }
  if(n<compact_budget) {
    if(!nuwa_madf_row(rows[n],cols,now)) snprintf(rows[n],120,"MADF -");
    ++n;
  }
  if(n<compact_budget) bp_compact_dsv(rows[n++]);
  if(n<compact_budget) {
    if(!&nuwa_ark_row || !nuwa_ark_row(rows[n],120)) snprintf(rows[n],120,"ARK -");
    ++n;
  }
  if(n<compact_budget) bp_compact_sgd(rows[n++]);
  char data_rows[3][BP_COLS];
  bp_v1_rows(data_rows);
  if(n<compact_budget) snprintf(rows[n++],120,"%.119s",data_rows[0]);
  if(n<compact_budget) {
    (void)nuwa_data_mount_summary(rows[n],120);
    bp_fua_suffix(rows[n],120);
    bp_v1_status_suffix(rows[n],120);
    ++n;
  }
  unsigned priority=n;
 """

COMPACT = b"""
#ifndef NUWA_BANNER_VERBOSE
#define NUWA_BANNER_VERBOSE 0
#endif

struct bp_exit_group {
  char name[25], record[120];
  unsigned count;
};
static struct bp_exit_group bp_exit_groups[4];
static unsigned bp_exit_groups_n, bp_exit_seen, bp_exit_lower;

static void bp_token(char *out,size_t cap,const char *row,const char *key) {
  const char *p=key[0]?strnstr(row,key,strlen(row)):row;
  size_t n=0;
  if(p) {
    p+=strlen(key);
    while(p[n] && p[n]!=' ' && n+1<cap) { out[n]=p[n]; ++n; }
  }
  out[n]=0;
}
static void bp_trim_row(char *row,unsigned cols) {
  unsigned limit=cols<60?cols:60;
  if(strlen(row)>limit) {
    if(limit) row[limit-1]='~';
    row[limit]=0;
  }
}
static int bp_exit_name(char name[25],const char *record) {
  const char *p=strchr(record,' ');
  const char *end=p?strnstr(p+1," status=",strlen(p+1)):0;
  unsigned n=0;
  if(!end) return 0;
  ++p;
  while(p+n<end && n<24) { name[n]=p[n]; ++n; }
  name[n]=0;
  return n!=0;
}
static void bp_exit_update(unsigned failed,char failures[3][120]) {
  unsigned delta=failed-bp_exit_seen;
  if(delta>3) { delta=3; bp_exit_lower=1; }
  for(unsigned i=delta;i>0;--i) {
    const char *record=failures[(failed-i)%3];
    char name[25];
    if(!bp_exit_name(name,record)) { bp_exit_lower=1; continue; }
    unsigned k=0;
    while(k<bp_exit_groups_n && strcmp(bp_exit_groups[k].name,name)) ++k;
    struct bp_exit_group item;
    if(k<bp_exit_groups_n) {
      item=bp_exit_groups[k];
      if(item.count!=~0u) ++item.count;
    } else {
      memset(&item,0,sizeof(item));
      snprintf(item.name,sizeof(item.name),"%s",name);
      item.count=1;
      if(bp_exit_groups_n<4) ++bp_exit_groups_n;
      else {
        bp_exit_lower=1;
        k=3;
      }
    }
    snprintf(item.record,sizeof(item.record),"%s",record);
    for(;k>0;--k) bp_exit_groups[k]=bp_exit_groups[k-1];
    bp_exit_groups[0]=item;
  }
  bp_exit_seen=failed;
}
static void bp_exit_format(char row[120],const char *record,unsigned count,
                           unsigned lower,unsigned other,unsigned cols) {
  char pid[16],name[25],sig[8],status[12];
  char suffix[24]="";
  bp_token(pid,sizeof(pid),record,"");
  if(!bp_exit_name(name,record)) snprintf(name,sizeof(name),"?");
  bp_token(sig,sizeof(sig),record," sig=");
  bp_token(status,sizeof(status),record," status=");
  if(!sig[0]) snprintf(sig,sizeof(sig),"?");
  if(!status[0]) snprintf(status,sizeof(status),"?");
  if(other || bp_exit_lower)
    snprintf(suffix,sizeof(suffix)," other=%u%s",other,bp_exit_lower?"+":"");
  int width=(int)strlen(name),len;
  do {
    len=snprintf(row,120,"EXIT %.11s %.*s sig=%.3s st=%.8s xN=%u%s%s",
      pid,width,name,sig,status,count,lower?"+":"",suffix);
  } while(len>(int)(cols<60?cols:60) && width-->1);
  if(len>(int)(cols<60?cols:60)) {
    width=(int)strlen(name);
    do {
      len=snprintf(row,120,"EXIT %.11s %.*s xN=%u%s%s",
        pid,width,name,count,lower?"+":"",suffix);
    } while(len>(int)(cols<60?cols:60) && width-->1);
  }
  bp_trim_row(row,cols);
}
static unsigned bp_exit_primary(char rows[][120],unsigned cols,unsigned failed,
                                char failures[3][120]) {
  int chosen=-1;
  const char *record=0;
  for(unsigned j=0;j<3 && j<failed && chosen<0;++j) {
    const char *candidate=failures[(failed-1-j)%3];
    for(unsigned i=0;i<exit_ring_count;++i) {
      const struct bp_exit_ring_entry *e=&exit_ring[i];
      char pid[16];
      if(e->sig<3 || e->sig>12 || e->sig==9) continue;
      snprintf(pid,sizeof(pid),"p%u ",e->pid);
      if(!strncmp(candidate,pid,strlen(pid))) { chosen=(int)i; record=candidate; break; }
    }
  }
  if(chosen<0) {
    for(unsigned i=0;i<exit_ring_count;++i) {
      unsigned sig=exit_ring[i].sig;
      if(sig>=3 && sig<=12 && sig!=9) { chosen=(int)i; break; }
    }
  }
  char fallback[120],name[25]="";
  if(chosen>=0) {
    const struct bp_exit_ring_entry *e=&exit_ring[chosen];
    if(!record) {
      snprintf(fallback,sizeof(fallback),"p%u %.24s status=? sig=%u",
               e->pid,e->comm,e->sig);
      record=fallback;
    }
    if(e->pc_valid) snprintf(rows[1],120,"XP p%u pc=%016llx",e->pid,(unsigned long long)e->pc);
    if(e->image_base_valid) snprintf(rows[2],120,"XR p%u b=%016llx",e->pid,(unsigned long long)e->image_base);
  } else if(bp_exit_groups_n) record=bp_exit_groups[0].record;
  if(!record || !bp_exit_name(name,record)) return ~0u;
  unsigned group=0;
  while(group<bp_exit_groups_n && strcmp(bp_exit_groups[group].name,name)) ++group;
  bp_exit_format(rows[0],record,group<bp_exit_groups_n?bp_exit_groups[group].count:1,
                  bp_exit_lower || group==bp_exit_groups_n,
                  bp_exit_groups_n-(group<bp_exit_groups_n),cols);
  return group;
}
static void bp_compact_sgd(char row[120]) {
  char a[120]="",b[120]="",c[120]="",hit[16]="",ucrt[16]="";
  char total[16]="",extra[16]="",example[9]="",error[16]="",ucrt_error[16]="";
  if(&nuwa_container_ready && &nuwa_container_snapshot_row &&
     __atomic_load_n(&nuwa_container_ready,__ATOMIC_ACQUIRE)) {
    (void)nuwa_container_snapshot_row(0,a);
    (void)nuwa_container_snapshot_row(2,b);
    (void)nuwa_container_snapshot_row(3,c);
  }
  bp_token(hit,sizeof(hit),a,"hit=");
  bp_token(ucrt,sizeof(ucrt),b,"ucrt=");
  bp_token(total,sizeof(total),c,"tot=");
  bp_token(extra,sizeof(extra),c,"ext=");
  bp_token(example,sizeof(example),c,"ex=");
  bp_token(error,sizeof(error),c,"err=");
  bp_token(ucrt_error,sizeof(ucrt_error),b,"err=");
  if(!ucrt[0] && ucrt_error[0]) snprintf(ucrt,sizeof(ucrt),"e%.13s",ucrt_error);
  if(error[0])
    snprintf(row,120,"SGD hit=%s ucrt=%s err=%s",
             hit[0]?hit:"-",ucrt[0]?ucrt:"-",error);
  else
    snprintf(row,120,"SGD hit=%s ucrt=%s tot=%s ext=%s ex=%s",
             hit[0]?hit:"-",ucrt[0]?ucrt:"-",total[0]?total:"-",
             extra[0]?extra:"-",example[0]?example:"-");
}
static void bp_compact_state(char value[20],const char *row,const char *prefix) {
  char pid[16],state[8];
  bp_token(pid,sizeof(pid),row,prefix);
  char *colon=strchr(pid,':');
  if(!colon) return;
  *colon++=0;
  snprintf(state,sizeof(state),"%.3s",colon);
  if(!strcmp(value,pid)) snprintf(value,20,"%.11s:%.3s",pid,state);
}
static void bp_compact_dsv(char row[120]) {
  char raw[120]="",sb[32]="",mcm[32]="";
  char bbd[20]="",s[20]="",m[20]="",mad[20]="";
  if(&nuwa_dsv_row) (void)nuwa_dsv_row(raw,sizeof(raw));
  bp_token(bbd,sizeof(bbd),raw,"bbd=");
  bp_token(s,sizeof(s),raw,"sb=");
  bp_token(m,sizeof(m),raw,"mcm=");
  bp_token(mad,sizeof(mad),raw,"mad=");
  bp_sb_row(sb,sizeof(sb));
  if(&nuwa_mcm_row) (void)nuwa_mcm_row(mcm,sizeof(mcm));
  bp_compact_state(s,sb,"SB ");
  bp_compact_state(m,mcm,"MCM ");
  snprintf(row,120,"DSV bbd=%s sb=%s mcm=%s mad=%s",
           bbd[0]?bbd:"-",s[0]?s:"-",m[0]?m:"-",mad[0]?mad:"-");
}
static void bp_compact_sbw(char row[120],unsigned cols,unsigned now) {
  char wait[4][120]={{0}},stack[2][120]={{0}},chain[12]="";
  if(!nuwa_waitchain_rows(wait,4,cols)) {
    snprintf(row,120,"SBW -");
    return;
  }
  if(!strncmp(wait[0],"SBW trunc",9)) {
    snprintf(row,120,"%s",wait[0]);
    return;
  }
  unsigned stale=0;
  size_t len=strlen(wait[0]);
  if(len>=2 && !strcmp(wait[0]+len-2," ~")) { wait[0][len-2]=0; len-=2; stale=1; }
  if(len>40) { wait[0][39]='~'; wait[0][40]=0; }
  if(nuwa_sbu_rows(stack,2,119,now)) bp_token(chain,sizeof(chain),stack[0],"chain=");
  snprintf(row,120,"%.40s chain=%.8s%s",wait[0],chain[0]?chain:"?",stale?" stale":"");
}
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
                           b"extern unsigned nuwa_ark_row(char *,size_t) __attribute__((weak_import));\n"
                         b"extern unsigned nuwa_crash_rows(char (*)[120],unsigned,unsigned) __attribute__((weak_import));\n"
                         b"extern unsigned nuwa_container_snapshot_row(unsigned,char *) __attribute__((weak_import));\n"
                         b"extern unsigned nuwa_mcm_row(char *,size_t) __attribute__((weak_import));\n"
                         + COMPACT +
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
                        b"static void bp_wc_note_paint(unsigned row,unsigned sbw_slot) {\n"
                        b"  if(row==sbw_slot)\n"
                        b"    __atomic_store_n(&nuwa_wc_banner_visible,1,__ATOMIC_RELEASE);\n"
                        b"}\n"
                        b"static void crash_banner(unsigned now) {")
    src = replace_once(src,
                        b"now-banner_second<2)return;",
                        b"(now-banner_second<2 && now/3==banner_second/3))return;")
    src = replace_once(src, b"  if(signature==banner_signature)return;",
                        b"  signature+=__atomic_load_n(&nuwa_wc_epoch,__ATOMIC_ACQUIRE)*16777213ULL;\n"
                        b"  if(&nuwa_dsv_epoch) signature+=__atomic_load_n(&nuwa_dsv_epoch,__ATOMIC_SEQ_CST)*123457ULL;\n"
                         b"  signature+=(now/2)*76543ULL;\n"
                         b"  signature+=(now/3)*153079ULL;\n"
                        b"  if(&nuwa_container_ready) signature+=__atomic_load_n(&nuwa_container_ready,__ATOMIC_ACQUIRE)*33554393ULL;\n"
                        b"  if(&nuwa_mcm_public) signature+=__atomic_load_n(&nuwa_mcm_public,__ATOMIC_ACQUIRE)*67108859ULL;\n"
                        b"  if(signature==banner_signature)return;")
    src = replace_once(src,
        b"  char rows[64][120];\n"
        b"  unsigned neon=&nuwa_ufs_neon_rows ? nuwa_ufs_neon_rows(rows,budget) : 0;\n"
        b"  unsigned cr=neon+bp_cr_rows(rows+neon,budget-neon),n=cr;\n", PREFIX)
    src = replace_once(src,
        b'  { char sb[32]; bp_sb_row(sb,sizeof sb); snprintf(rows[n++],120,"%s",sb); }\n',
        b"")
    start = src.index(b"  // The two latest crash records", src.index(b"static void crash_banner("))
    end = src.index(b"  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);", start)
    src = src[:start] + b"""  bp_exit_update(failed,exit_records.failures);
  (void)bp_exit_primary(rows,cols,failed,exit_records.failures);
  memcpy(rows[sbw_slot],sbw_row,120);
""" + src[end:]
    src = replace_once(src,
        b"  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);\n  // PROC keeps only",
        b"""  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);
  if(NUWA_BANNER_VERBOSE) {
    if(n<64) { char sb[32]; bp_sb_row(sb,sizeof sb); snprintf(rows[n++],120,"%s",sb); }
    if(n<64) bp_rg_row(rows[n++],120);
    if(n<64) n+=nuwa_waitchain_rows(rows+n,64-n,cols);
    if(n<64) n+=nuwa_sbu_rows(rows+n,64-n,cols,now);
    if(n<64) n+=nuwa_sbf_row(rows[n],cols);
    if(n<64) n+=nuwa_sbt_row(rows[n],cols,now);
    if(n<64) n+=bp_cli_row(rows[n],cols);
    if(n<64) n+=bp_bk_row(rows[n],cols,now);
    if(&nuwa_container_ready && &nuwa_container_snapshot_row &&
       __atomic_load_n(&nuwa_container_ready,__ATOMIC_ACQUIRE))
      for(unsigned i=0;i<4 && n<64;++i) n+=nuwa_container_snapshot_row(i,rows[n]);
    if(n<64 && &nuwa_mcm_row) n+=nuwa_mcm_row(rows[n],120);
    if(n<64 && &nuwa_ufs_neon_rows) n+=nuwa_ufs_neon_rows(rows+n,64-n);
  }
  // PROC keeps only""")
    src = replace_once(src,
        b"  if(half<2)return;\n  unsigned budget=half-2;\n",
        b"  if(!fit || cols<5)return;\n"
        b"  unsigned title_rows=fit>1;\n"
        b"  unsigned budget=half>2?half-2:0;\n"
        b"  if(!budget)budget=1;\n")
    src = replace_once(src, b"  if(budget>24)budget=24;",
                        b"  if(budget>11)budget=11;")
    src = replace_once(src, b"  if(!n || fit<n+2)return;",
                        b"  if(fit<n+title_rows)return;")
    src = replace_once(src, b"  unsigned title=bp_row_y(&display,fit-n-1);",
                        b"  unsigned title=bp_row_y(&display,fit-n-title_rows);")
    src = replace_once(src,
        b'  snprintf(head,sizeof head," UniXNU live diagnostics  t=%us  crashes=%u exits=%u",now,crashes,failed);',
        b'  snprintf(head,sizeof head,"UniXNU t=%us crashes=%u exits=%u",now,crashes,failed);\n'
        b'  bp_trim_row(head,cols);\n'
        b'  for(unsigned i=0;i<n;++i) bp_trim_row(rows[i],cols);')
    src = replace_once(src, b"  bp_rg_row(rows[n++],120);\n", b"")
    src = replace_once(src, b"  n=cr+bp_banner_select(rows+cr,n-cr,budget-cr);",
        b"""  n=priority+bp_banner_select(rows+priority,n-priority,
      NUWA_BANNER_VERBOSE?budget-priority:0);
  unsigned cr_start=n;
  if(NUWA_BANNER_VERBOSE && n<budget) n+=bp_cr_rows(rows+n,budget-n);
  unsigned cr=n-cr_start;""")
    src = replace_once(src,
        b"  if(&boot_ui_trace_role_rows && n<budget) {",
        b"  if(NUWA_BANNER_VERBOSE && &boot_ui_trace_role_rows && n<budget) {")
    # Preserve the original crash-group yield contract after moving the group:
    # check before its first row, do not interrupt the group, check elsewhere.
    src = replace_once(src,
        b"    if(bp_cr_check_yield(i,cr) && __atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;",
        b"    if((i<cr_start || i>=cr_start+cr || bp_cr_check_yield(i-cr_start,cr)) &&\n"
        b"       __atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;")
    src = replace_once(src,
        b"  px_text(0,title,head,cols,0xffffffff,BP_BAR_LIVE);\n"
        b"  memcpy(boot_progress_banner_text[0],head,120);\n"
        b"  for(unsigned i=0;i<n;++i)memcpy(boot_progress_banner_text[i+1],rows[i],120);\n"
        b"  boot_progress_banner_rows=n+1;",
        b"  if(title_rows) {\n"
        b"    px_text(0,title,head,cols,0xffffffff,BP_BAR_LIVE);\n"
        b"    memcpy(boot_progress_banner_text[0],head,120);\n"
        b"  }\n"
        b"  for(unsigned i=0;i<n;++i)memcpy(boot_progress_banner_text[i+title_rows],rows[i],120);\n"
        b"  boot_progress_banner_rows=n+title_rows;")
    src = replace_once(src,
        b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);",
        b"    px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);\n"
        b"    bp_wc_note_paint(i,sbw_slot);")
    forbidden = (b"bp_shot_", b'"SHOT', b'"T0 ', b'"T1 ', b'"T2 ', b'"T3 ',
                 b'"T0+', b'"T1+', b'"T2+', b'"T3+')
    for marker in forbidden:
        if marker in src:
            raise ValueError(f"waitchain renderer retains removed marker: {marker!r}")
    return src
