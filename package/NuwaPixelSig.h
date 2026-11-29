/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef NUWA_PIXEL_SIG_H
#define NUWA_PIXEL_SIG_H

#include <stdint.h>

#define NUWA_PIX_FIELDS(F) \
    F(uint32_t, bk) F(uint32_t, so) F(uint32_t, unk) F(uint32_t, chg) \
    F(uint32_t, w) F(uint32_t, h) F(uint64_t, st) F(uint32_t, fmt) \
    F(uint64_t, ticks) F(uint32_t, crc) F(uint32_t, nz) F(uint32_t, uc) \
    F(uint32_t, valid)

struct nuwa_pix {
#define NUWA_PIX_FIELD(type, name) type name;
    NUWA_PIX_FIELDS(NUWA_PIX_FIELD)
#undef NUWA_PIX_FIELD
};

enum { NUWA_PIX_BLANK_HISTORY = 8 };

struct nuwa_pix_signature {
    uint32_t crc, nz, uc, valid;
};

struct nuwa_pix_blank_event {
    uint64_t ticks;
    uint32_t ordinal, so, so_changed;
    struct nuwa_pix_signature before, after;
};

struct nuwa_pix_state {
    uint32_t epoch, writer, dropped, drop_inexact;
    struct nuwa_pix last; /* so is also the last surface sample's ordinal. */
    struct nuwa_pix_blank_event blank[NUWA_PIX_BLANK_HISTORY];
};

#ifdef __cplusplus
extern "C" {
#endif
extern struct nuwa_pix_state nuwa_pix_state;
#ifdef __cplusplus
}
#endif

static inline int nuwa_pix_read(const struct nuwa_pix_state *state, struct nuwa_pix *p)
{
    uint32_t epoch = __atomic_load_n(&state->epoch, __ATOMIC_SEQ_CST);
    if (epoch & 1) return 0;
#define NUWA_PIX_LOAD(type, name) p->name = __atomic_load_n(&state->last.name, __ATOMIC_SEQ_CST);
    NUWA_PIX_FIELDS(NUWA_PIX_LOAD)
#undef NUWA_PIX_LOAD
    return __atomic_load_n(&state->epoch, __ATOMIC_SEQ_CST) == epoch;
}

/* One attempt only. A failed increment is marked inexact rather than retried. */
static inline int nuwa_pix_try_acquire(struct nuwa_pix_state *state)
{
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&state->writer, &expected, 1, 1,
        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 1;
    uint32_t dropped = __atomic_load_n(&state->dropped, __ATOMIC_RELAXED);
    if (dropped == UINT32_MAX ||
        !__atomic_compare_exchange_n(&state->dropped, &dropped, dropped + 1, 1,
            __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        __atomic_store_n(&state->drop_inexact, 1, __ATOMIC_RELAXED);
    return 0;
}

static inline void nuwa_pix_release(struct nuwa_pix_state *state)
{
    __atomic_store_n(&state->writer, 0, __ATOMIC_RELEASE);
}

static inline uint32_t nuwa_pix_dropped(const struct nuwa_pix_state *state, unsigned *inexact)
{
    uint32_t dropped = __atomic_load_n(&state->dropped, __ATOMIC_RELAXED);
    *inexact = __atomic_load_n(&state->drop_inexact, __ATOMIC_RELAXED);
    return dropped;
}

/* The gate serializes writers. SC payload and epoch let readers reject a
 * mixed publication without waiting or relying on non-atomic payload reads. */
static inline void nuwa_pix_publish(struct nuwa_pix_state *state, const struct nuwa_pix *p,
    const struct nuwa_pix_blank_event *blank)
{
    uint32_t epoch = __atomic_load_n(&state->epoch, __ATOMIC_SEQ_CST);
    __atomic_store_n(&state->epoch, epoch + 1, __ATOMIC_SEQ_CST);
#define NUWA_PIX_STORE(type, name) __atomic_store_n(&state->last.name, p->name, __ATOMIC_SEQ_CST);
    NUWA_PIX_FIELDS(NUWA_PIX_STORE)
#undef NUWA_PIX_STORE
    if (blank) {
        struct nuwa_pix_blank_event *slot = &state->blank[(blank->ordinal - 1) % NUWA_PIX_BLANK_HISTORY];
#define NUWA_BK_STORE(name) __atomic_store_n(&slot->name, blank->name, __ATOMIC_SEQ_CST)
        NUWA_BK_STORE(ticks); NUWA_BK_STORE(ordinal); NUWA_BK_STORE(so);
        NUWA_BK_STORE(so_changed);
        NUWA_BK_STORE(before.crc); NUWA_BK_STORE(before.nz);
        NUWA_BK_STORE(before.uc); NUWA_BK_STORE(before.valid);
        NUWA_BK_STORE(after.crc); NUWA_BK_STORE(after.nz);
        NUWA_BK_STORE(after.uc); NUWA_BK_STORE(after.valid);
#undef NUWA_BK_STORE
    }
    __atomic_store_n(&state->epoch, epoch + 2, __ATOMIC_SEQ_CST);
}
#undef NUWA_PIX_FIELDS

/* An empty-surface request is filled black by the driver; a nonempty surface,
 * even if its contents are black, takes the so path, not this bk path. */
static inline void nuwa_pix_blank(struct nuwa_pix_state *state, uint64_t ticks,
    const struct nuwa_pix_signature *before, const struct nuwa_pix_signature *after)
{
    if (!nuwa_pix_try_acquire(state)) return;
    struct nuwa_pix p = state->last;
    ++p.bk;
    struct nuwa_pix_blank_event blank = {ticks, p.bk, p.so, 0, *before, *after};
    if (p.bk > 1) {
        const struct nuwa_pix_blank_event *previous =
            &state->blank[(p.bk - 2) % NUWA_PIX_BLANK_HISTORY];
        blank.so_changed = __atomic_load_n(&previous->so, __ATOMIC_RELAXED) != p.so;
    }
    nuwa_pix_publish(state, &p, &blank);
    nuwa_pix_release(state);
}

/* age=0 is the newest event. The caller receives only a coherent publication. */
static inline int nuwa_pix_blank_read(const struct nuwa_pix_state *state, unsigned age,
    struct nuwa_pix_blank_event *out, uint32_t *total)
{
    uint32_t epoch = __atomic_load_n(&state->epoch, __ATOMIC_SEQ_CST);
    if (epoch & 1) return 0;
    uint32_t count = __atomic_load_n(&state->last.bk, __ATOMIC_SEQ_CST);
    if (!count || age >= count || age >= NUWA_PIX_BLANK_HISTORY) return 0;
    const struct nuwa_pix_blank_event *slot = &state->blank[(count - 1 - age) % NUWA_PIX_BLANK_HISTORY];
#define NUWA_BK_LOAD(name) out->name = __atomic_load_n(&slot->name, __ATOMIC_SEQ_CST)
    NUWA_BK_LOAD(ticks); NUWA_BK_LOAD(ordinal); NUWA_BK_LOAD(so);
    NUWA_BK_LOAD(so_changed);
    NUWA_BK_LOAD(before.crc); NUWA_BK_LOAD(before.nz);
    NUWA_BK_LOAD(before.uc); NUWA_BK_LOAD(before.valid);
    NUWA_BK_LOAD(after.crc); NUWA_BK_LOAD(after.nz);
    NUWA_BK_LOAD(after.uc); NUWA_BK_LOAD(after.valid);
#undef NUWA_BK_LOAD
    if (__atomic_load_n(&state->epoch, __ATOMIC_SEQ_CST) != epoch) return 0;
    *total = count;
    return 1;
}

static inline unsigned nuwa_pix_half(const uint8_t *p)
{
    unsigned bits = p[0] | ((unsigned)p[1] << 8);
    /* Treat signed zero alike and canonicalize NaNs. Retain source precision. */
    if (!(bits & 0x7fff)) return 0;
    return (bits & 0x7fff) > 0x7c00 ? 0x7e00 : bits;
}

static inline uint32_t nuwa_pix_crc_byte(uint32_t crc, unsigned byte)
{
    crc ^= byte;
    for (unsigned i = 0; i < 8; ++i)
        crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    return crc;
}

/* GOP is device memory: use one aligned volatile 32-bit load per pixel, never
 * byte loads or memcpy. Returns unavailable for bad geometry, not bus faults. */
static inline int nuwa_pix_scanout(const volatile void *base, uint64_t bytes,
    uint64_t st, uint32_t w, uint32_t h, struct nuwa_pix_signature *out)
{
    out->crc = out->nz = out->uc = out->valid = 0;
    uintptr_t addr = (uintptr_t)base;
    if (!addr || (addr & 3) || (st & 3) || !w || !h || w > 16384 || h > 16384 ||
        st < (uint64_t)w * 4 || h > bytes / st || bytes > UINTPTR_MAX ||
        addr > UINTPTR_MAX - (uintptr_t)bytes) return 0;
    unsigned cw = w < 16 ? w : 16, ch = h < 16 ? h : 16;
    unsigned x0 = (w - cw) / 2, y0 = (h - ch) / 2;
    uint32_t colors[64], crc = UINT32_MAX;
    for (unsigned y = 0; y < ch; ++y) {
        const volatile uint32_t *row =
            (const volatile uint32_t *)(addr + (y0 + y) * st + (uint64_t)x0 * 4);
        for (unsigned x = 0; x < cw; ++x) {
            uint32_t rgb = row[x] & 0x00ffffffu;
            unsigned r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
            out->nz += rgb != 0;
            crc = nuwa_pix_crc_byte(crc, r);
            crc = nuwa_pix_crc_byte(crc, g);
            crc = nuwa_pix_crc_byte(crc, b);
            if (out->uc < 64) {
                unsigned i = 0;
                while (i < out->uc && colors[i] != rgb) ++i;
                if (i == out->uc) colors[out->uc++] = rgb;
            }
        }
    }
    out->crc = ~crc;
    out->valid = 1;
    return 1;
}

enum { NUWA_CLI_LIMIT = 8 };

struct nuwa_cli_slot {
    uint64_t name[2];
    uint32_t pid, ready;
};

struct nuwa_cli_state {
    uint32_t count, lost;
    struct nuwa_cli_slot slots[NUWA_CLI_LIMIT];
};

struct nuwa_cli_entry {
    uint32_t pid;
    char name[16];
};

#ifdef __cplusplus
extern "C" {
#endif
extern struct nuwa_cli_state nuwa_cli_state;
#ifdef __cplusplus
}
#endif

/* Each successful open owns one immutable slot. No borrowed object escapes. */
static inline void nuwa_cli_record_open(struct nuwa_cli_state *state, uint32_t pid,
    const char *name)
{
    uint32_t index = __atomic_load_n(&state->count, __ATOMIC_RELAXED);
    if (!__atomic_compare_exchange_n(&state->count, &index, index + 1, 1,
        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        __atomic_store_n(&state->lost, 1, __ATOMIC_RELAXED);
        return;
    }
    if (index >= NUWA_CLI_LIMIT) return;
    uint64_t words[2] = {0, 0};
    for (unsigned i = 0; i < 15 && name && name[i]; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 33 || ch > 126 || ch == '[' || ch == ']') ch = '_';
        words[i / 8] |= (uint64_t)ch << (8 * (i % 8));
    }
    struct nuwa_cli_slot *slot = &state->slots[index];
    __atomic_store_n(&slot->pid, pid, __ATOMIC_RELAXED);
    __atomic_store_n(&slot->name[0], words[0], __ATOMIC_RELAXED);
    __atomic_store_n(&slot->name[1], words[1], __ATOMIC_RELAXED);
    __atomic_store_n(&slot->ready, 1, __ATOMIC_RELEASE);
}

static inline int nuwa_cli_read(const struct nuwa_cli_state *state, unsigned index,
    struct nuwa_cli_entry *out)
{
    if (index >= NUWA_CLI_LIMIT) return 0;
    const struct nuwa_cli_slot *slot = &state->slots[index];
    if (!__atomic_load_n(&slot->ready, __ATOMIC_ACQUIRE)) return 0;
    out->pid = __atomic_load_n(&slot->pid, __ATOMIC_RELAXED);
    uint64_t words[2] = {
        __atomic_load_n(&slot->name[0], __ATOMIC_RELAXED),
        __atomic_load_n(&slot->name[1], __ATOMIC_RELAXED),
    };
    for (unsigned i = 0; i < 16; ++i) {
        out->name[i] = (char)(words[i / 8] >> (8 * (i % 8)));
    }
    return 1;
}

static inline void nuwa_pix_surface(struct nuwa_pix_state *state, const uint8_t *src,
    uint64_t bytes, uint32_t w, uint32_t h, uint64_t st, uint32_t fmt, uint32_t planes,
    uint64_t ticks)
{
    if (!nuwa_pix_try_acquire(state)) return;
    struct nuwa_pix prev = state->last, p = prev;
    ++p.so;
    p.w = w; p.h = h; p.st = st; p.fmt = fmt; p.ticks = ticks;
    p.crc = p.nz = p.uc = p.valid = 0;
    /* &BGA is not assumed linear on this CPU-only path. */
    unsigned bpp = planes ? 0 : fmt == 0x42475241 ? 4 : fmt == 0x52476841 ? 8 : 0;
    if (!bpp) {
        ++p.unk;
    } else if (src && w && h && st >= (uint64_t)w * bpp && h <= bytes / st) {
        unsigned cw = w < 16 ? w : 16, ch = h < 16 ? h : 16;
        unsigned x0 = (w - cw) / 2, y0 = (h - ch) / 2;
        uint64_t colors[64];
        uint32_t crc = UINT32_MAX;
        for (unsigned y = 0; y < ch; ++y) {
            const uint8_t *row = src + (y0 + y) * st + (uint64_t)x0 * bpp;
            for (unsigned x = 0; x < cw; ++x) {
                const uint8_t *pixel = row + x * bpp;
                unsigned r, g, b;
                if (bpp == 4) {
                    r = pixel[2]; g = pixel[1]; b = pixel[0];
                } else {
                    r = nuwa_pix_half(pixel); g = nuwa_pix_half(pixel + 2);
                    b = nuwa_pix_half(pixel + 4);
                }
                p.nz += (r && r != 0x7e00) || (g && g != 0x7e00) || (b && b != 0x7e00);
                uint64_t rgb = r | ((uint64_t)g << 16) | ((uint64_t)b << 32);
                for (unsigned i = 0; i < 3; ++i) {
                    unsigned channel = (unsigned)(rgb >> (16 * i));
                    crc = nuwa_pix_crc_byte(crc, channel & 255);
                    if (bpp == 8) crc = nuwa_pix_crc_byte(crc, (channel >> 8) & 255);
                }
                if (p.uc < 64) {
                    unsigned i = 0;
                    while (i < p.uc && colors[i] != rgb) ++i;
                    if (i == p.uc) colors[p.uc++] = rgb;
                }
            }
        }
        p.crc = ~crc;
        p.valid = 1;
        if (prev.valid && prev.w == w && prev.h == h && prev.st == st &&
            prev.fmt == fmt && prev.crc != p.crc) ++p.chg;
    }
    nuwa_pix_publish(state, &p, 0);
    nuwa_pix_release(state);
}

#endif
