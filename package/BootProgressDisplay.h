// SPDX-License-Identifier: MIT
#ifndef SHENG_BOOT_PROGRESS_DISPLAY_H
#define SHENG_BOOT_PROGRESS_DISPLAY_H
#include "Font.h"
static const uint64_t font[] = GLYPH_FONT;
struct bp_display {
  uintptr_t frame;
  unsigned bound, width, height, stride, scale;
  unsigned yield_requested;
  unsigned bar_drawn_px, bar_permille;
  char previous[48][BP_COLS];
  uint32_t colors[48][2];
};
static inline void bp_clean_dcache_range(uintptr_t start, size_t len) {
#ifdef __aarch64__
  if (!len) return;
  for (uintptr_t p = start & ~63ULL, end = (start + len + 63ULL) & ~63ULL; p < end; p += 64ULL) {
    __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
  }
  __asm__ volatile("dsb sy" ::: "memory");
#else
  (void)start; (void)len;
#endif
}
static inline int bp_capsule_inside(unsigned lx, unsigned ly, unsigned barW, unsigned barH) {
  const unsigned R = barH / 2u;
  if (lx < R) {
    const int dx = (int)(R - 1u - lx);
    const int dy = (int)ly - (int)R;
    return (dx * dx + dy * dy) <= (int)(R * R);
  }
  if (lx >= barW - R) {
    const int dx = (int)(lx - (barW - R));
    const int dy = (int)ly - (int)R;
    return (dx * dx + dy * dy) <= (int)(R * R);
  }
  return 1;
}
/* Minimal Apple-style incremental dirty-rect progress bar beneath UEFI Apple logo.
 * Never clears screen or touches logo pixels; only writes newly advanced columns & cleans their cache lines. */
static void bp_bar_step(struct bp_display *d, unsigned permille) {
  if (!d || !d->bound || __atomic_load_n(&d->yield_requested, __ATOMIC_ACQUIRE)) return;
  if (d->width < 200u || d->height < 200u || d->stride < d->width * 4u) return;
  if (permille > 1000u) permille = 1000u;
  const unsigned barW = (d->width * 32u) / 100u;
  const unsigned barH = 10u;
  const unsigned barX = (d->width - barW) / 2u;
  const unsigned barY = (d->height * 58u) / 100u;
  if (barX + barW > d->width || barY + barH > d->height) return;

  const unsigned clearW = d->stride / 4u;
  if (d->bar_drawn_px == ~0U) {
    /* Wipe the full framebuffer once (clears residual UEFI ExitBootServices/DBI/App Log Flush text
     * at y≈25%..33% and any bottom-right RGB dots/stride padding) before drawing the centered progress bar track. */
    const unsigned clearH = d->height;
    for (unsigned y = 0; y < clearH; ++y) {
      if (__atomic_load_n(&d->yield_requested, __ATOMIC_ACQUIRE)) return;
      uintptr_t row = d->frame + (uintptr_t)y * d->stride;
      volatile uint32_t *px = (volatile uint32_t *)row;
      for (unsigned x = 0; x < clearW; ++x) px[x] = 0xff000000u;
      bp_clean_dcache_range(row, (size_t)d->stride);
    }
    const uint32_t track = 0xff2c2c2eu;
    for (unsigned ly = 0; ly < barH; ++ly) {
      if (__atomic_load_n(&d->yield_requested, __ATOMIC_ACQUIRE)) return;
      uintptr_t row = d->frame + (uintptr_t)(barY + ly) * d->stride + (uintptr_t)barX * 4u;
      volatile uint32_t *px = (volatile uint32_t *)row;
      for (unsigned lx = 0; lx < barW; ++lx) {
        if (bp_capsule_inside(lx, ly, barW, barH)) px[lx] = track;
      }
      bp_clean_dcache_range(row, (size_t)barW * 4u);
    }
    d->bar_drawn_px = 0u;
    d->bar_permille = 0u;
  }

  if (permille <= d->bar_permille) return;
  d->bar_permille = permille;
  /* Wipe bottom-right 96x96 corner on milestone advance so any late RGB/magenta marker is cleared (<0.05 ms). */
  const unsigned cornerX = d->width > 96u ? d->width - 96u : 0u;
  const unsigned cornerY = d->height > 96u ? d->height - 96u : 0u;
  const unsigned cornerW = clearW - cornerX;
  for (unsigned y = cornerY; y < d->height; ++y) {
    if (__atomic_load_n(&d->yield_requested, __ATOMIC_ACQUIRE)) return;
    uintptr_t row = d->frame + (uintptr_t)y * d->stride + (uintptr_t)cornerX * 4u;
    volatile uint32_t *px = (volatile uint32_t *)row;
    for (unsigned lx = 0; lx < cornerW; ++lx) px[lx] = 0xff000000u;
    bp_clean_dcache_range(row, (size_t)cornerW * 4u);
  }
  const unsigned fill_px = (barW * permille) / 1000u;
  const unsigned old_px = d->bar_drawn_px;
  if (fill_px <= old_px) return;
  const unsigned dirty_w = fill_px - old_px;
  const uint32_t fill = 0xffffffffu;
  for (unsigned ly = 0; ly < barH; ++ly) {
    if (__atomic_load_n(&d->yield_requested, __ATOMIC_ACQUIRE)) return;
    uintptr_t row = d->frame + (uintptr_t)(barY + ly) * d->stride + (uintptr_t)(barX + old_px) * 4u;
    volatile uint32_t *px = (volatile uint32_t *)row;
    for (unsigned lx = 0; lx < dirty_w; ++lx) {
      if (bp_capsule_inside(old_px + lx, ly, barW, barH)) px[lx] = fill;
    }
    bp_clean_dcache_range(row, (size_t)dirty_w * 4u);
  }
  d->bar_drawn_px = fill_px;
}
/* Erase only the 10-row progress bar rect to pure black immediately before handing the GOP framebuffer
 * over to the OS compositor, preventing any progress-bar flash between Apple logo and Lockscreen. */
static void bp_bar_erase(struct bp_display *d) {
  if (!d || !d->bound || d->bar_drawn_px == ~0U) return;
  if (d->width < 200u || d->height < 200u || d->stride < d->width * 4u) return;
  const unsigned barW = (d->width * 32u) / 100u;
  const unsigned barH = 10u;
  const unsigned barX = (d->width - barW) / 2u;
  const unsigned barY = (d->height * 58u) / 100u;
  if (barX + barW > d->width || barY + barH > d->height) return;
  for (unsigned ly = 0; ly < barH; ++ly) {
    uintptr_t row = d->frame + (uintptr_t)(barY + ly) * d->stride + (uintptr_t)barX * 4u;
    volatile uint32_t *px = (volatile uint32_t *)row;
    for (unsigned lx = 0; lx < barW; ++lx) px[lx] = 0xff000000u;
    bp_clean_dcache_range(row, (size_t)barW * 4u);
  }
  d->bar_drawn_px = ~0U;
  d->bar_permille = 0u;
}
static void bp_clear(struct bp_display *d) {
  if (!d->bound) return;
  for(unsigned y=0;y<d->height;++y) {
    if (__atomic_load_n(&d->yield_requested,__ATOMIC_ACQUIRE)) return;
    for(unsigned x=0;x<d->width;++x)
      *(volatile uint32_t *)(d->frame+(uintptr_t)y*d->stride+x*4)=0;
  }
}
// Draw one text row on a background colour. Only the character cells that differ from the row's previous text are
// stored, so a scrolling log or a changing counter costs the changed cells, not the whole 120-column row; a colour change
// repaints the row.
static void bp_line_bg(struct bp_display *d, unsigned row, const char *text, uint32_t color, uint32_t background) {
  if (__atomic_load_n(&d->yield_requested,__ATOMIC_ACQUIRE)) return;
  if (!d->bound || row >= 48 || (row+1)*14*d->scale >= d->height) return;
  unsigned cols = d->width / (6*d->scale);
  if (cols >= BP_COLS) cols = BP_COLS-1;
  // Cache is only an output optimization. All framebuffer stores are bounded
  // by the supplied existing mapping's geometry, including padded rows.
  int recolor = d->colors[row][0] != color || d->colors[row][1] != background;
  if (!recolor && !strcmp(d->previous[row], text)) return;
  char old[BP_COLS];
  bp_copy(old, d->previous[row]);
  bp_copy(d->previous[row], text);
  d->colors[row][0] = color; d->colors[row][1] = background;
  unsigned len = (unsigned)strlen(text), old_len = (unsigned)strlen(old);
  for (unsigned x = 0; x < cols; ++x) {
    unsigned c = x < len ? (unsigned char)text[x] : ' ';
    unsigned was = x < old_len ? (unsigned char)old[x] : ' ';
    if (!recolor && c == was) continue;
    if (c < 32 || c > 126) c = '?';
    uint64_t glyph = font[c-32];
    for (unsigned y = 0; y < 14; ++y) {
      // Font.h stores the first six rows in the high word.
      unsigned bits = y < 6 ? (unsigned)(glyph >> (32+y*5)) :
                      y < 12 ? (unsigned)(glyph >> ((y-6)*5)) : 0;
      for (unsigned dx = 0; dx < 6; ++dx)
        for (unsigned sy = 0; sy < d->scale; ++sy)
          for (unsigned sx = 0; sx < d->scale; ++sx) {
            uintptr_t at = d->frame + (uintptr_t)(row*14*d->scale+y*d->scale+sy)*d->stride +
                           (x*6*d->scale+dx*d->scale+sx)*4;
            *(volatile uint32_t *)at = dx < 5 && ((bits >> dx)&1) ? color : background;
          }
    }
  }
}
static void bp_line(struct bp_display *d, unsigned row, const char *text, uint32_t color) {
  bp_line_bg(d, row, text, color, 0);
}
#endif
