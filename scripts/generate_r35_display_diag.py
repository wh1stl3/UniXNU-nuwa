#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Add the display bring-up status to the pinned r35l diagnostic renderer."""

from hashlib import sha256
from pathlib import Path
import runpy

RENDERER_SHA = "bdfa725105977af83a9917be0209fe6701914587808d7f1b9c04a6fb4adb0c3e"


def margin_compact_recipe(src):
    """Stage the pinned compiler recipe with the current tracked header pin."""
    root = Path(__file__).resolve().parents[1]
    pins = runpy.run_path(str(root / "scripts/build-boot-progress-nuwa.py"))["PINS"]
    pin = pins["BootProgressDisplay.h"]
    if sha256((root / "package/boot-progress/BootProgressDisplay.h").read_bytes()).hexdigest() != pin:
        raise ValueError("tracked display header pin mismatch")
    src = replace_once(src,
        b"'BootProgressDisplay.h': '231f580758e4e98592fd7f41203be00ca5670b912508a520bf83fb82d3af10d9'",
        b"'BootProgressDisplay.h': '" + pin.encode() + b"'")
    return replace_once(src, b"ROOT = Path(__file__).resolve().parents[2]",
                        b"ROOT = Path(" + repr(str(root)).encode() + b")")


def margin_display_header(src):
    """Apply the tracked display geometry to the pinned r35 bold-glyph fork."""
    shared = (Path(__file__).resolve().parents[1] /
              "package/boot-progress/BootProgressDisplay.h").read_bytes()
    helpers = shared[shared.index(b"#ifndef BP_MARGIN_ROWS\n"):
                     shared.index(b"static void bp_clear(")]
    wrappers = shared[shared.index(b"static void bp_page_line_bg("):
                      shared.rindex(b"#endif\n")]
    src = replace_once(src, b"static void bp_clear(", helpers + b"static void bp_clear(")
    src = replace_once(src, b"  if (!d->bound) return;\n  for(unsigned y=0;y<d->height;++y) {",
                       b"  unsigned rows=bp_safe_rows(d);\n"
                       b"  if (!d->bound || !rows) return;\n"
                       b"  for(unsigned y=bp_row_y(d,0);y<bp_row_y(d,rows);++y) {")
    src = replace_once(src,
        b"static void bp_line_bg(struct bp_display *d, unsigned row, const char *text, uint32_t color, uint32_t background) {",
        b"static void bp_line_bg_at(struct bp_display *d, unsigned row, const char *text, uint32_t color, uint32_t background, uintptr_t frame) {")
    src = replace_once(src, b"(row+1)*14*d->scale >= d->height",
                       b"(row+1)*14*d->scale > d->height")
    src = replace_once(src, b"uintptr_t at = d->frame +", b"uintptr_t at = frame +")
    src = replace_once(src, b"*(volatile uint32_t *)(d->frame +\n",
                       b"*(volatile uint32_t *)(frame +\n")
    return replace_once(src,
        b"static void bp_line(struct bp_display *d, unsigned row, const char *text, uint32_t color) {\n"
        b"  bp_line_bg(d, row, text, color, 0);\n}\n", wrappers)


def margin_renderer(src):
    """Move every diagnostic painter into the shared logical row area."""
    for old, new in (
        (b"bp_line(&display,row,text,color);", b"bp_page_line(&display,row,text,color);"),
        (b"bp_line_bg(&display,row,text,color,background);",
         b"bp_page_line_bg(&display,row,text,color,background);"),
        (b"""  if(!display.bound || !display.frame)return;
  if(x1>=display.width)x1=display.width-1;
  if(y1>=display.height)y1=display.height-1;""",
         b"""  if(!display.bound || !display.frame)return;
  unsigned rows=bp_safe_rows(&display);
  if(!rows)return;
  unsigned first=bp_row_y(&display,0),end=bp_row_y(&display,rows);
  if(y1<first || y0>=end)return;
  if(y0<first)y0=first;
  if(x1>=display.width)x1=display.width-1;
  if(y1>=end)y1=end-1;"""),
        (b"""    unsigned top=(13+slot)*14*display.scale;
    if(top+14*display.scale>=display.height)continue;""",
         b"""    unsigned row=13+slot;
    if(row>=bp_safe_rows(&display))continue;
    unsigned top=bp_row_y(&display,row);"""),
        (b"""static void px_text(unsigned x0,unsigned top,const char *text,unsigned cols,uint32_t color,uint32_t background) {
  unsigned len=(unsigned)strlen(text);""",
         b"""static void px_text(unsigned x0,unsigned top,const char *text,unsigned cols,uint32_t color,uint32_t background) {
  unsigned rows=bp_safe_rows(&display),cell=14u*display.scale;
  if(!rows || top<bp_row_y(&display,0) || top>bp_row_y(&display,rows)-cell)return;
  unsigned len=(unsigned)strlen(text);"""),
        (b"""  unsigned cell=14*display.scale,cols=display.width/(6*display.scale);if(cols>119)cols=119;
  unsigned half=display.height/2;
  if(half<8+2*cell)return;
  unsigned budget=(half-8)/cell-2;""",
         b"""  unsigned cols=display.width/(6*display.scale);if(cols>119)cols=119;
  unsigned fit=bp_safe_rows(&display),half=fit/2;
  if(half<2)return;
  unsigned budget=half-2;"""),
        (b"  if(!n || display.height<(n+2)*cell+8)return;",
         b"  if(!n || fit<n+2)return;"),
        (b"""  unsigned top=display.height-(n+1)*cell-8,title=top-cell;
  if(banner_top && banner_top<title && banner_top<display.height)
    for(unsigned y=banner_top;y<title;++y) {""",
         b"""  unsigned title=bp_row_y(&display,fit-n-1);
  unsigned clear_top=banner_top>bp_row_y(&display,0)?banner_top:bp_row_y(&display,0);
  if(banner_top && clear_top<title)
    for(unsigned y=clear_top;y<title;++y) {"""),
        (b"px_text(0,top+i*cell,r,cols,color,0xff0d1117);",
         b"px_text(0,bp_row_y(&display,fit-n+i),r,cols,color,0xff0d1117);"),
        (b"unsigned top=48u*14u*display.scale+ST_BAND_PAD;",
         b"unsigned top=bp_row_y(&display,48u)+ST_BAND_PAD;"),
        (b"if(top+420u>display.height)return;",
         b"if(!bp_safe_rows(&display) || top+420u>bp_row_y(&display,bp_safe_rows(&display)))return;"),
        (b"""  unsigned padH=(unsigned)((uint64_t)padW*20320/30480),padY=display.height*45/100;
  if(padY+padH+8>=display.height)return;""",
         b"""  unsigned padH=(unsigned)((uint64_t)padW*20320/30480),padY=display.height*45/100+bp_row_y(&display,0);
  if(!bp_safe_rows(&display) || padY+padH+8>=bp_row_y(&display,bp_safe_rows(&display)))return;"""),
    ):
        src = replace_once(src, old, new)
    return src

BANNER_SELECTION = b"""
// Stable within each priority class; continuation rows inherit their header.
static unsigned bp_banner_priority(const char *s, unsigned previous) {
  if (s[0]==' ') return previous;
  if (!strncmp(s,"SHOT",4) || !strncmp(s,"T0 ",3) ||
      !strncmp(s,"T0+",3) || !strncmp(s,"EXIT",4) ||
      !strncmp(s,"PROC",4) || !strncmp(s,"SB ",3) ||
      !strncmp(s,"PIX ",4) || !strncmp(s,"PIX+",4)) return 0;
  if (!strncmp(s,"CRASH",5) || !strncmp(s,"REASON",6) ||
      !strncmp(s,"PANIC",5) || !strncmp(s,"XR",2) ||
      (s[0]=='T' && s[1]>='1' && s[1]<='3' && s[2]==' ')) return 1;
  if (!strncmp(s,"UFS",3) || !strncmp(s,"SCHED",5)) return 2;
  if (s[0]=='T' && s[1]>='1' && s[1]<='3' && s[2]=='+') return 5;
  if (!strncmp(s,"GPU",3)) return 4;
  return 3;
}
static unsigned bp_banner_select(char rows[][120], unsigned n, unsigned budget) {
  unsigned priority[64], previous=2;
  for (unsigned i=0;i<n;++i) {
    previous=bp_banner_priority(rows[i],previous);
    priority[i]=previous;
  }
  for (unsigned i=1;i<n;++i) {
    char row[120]; unsigned p=priority[i],j=i;
    memcpy(row,rows[i],120);
    while (j && priority[j-1]>p) {
      memcpy(rows[j],rows[j-1],120); priority[j]=priority[j-1]; --j;
    }
    memcpy(rows[j],row,120); priority[j]=p;
  }
  unsigned kept=n<budget?n:budget;
  return kept;
}
"""

PIX_ROWS = b"""
static unsigned bp_pix_rows(char rows[][120], const struct nuwa_pix *p, unsigned cols) {
  snprintf(rows[0],120,"PIX bk=%u so=%u unk=%u chg=%u",p->bk,p->so,p->unk,p->chg);
  if (!p->valid && !p->w) return 1;
  if (p->valid) {
    int len=snprintf(rows[1],120,"PIX+ w=%u h=%u st=%llx fmt=%08x crc=%08x nz=%u uc=%u",
      p->w,p->h,(unsigned long long)p->st,p->fmt,p->crc,p->nz,p->uc);
    if (len>(int)cols)
      snprintf(rows[1],120,"PIX+ w=%u h=%u st=%llx fmt=%08x crc=%08x nz=%u",
        p->w,p->h,(unsigned long long)p->st,p->fmt,p->crc,p->nz);
  } else snprintf(rows[1],120,"PIX+ w=%u h=%u st=%llx fmt=%08x crc=- nz=- uc=-",
      p->w,p->h,(unsigned long long)p->st,p->fmt);
  return 2;
}
"""

RETIRE_ROWS = b"""
// Independent relaxed samples; the last-returned generation and count are
// not an atomic pair. g is the latest allocated generation, not an in-flight
// request identity and not evidence of notification or userspace consumption.
extern volatile uint32_t nuwa_rg_entered,nuwa_rg_returned,nuwa_rg_returned_generation;
static void bp_rg_row(char *out, size_t size) {
  unsigned entered=__atomic_load_n(&nuwa_rg_entered,__ATOMIC_RELAXED);
  unsigned returned=__atomic_load_n(&nuwa_rg_returned,__ATOMIC_RELAXED);
  unsigned last=__atomic_load_n(&nuwa_rg_returned_generation,__ATOMIC_RELAXED);
  snprintf(out,size,"RG en=%u ret=%u g=%u last=%u",entered,returned,entered,last);
}
"""

# nuwa-sb-stack=<seconds>: one-shot lsd thread snapshot. The state and the
# buffer are declared before the banner (which renders them) and the helpers before
# touch_monitor (which arms and takes the snapshot).
SHOT_STATE = b"""
// nuwa-sb-stack=<seconds>: one-shot lsd thread snapshot. One static MiB,
// page aligned; every field is written by the monitor thread only.
#define BP_SHOT_BUF (1u << 20)
#define BP_SHOT_NO_PID 1000u     // no confirmed positive pid, or that pid no longer names lsd
#define BP_SHOT_INTEGRITY 1001u  // BEGIN, bounds, container balance or BUFFER_END failed
#define BP_SHOT_IDENTITY 1002u   // container count, pid, unique id or process name mismatch
#define BP_SHOT_NO_PAINT 1003u   // the pending row was never painted, so the stackshot was not called
#define BP_SHOT_PAINT_WAIT 60u   // seconds to wait for the pending row before giving up
#define BP_SHOT_LONG_MS 1000u    // durations above this append "to"
#define BP_SHOT_BEGIN 0x59a25807u
#define BP_SHOT_END 0xf19158edu
#define BP_SHOT_CONTAINER_BEGIN 0x13u
#define BP_SHOT_CONTAINER_END 0x14u
#define BP_SHOT_ARRAY 0x11u
#define BP_SHOT_ARRAY_PAD0 0x20u
#define BP_SHOT_LOADINFO64 0x31u
#define BP_SHOT_TASK_CONTAINER 0x903u
#define BP_SHOT_THREAD_CONTAINER 0x904u
#define BP_SHOT_TRANSITIONING_TASK 0x931u
#define BP_SHOT_TASK_SNAPSHOT 0x905u
#define BP_SHOT_THREAD_SNAPSHOT 0x906u
#define BP_SHOT_SHAREDCACHE_LOADINFO 0x908u
#define BP_SHOT_USER_STACKFRAME64 0x90du
#define BP_SHOT_KERN_STACKLR64 0x914u
#define BP_SHOT_USER_STACKLR64 0x916u
#define BP_SHOT_TH_WAIT 0x01u
#define BP_SHOT_SHARED_SYSTEM 0x40000000u // kTaskSharedRegionSystem
#define BP_SHOT_TRUNC_USER 0x8000u      // kThreadTruncUserBT
#define BP_SHOT_THREADS 4u
#define BP_SHOT_USER_PCS 12u
#define BP_SHOT_KERN_PCS 2u
struct bp_shot_thread {
  uint64_t continuation, user[BP_SHOT_USER_PCS], kern[BP_SHOT_KERN_PCS];
  unsigned users, kerns, have_user, truncated;
};
struct bp_shot_sample {
  uint64_t cache_slide, binary_base;
  unsigned total, wait, have_cache, have_binary;
  struct bp_shot_thread threads[BP_SHOT_THREADS];
};
static uint8_t bp_shot_buf[BP_SHOT_BUF] __attribute__((aligned(4096)));
static struct bp_shot_sample bp_shot_result;
static unsigned bp_shot_armed, bp_shot_seq, bp_shot_beat, bp_shot_armed_at;
static unsigned bp_shot_pid, bp_shot_rc, bp_shot_ms, bp_shot_to;
static uint64_t bp_shot_uid;
// The pending row is expected for bp_shot_pending_seq and is confirmed only by the paint
// path's own record in bp_shot_painted. Nothing infers "it should have been painted".
static unsigned bp_shot_pending_seq, bp_shot_painted;
static char bp_shot_pending_row[24];
static void bp_shot_paint_row(const char *row);
static unsigned bp_shot_format(char rows[][120], const struct bp_shot_sample *s,
                               uint64_t ks, unsigned rc, unsigned late);
"""

# Helpers, inserted before touch_monitor. The call is made from the monitor thread,
# after touch_overlay() has returned and released render_busy, and before the 30 ms
# wait: no recorder, overlay or process-list lock is held. The stackshot takes its own
# subsystem lock (try-lock only) and disables interrupts around the snapshot trap for a
# window with no upper bound, so the counter delta is measured and shown. Nothing calls
# it before the banner's paint path has stored the pending row: no pixel, no call.
# The parser reads recorded addresses, not task memory. "w=n" means every
# thread record carried SS_TH_WAIT at that instant; it does not prove a deadlock.
SHOT_PROBE = b"""
struct bp_shot_item { uint32_t type; uint32_t size; uint64_t flags; };
// osfmk/kern/kcdata.h: items are 16-byte aligned and item->size already includes the
// padding of the payload, so only the leading fields below are read.
struct bp_shot_task_snapshot {
  uint64_t unique_pid, ss_flags, user_time, system_time, p_start_sec, task_size, max_resident_size;
  uint32_t suspend_count, faults, pageins, cow_faults, was_throttled, did_throttle, latency_qos;
  int32_t pid;
  char comm[32];
} __attribute__((packed));
struct bp_shot_thread_snapshot {
  uint64_t tid, wait_event, continuation, total_syscalls, voucher, dqserialnum;
  uint64_t user_time, sys_time, ss_flags, last_run_time, last_made_runnable_time;
  uint32_t state, sched_flags;
  int16_t base_priority, sched_priority;
  uint8_t eqos, rqos, rqos_override, io_tier;
} __attribute__((packed));
static int bp_shot_name_is(const char *text, const char *want, unsigned cap) {
  for (unsigned i = 0; i < cap; ++i) {
    if (text[i] != want[i]) return 0;
    if (!text[i]) return 1;
  }
  return 0;
}
static uint64_t bp_shot_word(const unsigned char *data) {
  uint64_t word;
  memcpy(&word, data, sizeof(word));
  return word;
}

// KCData array flags carry element type in the high word and count in the low word.
// Legacy arrays infer the tail padding from count and known stride; PADn declares it.
static int bp_shot_elements(const struct bp_shot_item *item, unsigned stride, unsigned *count) {
  unsigned type = item->type;
  if (type != BP_SHOT_ARRAY && (type & ~15u) != BP_SHOT_ARRAY_PAD0) {
    if (item->size != ((stride + 15u) & ~15u)) return 0;
    *count = 1;
    return 1;
  }
  *count = (uint32_t)item->flags;
  if (!*count) return item->size == 0 && (type == BP_SHOT_ARRAY || type == BP_SHOT_ARRAY_PAD0);
  if (*count > item->size / stride) return 0;
  unsigned padding = item->size - *count * stride;
  return type == BP_SHOT_ARRAY ? padding < 16 : padding == (type & 15u);
}
// Whole-buffer check: BEGIN first, every item inside bytes_traced, containers balanced
// and matched by identifier, exactly one ordinary task container carrying our unique id,
// exactly one task snapshot agreeing on pid, unique id and name, BUFFER_END last.
static unsigned bp_shot_parse(unsigned pid, uint64_t uid, unsigned bytes, struct bp_shot_sample *out) {
  if (bytes < sizeof(struct bp_shot_item) || bytes > BP_SHOT_BUF) return BP_SHOT_INTEGRITY;
  const unsigned char *const begin = bp_shot_buf, *const end = begin + bytes;
  const unsigned char *at = begin;
  uint32_t depth = 0, container[8];
  uint64_t identity[8];
  struct bp_shot_sample sample = {0};
  struct bp_shot_thread thread = {0};
  uint64_t system_slide = 0, task_flags = 0;
  int task_depth = -1, header = 1, ended = 0;
  unsigned tasks = 0, snapshots = 0, have_system = 0, have_thread = 0, waiting = 0;
  while ((size_t)(end - at) >= sizeof(struct bp_shot_item)) {
    const struct bp_shot_item *item = (const struct bp_shot_item *)at;
    const unsigned char *data = at + sizeof(*item);
    if (header) {
      if (item->type != BP_SHOT_BEGIN || item->size != 0) return BP_SHOT_INTEGRITY;
      header = 0;
    } else if (item->type == BP_SHOT_END) {
      if (item->size != 0) return BP_SHOT_INTEGRITY;
      at = data;
      ended = 1;
      break;
    }
    if ((item->size & 15u) || (size_t)item->size > (size_t)(end - data)) return BP_SHOT_INTEGRITY;
    if (item->type == BP_SHOT_CONTAINER_BEGIN) {
      if (item->size < sizeof(uint32_t) || depth >= 8) return BP_SHOT_INTEGRITY;
      memcpy(&container[depth], data, sizeof(uint32_t));
      identity[depth] = item->flags;
      if (container[depth] == BP_SHOT_TRANSITIONING_TASK && item->flags == uid) return BP_SHOT_IDENTITY;
      if (container[depth] == BP_SHOT_TASK_CONTAINER && item->flags == uid) { ++tasks; task_depth = (int)depth; }
      if (task_depth >= 0 && (int)depth == task_depth + 1 && container[depth] == BP_SHOT_THREAD_CONTAINER) {
        memset(&thread, 0, sizeof(thread));
        have_thread = waiting = 0;
      }
      ++depth;
    } else if (item->type == BP_SHOT_CONTAINER_END) {
      if (!depth || identity[depth - 1] != item->flags) return BP_SHOT_INTEGRITY;
      --depth;
      if (task_depth >= 0 && (int)depth == task_depth + 1 &&
          container[depth] == BP_SHOT_THREAD_CONTAINER && have_thread) {
        if (waiting) {
          if (sample.wait < BP_SHOT_THREADS) sample.threads[sample.wait] = thread;
          ++sample.wait;
        }
        ++sample.total;
      }
      if (task_depth >= 0 && (uint32_t)task_depth == depth) task_depth = -1;
    } else {
      unsigned type = item->type, count;
      if (type == BP_SHOT_ARRAY || (type & ~15u) == BP_SHOT_ARRAY_PAD0) type = item->flags >> 32;
      const int in_task = task_depth >= 0 && (int)depth == task_depth + 1;
      const int in_thread = task_depth >= 0 && (int)depth == task_depth + 2 &&
        container[depth - 1] == BP_SHOT_THREAD_CONTAINER;
      if (item->type == BP_SHOT_SHAREDCACHE_LOADINFO && (!depth || in_task)) {
        if (item->size < 32) return BP_SHOT_INTEGRITY; // padded v1 has 24 bytes of data
        if (in_task) {
          sample.cache_slide = bp_shot_word(data);
          sample.have_cache = 1;
        } else {
          system_slide = bp_shot_word(data);
          have_system = 1;
        }
      } else if (in_task && type == BP_SHOT_LOADINFO64) {
        if (!bp_shot_elements(item, 24, &count)) return BP_SHOT_INTEGRITY;
        // dyld's first UUID entry is the main image (also the kernel's one-entry fallback).
        if (count && !sample.have_binary) {
          sample.have_binary = 1;
          sample.binary_base = bp_shot_word(data);
        }
      } else if (in_task && item->type == BP_SHOT_TASK_SNAPSHOT) {
        const struct bp_shot_task_snapshot *task = (const void *)data;
        if (item->size < sizeof(*task)) return BP_SHOT_INTEGRITY;
        if (++snapshots > 1 || task->unique_pid != uid || task->pid != (int32_t)pid ||
            !bp_shot_name_is(task->comm, "lsd", sizeof(task->comm))) return BP_SHOT_IDENTITY;
        task_flags = task->ss_flags;
      } else if (in_thread && item->type == BP_SHOT_THREAD_SNAPSHOT) {
        const struct bp_shot_thread_snapshot *snap = (const void *)data;
        // thread_snapshot_v2 (padded) and v3 are 112 bytes, v4 is 128; state is at +88.
        if (have_thread || (item->size != 112 && item->size != 128)) return BP_SHOT_INTEGRITY;
        have_thread = 1;
        thread.continuation = snap->continuation; // already VM_KERNEL_UNSLIDE'd by the producer
        thread.truncated = (snap->ss_flags & BP_SHOT_TRUNC_USER) != 0;
        waiting = (snap->state & BP_SHOT_TH_WAIT) != 0;
      } else if (in_thread && (type == BP_SHOT_USER_STACKFRAME64 || type == BP_SHOT_USER_STACKLR64 ||
                               type == BP_SHOT_KERN_STACKLR64)) {
        unsigned stride = type == BP_SHOT_USER_STACKFRAME64 ? 16 : 8;
        if (!bp_shot_elements(item, stride, &count)) return BP_SHOT_INTEGRITY;
        if (type != BP_SHOT_KERN_STACKLR64) thread.have_user = 1;
        unsigned *used = type == BP_SHOT_KERN_STACKLR64 ? &thread.kerns : &thread.users;
        unsigned limit = type == BP_SHOT_KERN_STACKLR64 ? BP_SHOT_KERN_PCS : BP_SHOT_USER_PCS;
        uint64_t *pc = type == BP_SHOT_KERN_STACKLR64 ? thread.kern : thread.user;
        for (unsigned i = 0; i < count && *used + i < limit; ++i)
          pc[*used + i] = bp_shot_word(data + i * stride);
        *used += count;
      }
    }
    at = data + item->size;
  }
  if (!ended || header || depth || at != end) return BP_SHOT_INTEGRITY;
  if (tasks != 1 || snapshots != 1) return BP_SHOT_IDENTITY;
  if (!sample.have_cache && have_system && (task_flags & BP_SHOT_SHARED_SYSTEM)) {
    sample.have_cache = 1;
    sample.cache_slide = system_slide;
  }
  *out = sample;
  return 0;
}
static void bp_shot_hex(char out[17], int present, uint64_t value, unsigned digits) {
  if (!present) { out[0] = '-'; out[1] = 0; return; }
  const char hex[] = "0123456789abcdef";
  out[digits] = 0;
  while (digits) { out[--digits] = hex[value & 15u]; value >>= 4; }
}
static void bp_shot_base(char out[17], const struct bp_shot_sample *s, unsigned digits) {
  if (s->have_binary && !s->binary_base) { memcpy(out, "0!", 3); return; }
  bp_shot_hex(out, s->have_binary, s->binary_base, digits);
}
static unsigned bp_shot_format(char rows[][120], const struct bp_shot_sample *s,
                               uint64_t ks, unsigned rc, unsigned late) {
  char k[17], sc[17], sb[17];
  if (rc) {
    snprintf(rows[0], 120, "SHOT lsd n=- w=- r=%u ks=- sc=- sb=-%s", rc, late ? " to" : "");
    return 1;
  }
  bp_shot_hex(k, 1, ks, 8);
  bp_shot_hex(sc, s->have_cache, s->cache_slide, 8);
  bp_shot_base(sb, s, 8);
  snprintf(rows[0], 120, "SHOT lsd n=%u w=%u r=0 ks=%s sc=%s sb=%s%s",
    s->total, s->wait, k, sc, sb, late ? " to" : "");
  for (unsigned i = 0; i < BP_SHOT_THREADS; ++i) {
    char *row = rows[1 + i];
    if (i >= s->wait) { snprintf(row, 120, "T%u -", i); continue; }
    const struct bp_shot_thread *t = &s->threads[i];
    char top[24], pcs[40] = "-";
    if (t->continuation) {
      bp_shot_hex(k, 1, t->continuation, 16);
      snprintf(top, sizeof(top), "C=%s", k);
    } else {
      bp_shot_hex(k, t->kerns > 0, t->kern[0], 10);
      bp_shot_hex(sc, t->kerns > 1, t->kern[1], 10);
      snprintf(top, sizeof(top), "K=%.10s,%.10s", k, sc);
    }
    // iOS arm64 user VA fits in 36 bits. K uses the low 40 of a canonical kernel VA.
    for (unsigned j = 0; j < t->users && j < 4; ++j) {
      bp_shot_hex(k, 1, t->user[j], 9);
      memcpy(pcs + 10 * j, k, 10);
      if (j) pcs[10 * j - 1] = ',';
    }
    char frames[12] = "-";
    if (t->have_user) snprintf(frames, sizeof(frames), "%u", t->users);
    snprintf(row, 120, "T%u %s U=%s f=%s%s", i, top, pcs, frames,
      t->users > 4 || t->truncated ? "!" : "");
  }
  unsigned n = 5;
  if ((ks >> 32) || (s->binary_base >> 32) || (s->have_cache && (s->cache_slide >> 32))) {
    bp_shot_hex(k, 1, ks, 16);
    bp_shot_base(sb, s, 16);
    bp_shot_hex(sc, 1, s->cache_slide, 16);
    snprintf(rows[5], 120, "SHOT2 ks=%s sb=%s%s%s", k, sb,
      s->have_cache && (s->cache_slide >> 32) ? " sc=" : "",
      s->have_cache && (s->cache_slide >> 32) ? sc : "");
    n = 6;
  }
  for (unsigned i = 0; i < BP_SHOT_THREADS && i < s->wait; ++i) {
    const struct bp_shot_thread *t = &s->threads[i];
    for (unsigned start = 4; start < t->users && start < BP_SHOT_USER_PCS; start += 4) {
      char pcs[40] = "";
      for (unsigned j = start; j < t->users && j < start + 4 && j < BP_SHOT_USER_PCS; ++j) {
        bp_shot_hex(k, 1, t->user[j], 9);
        memcpy(pcs + 10 * (j - start), k, 10);
        if (j > start) pcs[10 * (j - start) - 1] = ',';
      }
      snprintf(rows[n++], 120, "T%u+%u U=%s", i, start, pcs);
    }
  }
  return n;
}
extern uint64_t proc_uniqueid(struct proc *);
static unsigned bp_shot_resolve(unsigned pid, uint64_t *uid) {
  char name[32];
  if (!pid || pid > 0x7fffffffu) return 0;
  struct proc *p = proc_find((int)pid);
  if (!p) return 0;
  *uid = proc_uniqueid(p);
  proc_name((int)pid, name, sizeof(name));
  proc_rele(p);
  return bp_shot_name_is(name, "lsd", sizeof(name));
}
// Runs before touch_overlay() so this pass is eligible to repaint. Whether the pending
// row really reaches the panel is not decided here: only bp_shot_paint_row() records it.
static void bp_shot_arm(unsigned now) {
  uint64_t uid = 0;
  unsigned pid = __atomic_load_n(&bp_proc_pid[2], __ATOMIC_RELAXED);
  ++bp_shot_seq;
  bp_shot_armed = 0;
  bp_shot_pending_seq = 0;
  __atomic_store_n(&bp_shot_painted, 0, __ATOMIC_RELAXED);
  bp_shot_ms = bp_shot_to = 0;
  if (!pid || !bp_shot_resolve(pid, &uid)) {
    bp_shot_rc = BP_SHOT_NO_PID;
    __atomic_store_n(&bp_shot_beat, (bp_shot_seq << 8) | 3u, __ATOMIC_RELEASE);
    printf("nuwa-sb-stack: seq=%u pid=%u rc=%u not attempted\\n", bp_shot_seq, pid, bp_shot_rc);
    return;
  }
  bp_shot_pid = pid;
  bp_shot_uid = uid;
  bp_shot_rc = 0;
  snprintf(bp_shot_pending_row, sizeof(bp_shot_pending_row), "SHOT pending %u", bp_shot_seq);
  bp_shot_pending_seq = bp_shot_seq;
  bp_shot_armed = 1;
  bp_shot_armed_at = now;
  __atomic_store_n(&bp_shot_beat, (bp_shot_seq << 8) | 1u, __ATOMIC_RELEASE);
}
// Called by the banner's row loop for every row it is about to store: after the yield
// check, and only for rows that survived the height and budget selection. This is the
// only record of "the pending row was painted"; nothing infers it from the flags.
static void bp_shot_paint_row(const char *row) {
  if (bp_shot_pending_seq && !strcmp(row, bp_shot_pending_row))
    __atomic_store_n(&bp_shot_painted, bp_shot_pending_seq, __ATOMIC_RELEASE);
}
// The gate itself: without the paint path's record for this sequence there is no call.
static int bp_shot_may_call(void) {
  return bp_shot_pending_seq && bp_shot_seq == bp_shot_pending_seq &&
         __atomic_load_n(&bp_shot_painted, __ATOMIC_ACQUIRE) == bp_shot_seq;
}
static uint64_t bp_shot_ticks(void) {
  uint64_t ticks;
  __asm__ volatile("isb\\n\\tmrs %0, cntpct_el0" : "=r"(ticks));
  return ticks;
}
static uint64_t bp_shot_frequency(void) {
  uint64_t frequency;
  __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
  return frequency ? frequency : 19200000;
}
static void bp_shot_take(unsigned now) {
  uint64_t start;
  unsigned bytes = 0, rc;
  if (!bp_shot_armed) return;
  if (!bp_shot_may_call()) {
    // Painting only. The pending row has not been stored yet, so the stackshot is not
    // called; a later pass may paint it. Give up after BP_SHOT_PAINT_WAIT seconds.
    if (now - bp_shot_armed_at < BP_SHOT_PAINT_WAIT) return;
    bp_shot_armed = 0;
    bp_shot_pending_seq = 0;
    bp_shot_rc = BP_SHOT_NO_PAINT;
    __atomic_store_n(&bp_shot_beat, (bp_shot_seq << 8) | 3u, __ATOMIC_RELEASE);
    printf("nuwa-sb-stack: seq=%u pid=%u rc=%u not attempted: pending row never painted\\n",
      bp_shot_seq, bp_shot_pid, bp_shot_rc);
    return;
  }
  bp_shot_armed = 0;
  bp_shot_pending_seq = 0;
  start = bp_shot_ticks();
  rc = (unsigned)stack_snapshot_from_kernel((int)bp_shot_pid, bp_shot_buf, (uint32_t)sizeof(bp_shot_buf),
    (uint64_t)STACKSHOT_KCDATA_FORMAT | STACKSHOT_TRYLOCK | STACKSHOT_SAVE_LOADINFO, 0, 0, &bytes);
  bp_shot_ms = (unsigned)((bp_shot_ticks() - start) * 1000 / bp_shot_frequency());
  if (bp_shot_ms > BP_SHOT_LONG_MS) bp_shot_to = 1;
  if (rc == KERN_SUCCESS) rc = bp_shot_parse(bp_shot_pid, bp_shot_uid, bytes, &bp_shot_result);
  bp_shot_rc = rc;
  __atomic_store_n(&bp_shot_beat, (bp_shot_seq << 8) | (rc ? 3u : 2u), __ATOMIC_RELEASE);
  printf("nuwa-sb-stack: seq=%u pid=%u uid=%llx rc=%u n=%u w=%u ms=%u%s\\n", bp_shot_seq, bp_shot_pid,
    (unsigned long long)bp_shot_uid, rc, rc ? 0 : bp_shot_result.total,
    rc ? 0 : bp_shot_result.wait, bp_shot_ms, bp_shot_to ? " to" : "");
}
"""

# Put the temporary stackshot priority-0 block first, ahead of other priority-0 rows.
SHOT_ROWS = b"""
  {
    unsigned beat = __atomic_load_n(&bp_shot_beat, __ATOMIC_ACQUIRE);
    unsigned shot_seq = beat >> 8, shot_state = beat & 255u;
    if (shot_seq && shot_state == 1) {
      snprintf(rows[n++],120,"SHOT pending %u",shot_seq);
    } else if (shot_seq) {
      unsigned shot_rc = __atomic_load_n(&bp_shot_rc, __ATOMIC_RELAXED);
      n += bp_shot_format(rows + n, &bp_shot_result, vm_kernel_slide, shot_rc, bp_shot_to);
    }
  }
"""


def replace_once(src, anchor, replacement):
    if src.count(anchor) != 1:
        raise ValueError(f"r35l renderer anchor changed: {anchor!r}")
    return src.replace(anchor, replacement, 1)


SMP_OBSERVE_FORMAT = b"""
// The gate admits only logical CPU 1 (ADT reg 0x100).
extern volatile uint32_t armcpu_smp_on_state[8],armcpu_smp_on_attempts[8],armcpu_smp_seen_aff_valid[8];
extern volatile uint64_t armcpu_smp_on_target[8],armcpu_smp_seen_aff[8];

static void bp_smp_entry_values(char rc[12], char aff[11]) {
  unsigned state=__atomic_load_n(&armcpu_smp_on_state[1],__ATOMIC_ACQUIRE);
  if(state==2)
    snprintf(rc,12,"%d",__atomic_load_n(&armcpu_smp_psci_rc[1],__ATOMIC_RELAXED));
  else snprintf(rc,12,"%s",state==1?"nc":"-");
  if(__atomic_load_n(&armcpu_smp_seen_aff_valid[1],__ATOMIC_ACQUIRE))
    snprintf(aff,11,"%llx",(unsigned long long)__atomic_load_n(&armcpu_smp_seen_aff[1],__ATOMIC_RELAXED));
  else snprintf(aff,11,"-");
}

static void bp_smp_entry_page(char *out, size_t len) {
  unsigned attempts=__atomic_load_n(&armcpu_smp_on_attempts[1],__ATOMIC_ACQUIRE);
  char to[11]="-",rc[12],aff[11],fail[16]="";
  if(attempts)
    snprintf(to,sizeof(to),"%llx",(unsigned long long)__atomic_load_n(&armcpu_smp_on_target[1],__ATOMIC_RELAXED));
  unsigned f=armcpu_smp_fail[1];
  if(f)snprintf(fail,sizeof(fail),"!fail%u",f);
  bp_smp_entry_values(rc,aff);
  snprintf(out,len,"SMP %u/%x/%u c1=step%u%s n=%x t=%s rc=%s aff=%s",
    armcpu_smp_requested,armcpu_smp_running,armcpu_smp_conduit,armcpu_smp_step[1],fail,attempts,to,rc,aff);
}

static void bp_smp_entry_title(char *out, size_t len, const char *tag, unsigned now,
                               unsigned crashes, unsigned failed) {
  char rc[12],aff[11];
  (void)tag;
  bp_smp_entry_values(rc,aff);
  // Use the title slot so diagnostics and stacks keep exactly their original budget.
  snprintf(out,len," LIVE rc=%s aff=%s %us C%u E%u",rc,aff,now,crashes,failed);
}
"""


def add_smp_observe(src):
    anchor = b"extern volatile int32_t __attribute__((weak_import)) armcpu_smp_psci_rc[8];\n"
    src = replace_once(src, anchor, anchor + SMP_OBSERVE_FORMAT)
    return replace_once(replace_once(src, b"""      unsigned n=(unsigned)snprintf(b,sizeof(b),"SMP req=%u run=%u cond=%u boot=%x |",
        armcpu_smp_requested,armcpu_smp_running,armcpu_smp_conduit,armcpu_boot_mpidr&0xffffff);
      for(unsigned c=1;c<8&&n<sizeof(b)-14;++c)if(armcpu_smp_step[c]||armcpu_smp_psci_rc[c])
      {
        n+=(unsigned)snprintf(b+n,sizeof(b)-n," c%u=step%u",c,armcpu_smp_step[c]);
        if(armcpu_smp_fail[c]&&n<sizeof(b)-14)n+=(unsigned)snprintf(b+n,sizeof(b)-n,"!fail%u",armcpu_smp_fail[c]);
      }
""", b"      bp_smp_entry_page(b,sizeof(b));\n"), b"""  snprintf(head,sizeof head," UniXNU live diagnostics%s%s%s  t=%us  crashes=%u exits=%u",build_tag[0]?"  [":"",build_tag,
    build_tag[0]?"]":"",now,crashes,failed);""",
        b"  bp_smp_entry_title(head,sizeof head,build_tag,now,crashes,failed);")


def data_persist_row(src):
    anchor = b"static void ext_data_rows(void) {"
    src = replace_once(src, anchor, b"extern const char *volatile nuwa_data_persist_open_why;\n" + anchor)
    return replace_once(src, b"""  char a[48],b[48];
  snprintf(a,sizeof a,"DATA st=%u hdr=%u gpt=%x/%x lba=%llx",native_data_persist_state,native_data_persist_header,
    native_data_persist_gpt,native_data_persist_gpt_after,(unsigned long long)native_data_persist_first_lba);
""", b"""  char a[48]={0},b[48]={0};
  const char *why = nuwa_data_persist_open_why;
  snprintf(a,sizeof a,"DATA st=%u h=%u g=%x/%x why=%s l=%llx",
    native_data_persist_state,native_data_persist_header,native_data_persist_gpt,
    native_data_persist_gpt_after,why ? why : "-", (unsigned long long)native_data_persist_first_lba);
""")


def stage_channel(src):
    src = replace_once(src, b"#include <kern/boot_progress.h>\n", b"""#include <kern/boot_progress.h>
#include <kern/locks.h>
#include <mach/thread_info.h>
""")
    exit_hook = b"void boot_progress_exit(int pid,const char *name,int status,unsigned ns,uint64_t code) {\n"
    src = replace_once(src, exit_hook, b"""// The channel owns one thread reference until replacement or process exit.
static LCK_GRP_DECLARE(stage_group, "nuwa-display-stage");
static LCK_MTX_DECLARE(stage_lock, &stage_group);
static thread_t stage_thread;
static unsigned stage_pid;

void boot_progress_stage_publish(unsigned pid, struct thread *thread);
void boot_progress_stage_publish(unsigned pid, struct thread *thread) {
  thread_reference(thread);
  lck_mtx_lock(&stage_lock);
  thread_t old=stage_thread;
  stage_thread=thread;
  __atomic_store_n(&stage_pid,pid,__ATOMIC_RELEASE);
  lck_mtx_unlock(&stage_lock);
  if(old) thread_deallocate(old);
}

static unsigned bp_stage_name(char name[MAXTHREADNAMESIZE]) {
  if(!__atomic_load_n(&stage_pid,__ATOMIC_ACQUIRE)) return 0;
  lck_mtx_lock(&stage_lock);
  unsigned pid=__atomic_load_n(&stage_pid,__ATOMIC_RELAXED);
  if(pid) thread_get_thread_name(stage_thread,name);
  lck_mtx_unlock(&stage_lock);
  // XNU thread names are best-effort samples; hash and print the same prefix.
  name[40]='\\0';
  for(unsigned i=0;name[i];++i)
    if((unsigned char)name[i]<32 || (unsigned char)name[i]>126) name[i]='?';
  return name[0] ? pid : 0;
}

""" + exit_hook + b"""  if((unsigned)pid==__atomic_load_n(&stage_pid,__ATOMIC_ACQUIRE) && pid>0) {
    lck_mtx_lock(&stage_lock);
    thread_t old=stage_thread;
    stage_thread=THREAD_NULL;
    __atomic_store_n(&stage_pid,0,__ATOMIC_RELEASE);
    lck_mtx_unlock(&stage_lock);
    if(old) thread_deallocate(old);
  }
""")
    src = replace_once(src, b"  if(signature==banner_signature)return;\n", b"""  char stage_name[MAXTHREADNAMESIZE]={0};
  unsigned stage=bp_stage_name(stage_name);
  if(stage) {
    uint64_t stage_sig=stage;
    for(unsigned i=0;stage_name[i];++i)
      stage_sig=stage_sig*131ULL+(unsigned char)stage_name[i];
    signature+=stage_sig;
  }
  if(signature==banner_signature)return;
""")
    src = replace_once(src, b"  // Presentation cost: swaps in the last second",
        b"""  if(stage) snprintf(rows[n++],120,"STAGE pid=%u name=%.40s",stage,stage_name);
  // Presentation cost: swaps in the last second""")
    return replace_once(src, b'!strncmp(s,"LOAD",4)) return 0;',
                        b'!strncmp(s,"STAGE ",6) || !strncmp(s,"LOAD",4)) return 0;')


def remove_glyph_examples(src):
    # Retain the independent pixel comb and rules at their original positions.
    start = src.index(b"/*\n * nuwa r21: glyph path self test.")
    end = src.index(b"#define ST_BAND_PAD 8\n", start)
    src = replace_once(src, src[start:end],
                       b"/* Retain the r21 non-glyph pixel probes at their original positions. */\n")
    start = src.index(b"// One character cell with an explicit scale.")
    end = src.index(b"static void st_bar(", start)
    src = replace_once(src, src[start:end], b"")
    start = src.index(b'  const char *l1="0123456789"')
    end = src.index(b"  for(unsigned i=0;i<16;++i) st_bar(", start)
    return replace_once(src, src[start:end], b"  unsigned y=top+336;\n")


def retire_generation(src):
    anchor = b"static void draw(unsigned now) {"
    src = replace_once(src, anchor, RETIRE_ROWS + anchor)
    src = replace_once(src, b'!strncmp(s,"PIX ",4)',
                       b'!strncmp(s,"RG ",3) || !strncmp(s,"PIX ",4)')
    src = replace_once(src, b"  nuwa_rows();\n",
                       b"  nuwa_rows();\n  bp_rg_row(b,sizeof(b)); line(9,b,0xff00ffcc);\n")
    src = replace_once(src, b'  { char sb[32]; bp_sb_row(sb,sizeof sb); snprintf(rows[n++],120,"%s",sb); }\n',
                       b'  { char sb[32]; bp_sb_row(sb,sizeof sb); snprintf(rows[n++],120,"%s",sb); }\n'
                       b'  bp_rg_row(rows[n++],120);\n')
    anchor = b"  signature+=__atomic_load_n(&nuwa_pix_state.epoch,__ATOMIC_ACQUIRE)*262147ULL;\n"
    return replace_once(src, anchor, anchor + b"""  signature+=(uint64_t)__atomic_load_n(&nuwa_rg_entered,__ATOMIC_RELAXED)*2097169ULL
      +(uint64_t)__atomic_load_n(&nuwa_rg_returned,__ATOMIC_RELAXED)*4194319ULL
      +(uint64_t)__atomic_load_n(&nuwa_rg_returned_generation,__ATOMIC_RELAXED)*8388617ULL;
""")


def generate(src, *, mg_reset=False, smp_observe=False, pixsig=False):
    if sha256(src).hexdigest() != RENDERER_SHA:
        raise ValueError("expected the pinned r35l full renderer")
    src = remove_glyph_examples(src)
    # stack_snapshot_from_kernel and the STACKSHOT_* flags live in <kern/debug.h>
    # (XNU_KERNEL_PRIVATE), the same declaration kern_stackshot.c implements.
    src = replace_once(src, b"#include <kern/boot_progress.h>\n",
                       b"#include <kern/boot_progress.h>\n#include <kern/debug.h>\n")
    src = replace_once(src, b"static void crash_banner(unsigned now) {", b"""
// SpringBoard from the two-second process probe (nuwa_systemos.c:
// nuwa_pid1_sample -> nuwa_sb_sample), the same packed word the panic-safe
// summary reads: bit 63 seen, bit 62 live, bits 61..32 pid, bits 31..0 p_stat.
// A reader acquires one release store, so it never splits a live sample into a
// transient "gone".  A kernel without the probe reads as "never".
extern volatile uint64_t nuwa_sb_public __attribute__((weak_import));
static const char *bp_sb_state(unsigned stat) {
  static const char *const names[] = {"IDL","RUN","SLP","STP","ZMB"};
  return (stat>=1 && stat<=5)?names[stat-1]:"?";
}
static void bp_sb_row(char *out, size_t size) {
  uint64_t w=&nuwa_sb_public?__atomic_load_n(&nuwa_sb_public,__ATOMIC_ACQUIRE):0;
  if(!(w & (1ull<<63))) { snprintf(out,size,"SB never"); return; }
  if(!(w & (1ull<<62))) { snprintf(out,size,"SB gone"); return; }
  snprintf(out,size,"SB %u:%s",(unsigned)((w>>32)&0x3fffffffu),
    bp_sb_state((unsigned)(w & 0xffffffffu)));
}
// At most six characters including unit; a prefix denotes rounding down.
static void bp_short_value(char out[7], uint64_t value, const char *unit) {
  static const char prefix[] = " kMGTPE";
  unsigned p=0;
  if (value > (unit[0] ? 9999ULL : 999999ULL)) {
    do { value /= 1000; ++p; } while (value > 999 && p < 6);
    snprintf(out,7,"%llu%c%s",(unsigned long long)value,prefix[p],unit);
  } else snprintf(out,7,"%llu%s",(unsigned long long)value,unit);
}
static void crash_banner(unsigned now) {""")
    src = replace_once(src, b"  if(signature==banner_signature)return;",
        b"  signature+=(&nuwa_sb_public?__atomic_load_n(&nuwa_sb_public,__ATOMIC_ACQUIRE):0)*524287ULL;\n"
        b"  if(signature==banner_signature)return;")
    # The banner keeps only the rows this stage reads.  LOAD, the short UFS row and
    # the host_statistics64/UFS-tick reads that fed them are gone; the page still
    # carries UFS TIME (row 46) and the DATA rows.
    src = replace_once(src, b"""  // Where the time goes: scheduler ticks since the last paint (user/system/idle percent over all cores) and UFS work since then
  // (hashing/verification ms, transport read ms, 4 KiB blocks verified, read requests).
  {
    host_cpu_load_info_data_t load;mach_msg_type_number_t count=HOST_CPU_LOAD_INFO_COUNT;
    if(host_statistics64(&realhost,HOST_CPU_LOAD_INFO,(host_info_t)&load,&count)==KERN_SUCCESS) {
      uint32_t d[4]={load.cpu_ticks[CPU_STATE_USER]-banner_load[0],load.cpu_ticks[CPU_STATE_SYSTEM]-banner_load[1],
                     load.cpu_ticks[CPU_STATE_IDLE]-banner_load[2],load.cpu_ticks[CPU_STATE_NICE]-banner_load[3]};
      uint64_t sum=(uint64_t)d[0]+d[1]+d[2]+d[3];if(!sum)sum=1;
      for(unsigned i=0;i<4;++i)banner_load[i]=((uint32_t *)&load.cpu_ticks)[i];
      snprintf(rows[n++],120,"LOAD  user=%llu%% sys=%llu%% idle=%llu%% (ticks %llu)",(unsigned long long)(d[0]*100ULL/sum),
        (unsigned long long)(d[1]*100ULL/sum),(unsigned long long)(d[2]*100ULL/sum),(unsigned long long)sum);
    }
    if(&native_ufs_verify_ticks && &native_ufs_read_ticks) {
      uint64_t f=0;__asm__ volatile("mrs %0, cntfrq_el0":"=r"(f));if(!f)f=19200000;
      uint64_t v=native_ufs_verify_ticks,r=native_ufs_read_ticks,b=native_ufs_verified_blocks,q=native_ufs_block_reads;
      snprintf(rows[n++],120,"UFS   since last: verify=%llums read=%llums blocks=%llu reqs=%llu | total verify=%llums read=%llums reqs=%llu",
        (unsigned long long)((v-banner_ufs_v)*1000/f),(unsigned long long)((r-banner_ufs_r)*1000/f),(unsigned long long)(b-banner_ufs_b),
        (unsigned long long)(q-banner_ufs_n),(unsigned long long)(v*1000/f),(unsigned long long)(r*1000/f),(unsigned long long)q);
      banner_ufs_v=v;banner_ufs_r=r;banner_ufs_b=b;banner_ufs_n=q;
    }
  }
""", b"")
    src = replace_once(src, b"static uint64_t banner_copy_n,banner_signature,banner_ufs_v,banner_ufs_r,banner_ufs_n,banner_ufs_b;\n"
                            b"static uint32_t banner_load[4];\n",
                       b"static uint64_t banner_copy_n,banner_signature;\n")
    src = replace_once(src, b"  // They take only what the panel's height leaves after the rows below (load, UFS, scheduler, CPU, eight GPU rows, three panic rows).",
                       b"  // They take only what the panel's height leaves after the rows below (scheduler, CPU, eight GPU rows, three panic rows).")
    src = replace_once(src, b"""    snprintf(rows[n++],120,"SCHED 30ms sleeps since last: n=%llu mean_late_us=%llu max_late_us=%llu >50ms=%llu | irq timer=%llu ipi=%llu",
      (unsigned long long)(sn-banner_sleep_n),(unsigned long long)((ss-banner_sleep_sum)/dn),(unsigned long long)sm,
      (unsigned long long)(sl-banner_sleep_late),(unsigned long long)(ti-banner_tint),(unsigned long long)(ip-banner_ipi));""", b"""    char count[7],mean[7],max[7],late[7];
    bp_short_value(count,sn-banner_sleep_n,"");
    bp_short_value(mean,(ss-banner_sleep_sum)/dn,"us");
    bp_short_value(max,sm,"us");
    bp_short_value(late,sl-banner_sleep_late,"");
    (void)(ti-banner_tint); (void)(ip-banner_ipi);
    snprintf(rows[n++],120,"SCHED n=%s m=%s x=%s >50=%s",count,mean,max,late);""")
    # The TIMER sample existed only for the deleted row; the four counter reads go
    # with it.  Row 42 is now only the touch summary when that probe is requested.
    src = replace_once(src, b"""  if(&armcpu_irq_phase){
    uint64_t vct,cval,ctl,daif;
    __asm__ volatile("mrs %0,cntvct_el0" : "=r"(vct));
    __asm__ volatile("mrs %0,cntv_cval_el0" : "=r"(cval));
    __asm__ volatile("mrs %0,cntv_ctl_el0" : "=r"(ctl));
    __asm__ volatile("mrs %0,daif" : "=r"(daif));
    snprintf(b,sizeof(b),"TIMER vct=%llx cval=%llx ctl=%llx DAIF=%llx (read-only monitor sample)",vct,cval,ctl,daif);
    if(!(&native_touch_stage_req && native_touch_stage_req))line(42,b,0xffaaaaaa);
""", b"  if(&armcpu_irq_phase){\n")
    src = replace_once(src, b"extern kern_return_t host_statistics64(host_t host, host_flavor_t flavor, host_info_t info, mach_msg_type_number_t *count);\n", b"")
    src = replace_once(src, b'#include <string.h>\n', b"""#include <string.h>
struct proc;
extern struct proc *proc_find(int);
extern int proc_rele(struct proc *);
extern void proc_name(int, char *, int);
extern void psignal(struct proc *, int);
""")
    src = replace_once(src, b"static void touch_monitor(void *arg, wait_result_t result) {", b"""
// Only touch_monitor calls this, before acquiring render_busy.
// SpringBoard fills the PROC row; lsd names the stackshot target.  The other
// process labels belonged to the deleted PEER/SVC rows.
static void bp_proc_census(unsigned restart, unsigned now) {
  uint32_t sb=0, lsd=0;
  unsigned killed_pid=0;
  for (int pid=1;pid<=4096;++pid) {
    struct proc *p=proc_find(pid);
    if (!p) continue;
    char name[32];
    proc_name(pid,name,sizeof(name));
    if (!strcmp(name,"SpringBoard")) {
      sb=(uint32_t)pid;
      if (restart && !killed_pid) {
        killed_pid=(unsigned)pid;
        psignal(p,9);
      }
    }
    else if (!strcmp(name,"lsd")) lsd=(uint32_t)pid;
    proc_rele(p);
  }
  if (restart) {
    unsigned state=__atomic_load_n(&bp_sb_restart_state,__ATOMIC_RELAXED);
    unsigned failures=(state>>8)+(killed_pid ? 0u : 1u);
    __atomic_store_n(&bp_sb_restart_state,restart|(failures<<8),__ATOMIC_RELAXED);
    printf("nuwa-sb-restart: attempt=%u time=%u pid=%u psignal=%s\\n",
      restart,now,killed_pid,killed_pid ? "called" : "not-called");
  }
  __atomic_store_n(&bp_proc_pid[0],sb,__ATOMIC_RELAXED);
  __atomic_store_n(&bp_proc_pid[2],lsd,__ATOMIC_RELAXED);
  __atomic_fetch_add(&bp_proc_generation,1,__ATOMIC_RELEASE);
}
static void touch_monitor(void *arg, wait_result_t result) {""")
    src = replace_once(src, b"static void touch_monitor(void *arg, wait_result_t result) {",
                       SHOT_PROBE + b"static void touch_monitor(void *arg, wait_result_t result) {")
    src = replace_once(src, b"  for(;;) {\n    touch_overlay();", b"""  unsigned census_at=0, census_started=0, restart_at=0, restart_every=0;
  unsigned restart_count=0, restart_last=0;
  unsigned shot_at=0, shot_used=0;
  PE_parse_boot_argn("nuwa-sb-restart",&restart_at,sizeof(restart_at));
  PE_parse_boot_argn("nuwa-sb-restart-every",&restart_every,sizeof(restart_every));
  // One shot only: absent or zero disables it, values below 60 are raised to 60 and a
  // failed attempt is never retried.
  PE_parse_boot_argn("nuwa-sb-stack",&shot_at,sizeof(shot_at));
  if (restart_at && restart_at<60) restart_at=60;
  if (restart_every && restart_every<120) restart_every=120;
  if (shot_at && shot_at<60) shot_at=60;
  for(;;) {
    unsigned now=seconds();
    if (nprocs>0 && (!census_started || now-census_at>=10)) {
      unsigned restart=0;
      if (restart_at && restart_count<4 &&
          ((!restart_count && now>=restart_at) ||
           (restart_count && restart_every && now-restart_last>=restart_every))) {
        restart=++restart_count;
        restart_last=now;
      }
      bp_proc_census(restart,now);
      census_at=now; census_started=1;
    }
    if (shot_at && !shot_used && now>=shot_at) { shot_used=1; bp_shot_arm(now); }
    touch_overlay();
    bp_shot_take(now);""")
    anchor = b"char boot_progress_page_text[48][BP_COLS];"
    src = replace_once(src, anchor, SHOT_STATE + b"""static uint32_t bp_proc_pid[6], bp_proc_generation, bp_sb_restart_state;
// FDR exits are independent of the best-effort exit ring.
static uint64_t bp_fdr_exit;
// Diagnostic only: the display property readback, shown by the PROP row.
static uint16_t bp_dsp_properties;
void boot_progress_diag_set(uint8_t stage, uint8_t reason);
void boot_progress_diag_set(uint8_t stage, uint8_t reason) {
  // The callback-count row was deleted; the hook stays for the display ABI.
  (void)stage; (void)reason;
}
void boot_progress_prop_set(uint16_t properties);
void boot_progress_prop_set(uint16_t properties) {
  __atomic_store_n(&bp_dsp_properties,properties,__ATOMIC_RELAXED);
}
""" + anchor)
    src = replace_once(src, b"+gpu_sig*17ULL;", b"+gpu_sig*17ULL+__atomic_load_n(&bp_proc_generation,__ATOMIC_ACQUIRE)*65537ULL+__atomic_load_n(&bp_shot_beat,__ATOMIC_ACQUIRE)*131071ULL;")
    # The pending row is confirmed only after it has been stored by this loop: the record
    # sits past the yield check and past the height/budget selection, so a skipped pass,
    # a throttle, an unchanged signature or a clipped row cannot confirm anything.
    src = replace_once(src, b"""    if(__atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;
    const char *r=rows[i];""", b"""    if(__atomic_load_n(&display.yield_requested,__ATOMIC_ACQUIRE))return;
    const char *r=rows[i];
    bp_shot_paint_row(r);""")
    src = replace_once(src, b"static void crash_banner(unsigned now) {",
                       BANNER_SELECTION + b"static void crash_banner(unsigned now) {")
    start = src.index(b"  // SpringBoard's threads as the stack tracer")
    end = src.index(b"  {\n    uint64_t sn=sleep_n", start)
    src = src[:start] + b"  unsigned stack_rows=0;\n" + src[end:]
    src = replace_once(src,
        b"  if(!n)return;\n  unsigned cell=14*display.scale,cols=display.width/(6*display.scale);if(cols>119)cols=119;\n  if(display.height<(n+2)*cell+8)return;",
        b"""  unsigned cell=14*display.scale,cols=display.width/(6*display.scale);if(cols>119)cols=119;
  unsigned half=display.height/2;
  if(half<8+2*cell)return;
  unsigned budget=(half-8)/cell-2;
  if(budget>24)budget=24;
  n=bp_banner_select(rows,n,budget);
  // Existing diagnostic rows own the budget first; stacks use only the remainder.
  if(&boot_ui_trace_role_rows && n<budget) {
    static const unsigned roles[3]={1,3,0},limit[3]={8,7,6};
    for(unsigned k=0;k<3 && n<budget;++k) {
      unsigned room=budget-n;
      unsigned got=boot_ui_trace_role_rows(roles[k],rows+n,room<limit[k]?room:limit[k],k==0);
      n+=got;
    }
  }
  if(!n || display.height<(n+2)*cell+8)return;""")
    # The old DSP callback row is deleted; the optional RG row is added later.
    # The Data mount summary remains on row 39.
    start = src.index(b"  // Row 9: the Data mount result")
    end = src.index(b"#endif\n", start)
    src = src[:start] + src[end:]
    src = replace_once(src, b"  nuwa_rows();\n", b"""  nuwa_rows();
  uint64_t fdr = __atomic_load_n(&bp_fdr_exit,__ATOMIC_RELAXED);
  unsigned prop = __atomic_load_n(&bp_dsp_properties,__ATOMIC_RELAXED);
  if (fdr)
    snprintf(b,sizeof(b),"PROP %04x FDR %us st=%u sig=%u",prop,(unsigned)(fdr>>32),
      (unsigned)((fdr>>16)&0xffffu),(unsigned)(fdr&0xffu));
  else snprintf(b,sizeof(b),"PROP %04x FDR no exit seen",prop);
  line(10,b,0xff00ffcc);
""")
    src = replace_once(src, b"  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);\n  // Presentation cost: swaps in the last second", b"""  // exit_lock already protects both rings; XR describes only exit_ring.
  {
    char xr[80]="XR";
    for(unsigned i=0;i<exit_ring_count && i<1;++i) {
      const struct bp_exit_ring_entry *e=&exit_ring[i];
      char pc[9], part[48];
      if(e->pc_valid) snprintf(pc,sizeof(pc),"%08x",(unsigned)(e->pc&0xffffffffULL));
      else { pc[0]='-'; pc[1]=0; }
      snprintf(part,sizeof(part),"%s p%u %.9s %s sig=%u",
        i?" |":"",e->pid,e->comm,pc,e->sig&127u);
      strlcat(xr,part,sizeof(xr));
    }
    if(exit_ring_count) snprintf(rows[n++],120,"%s",xr);
  }
  __atomic_store_n(&exit_lock,0,__ATOMIC_RELEASE);
  // Presentation cost: swaps in the last second""")
    src = replace_once(src, b"  // Presentation cost: swaps in the last second", b"""  // PROC keeps only the live process count and SpringBoard's pid from the
  // ten-second census; the other labels were the PEER/SVC rows.
  {
    char value[12]="-";
    uint32_t sb=__atomic_load_n(&bp_proc_pid[0],__ATOMIC_RELAXED);
    if(sb) snprintf(value,sizeof(value),"%u",sb);
    snprintf(rows[n++],120,"PROC n=%d SB=%s",nprocs,value);
  }
  // SpringBoard's seen/live/pid/state from the two-second process probe: the
  // same packed word the panic-safe summary reads, refreshed every sample.
  // The row itself is placed first in the selectable group so it survives the
  // banner budget ahead of every other priority-0 row.
  // Presentation cost: swaps in the last second""")
    src = replace_once(src, b"  census_note(name,1);\n", b"""  if(name && !strcmp(name,"IOMFB_FDR_Loader")) {
    uint64_t fdr = ((uint64_t)seconds()<<32) | (((uint64_t)(unsigned)status&0xffffu)<<16) |
      ((unsigned)status&127u);
    __atomic_store_n(&bp_fdr_exit,fdr,__ATOMIC_RELAXED);
  }
  census_note(name,1);
""")
    src = replace_once(src, b"  if(signal || ns) {\n",
                       b'  if((signal || ns) && !(name && !strcmp(name,"IOMFB_FDR_Loader"))) {\n')
    src = replace_once(src, b"  char rows[48][120];unsigned n=0;\n",
                       b"  char rows[64][120];unsigned n=0;\n"
                       b"  { char sb[32]; bp_sb_row(sb,sizeof sb); snprintf(rows[n++],120,\"%s\",sb); }\n"
                       + SHOT_ROWS)
    if mg_reset:
        src = replace_once(src, anchor, b"extern uint32_t nuwa_mg_reset_diag;\n" + anchor)
        # The DSP row is gone; the memory-gate result rides the kept PROP row.
        src = replace_once(src, b"  nuwa_rows();\n", b"""  nuwa_rows();
  char mg[16] = "";
  uint32_t mr = __atomic_load_n(&nuwa_mg_reset_diag,__ATOMIC_RELAXED);
  if (mr & 0x400u) snprintf(mg,sizeof(mg)," MG skip");
  else if (mr & 0x100u)
    snprintf(mg,sizeof(mg)," MG r=%u/%u%s",mr&15u,(mr>>4)&15u,(mr&0x200u)?" j!":"");
""")
        src = replace_once(src, b'"PROP %04x FDR %us st=%u sig=%u",prop,(unsigned)(fdr>>32),',
                           b'"PROP %04x FDR %us st=%u sig=%u%s",prop,(unsigned)(fdr>>32),')
        src = replace_once(src, b'(unsigned)((fdr>>16)&0xffffu),(unsigned)(fdr&0xffu));',
                           b'(unsigned)((fdr>>16)&0xffffu),(unsigned)(fdr&0xffu),mg);')
        src = replace_once(src, b'"PROP %04x FDR no exit seen",prop);',
                           b'"PROP %04x FDR no exit seen%s",prop,mg);')
    if pixsig:
        anchor = b"#include <string.h>\n"
        src = replace_once(src, anchor, anchor + b'#include "NuwaPixelSig.h"\n')
        anchor = b"static void crash_banner(unsigned now) {"
        src = replace_once(src, anchor, PIX_ROWS + anchor)
        anchor = b"  if(signature==banner_signature)return;"
        src = replace_once(src, anchor, b"""  signature+=__atomic_load_n(&nuwa_pix_state.epoch,__ATOMIC_ACQUIRE)*262147ULL;
""" + anchor)
        anchor = b'    snprintf(rows[n++],120,"PROC n=%d SB=%s",nprocs,value);\n  }\n'
        src = replace_once(src, anchor, anchor + b"""  {
    struct nuwa_pix p;
    if (nuwa_pix_read(&nuwa_pix_state,&p))
      n+=bp_pix_rows(rows+n,&p,cols<78?cols:78);
  }
""")
        src = retire_generation(src)
    if smp_observe:
        src = add_smp_observe(src)
    else:
        src = replace_once(src, b"""  snprintf(head,sizeof head," UniXNU live diagnostics%s%s%s  t=%us  crashes=%u exits=%u",build_tag[0]?"  [":"",build_tag,
    build_tag[0]?"]":"",now,crashes,failed);""",
                           b'  snprintf(head,sizeof head," UniXNU live diagnostics  t=%us  crashes=%u exits=%u",now,crashes,failed);')
    src = replace_once(src, b'"[nuwa-r35] t=%us m=%llu np=%d i=%us q=%llu l=%u r=%d f=%u"',
                       b'"t=%us m=%llu np=%d i=%us q=%llu l=%u r=%d f=%u"')
    src = replace_once(src, b'"[nuwa-r35] t=%us m=%llu np=%d"',
                       b'"t=%us m=%llu np=%d"')
    return margin_renderer(src)
