/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaModemTftpRam.h — Pure C11 bounded pure-RAM /readwrite/ overlay &
 * FAT16/FAT32 candidate path builder for SDX70 MPSS TFTP (service 0x1000).
 *
 * HARD SAFETY INVARIANT: ZERO UFS writes. All /readwrite/ TFTP writes stay
 * strictly in volatile RAM slots capped at 8 x 1 MiB.
 */
#ifndef NUWA_MODEM_TFTP_RAM_H
#define NUWA_MODEM_TFTP_RAM_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "NuwaBasebandLoc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_TFTP_RAM_SLOTS    8u
#define NUWA_TFTP_RAM_SLOT_MAX (1024u * 1024u) /* 1 MiB per slot */
#define NUWA_TFTP_RAM_PATH_MAX 192u

typedef void *(*nuwa_tftp_alloc_fn)(size_t bytes);
typedef void (*nuwa_tftp_free_fn)(void *ptr, size_t bytes);

struct nuwa_tftp_ram_slot {
    uint8_t  used;
    uint32_t size;
    uint32_t cap;
    uint8_t *data;
    char     path[NUWA_TFTP_RAM_PATH_MAX];
};

struct nuwa_tftp_ram_overlay {
    nuwa_tftp_alloc_fn alloc_fn;
    nuwa_tftp_free_fn  free_fn;
    struct nuwa_tftp_ram_slot slots[NUWA_TFTP_RAM_SLOTS];
    uint32_t writes;
    uint32_t rejects;
};

static inline void nuwa_tftp_ram_init(struct nuwa_tftp_ram_overlay *ov,
                                      nuwa_tftp_alloc_fn alloc_fn,
                                      nuwa_tftp_free_fn free_fn)
{
    if (!ov) return;
    memset(ov, 0, sizeof(*ov));
    ov->alloc_fn = alloc_fn;
    ov->free_fn = free_fn;
}

static inline void nuwa_tftp_ram_destroy(struct nuwa_tftp_ram_overlay *ov)
{
    if (!ov) return;
    for (unsigned i = 0u; i < NUWA_TFTP_RAM_SLOTS; ++i) {
        if (ov->slots[i].data && ov->free_fn && ov->slots[i].cap > 0u) {
            ov->free_fn(ov->slots[i].data, ov->slots[i].cap);
        }
        memset(&ov->slots[i], 0, sizeof(ov->slots[i]));
    }
}

static inline int nuwa_tftp_path_safe(const char *p)
{
    if (!p || !p[0]) return 0;
    for (const char *s = p; *s; ++s) {
        if (*s == '\\') return 0;
        if (s[0] == '.' && s[1] == '.' && (s == p || s[-1] == '/') &&
            (s[2] == '\0' || s[2] == '/')) {
            return 0;
        }
    }
    return 1;
}

static inline int nuwa_tftp_ram_find(const struct nuwa_tftp_ram_overlay *ov,
                                     const char *rel_path)
{
    if (!ov || !rel_path || !rel_path[0]) return -1;
    for (unsigned i = 0u; i < NUWA_TFTP_RAM_SLOTS; ++i) {
        if (ov->slots[i].used && strcmp(ov->slots[i].path, rel_path) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Returns 0 if found, -1 if not present in RAM overlay. */
static inline int nuwa_tftp_ram_stat(const struct nuwa_tftp_ram_overlay *ov,
                                     const char *rel_path,
                                     uint32_t *size_out)
{
    const int idx = nuwa_tftp_ram_find(ov, rel_path);
    if (idx < 0) return -1;
    if (size_out) *size_out = ov->slots[idx].size;
    return 0;
}

/* Returns 0 on success (including EOF read_out=0), -1 if not present. */
static inline int nuwa_tftp_ram_read(const struct nuwa_tftp_ram_overlay *ov,
                                     const char *rel_path,
                                     uint32_t offset,
                                     void *dst,
                                     uint32_t length,
                                     uint32_t *read_out)
{
    if (!read_out) return -1;
    const int idx = nuwa_tftp_ram_find(ov, rel_path);
    if (idx < 0) return -1;
    const struct nuwa_tftp_ram_slot *sl = &ov->slots[idx];
    if (offset >= sl->size || length == 0u) {
        *read_out = 0u;
        return 0;
    }
    if (!dst || !sl->data) return -1;
    const uint32_t remain = sl->size - offset;
    const uint32_t n = remain < length ? remain : length;
    memcpy(dst, sl->data + offset, n);
    *read_out = n;
    return 0;
}

/*
 * Write or truncate a RAM overlay slot.
 * - offset==0 && length==0: create or truncate slot to 0 bytes (WRQ begin).
 * - rejects unsafe paths, length > NUWA_TFTP_RAM_SLOT_MAX, overflow, or full table.
 * Returns 0 on success, negative errno-like code on failure.
 */
static inline int nuwa_tftp_ram_write(struct nuwa_tftp_ram_overlay *ov,
                                      const char *rel_path,
                                      uint32_t offset,
                                      const void *src,
                                      uint32_t length)
{
    if (!ov || !nuwa_tftp_path_safe(rel_path)) {
        if (ov) ov->rejects++;
        return -22;
    }
    const size_t plen = strlen(rel_path);
    if (plen + 1u > NUWA_TFTP_RAM_PATH_MAX) {
        ov->rejects++;
        return -36;
    }
    if (length > 0u && !src) {
        ov->rejects++;
        return -22;
    }
    if (offset > NUWA_TFTP_RAM_SLOT_MAX || length > NUWA_TFTP_RAM_SLOT_MAX - offset) {
        ov->rejects++;
        return -28; /* ENOSPC */
    }
    int idx = nuwa_tftp_ram_find(ov, rel_path);
    if (idx < 0) {
        for (unsigned i = 0u; i < NUWA_TFTP_RAM_SLOTS; ++i) {
            if (!ov->slots[i].used) {
                idx = (int)i;
                break;
            }
        }
        if (idx < 0) {
            ov->rejects++;
            return -28; /* full table */
        }
        struct nuwa_tftp_ram_slot *ns = &ov->slots[idx];
        ns->used = 1u;
        ns->size = 0u;
        memcpy(ns->path, rel_path, plen + 1u);
    }
    struct nuwa_tftp_ram_slot *sl = &ov->slots[idx];
    if (offset == 0u && length == 0u) {
        sl->size = 0u;
        ov->writes++;
        return 0;
    }
    const uint32_t need = offset + length;
    if (need > sl->cap) {
        if (!ov->alloc_fn || !ov->free_fn) {
            ov->rejects++;
            return -12;
        }
        uint32_t new_cap = sl->cap ? sl->cap : 4096u;
        while (new_cap < need) {
            if (new_cap >= NUWA_TFTP_RAM_SLOT_MAX / 2u) {
                new_cap = NUWA_TFTP_RAM_SLOT_MAX;
                break;
            }
            new_cap *= 2u;
        }
        uint8_t *nb = (uint8_t *)ov->alloc_fn(new_cap);
        if (!nb) {
            ov->rejects++;
            return -12;
        }
        if (sl->data && sl->size > 0u) {
            const uint32_t cp = sl->size < new_cap ? sl->size : new_cap;
            memcpy(nb, sl->data, cp);
        }
        if (sl->data && sl->cap > 0u) {
            ov->free_fn(sl->data, sl->cap);
        }
        sl->data = nb;
        sl->cap = new_cap;
    }
    if (offset > sl->size) {
        memset(sl->data + sl->size, 0, offset - sl->size);
    }
    memcpy(sl->data + offset, src, length);
    if (need > sl->size) sl->size = need;
    ov->writes++;
    return 0;
}

/*
 * Build up to 3 normalized FAT lookup candidate paths (without leading '/').
 * Returns number of unique valid candidates [0..3].
 */
static inline unsigned nuwa_tftp_fat_candidates(const char *rel_path,
                                                char out[3][NUWA_TFTP_RAM_PATH_MAX])
{
    if (!rel_path || !out) return 0u;
    const char *p = rel_path;
    while (*p == '/') ++p;
    if (!nuwa_tftp_path_safe(p)) return 0u;
    const size_t plen = strlen(p);
    if (plen + 1u > NUWA_TFTP_RAM_PATH_MAX) return 0u;

    unsigned n = 0u;
    char mapped[NUWA_TFTP_RAM_PATH_MAX];
    if (nuwa_tftp_rel_to_modem_path(p, mapped, sizeof(mapped))) {
        memcpy(out[n], mapped, strlen(mapped) + 1u);
        ++n;
    }
    if (strncmp(p, "image/", 6u) != 0 && 6u + plen + 1u <= NUWA_TFTP_RAM_PATH_MAX) {
        char with_img[NUWA_TFTP_RAM_PATH_MAX];
        memcpy(with_img, "image/", 6u);
        memcpy(with_img + 6u, p, plen + 1u);
        int dup = 0;
        for (unsigned i = 0u; i < n; ++i) {
            if (strcmp(out[i], with_img) == 0) { dup = 1; break; }
        }
        if (!dup && n < 3u) {
            memcpy(out[n], with_img, strlen(with_img) + 1u);
            ++n;
        }
    }
    {
        int dup = 0;
        for (unsigned i = 0u; i < n; ++i) {
            if (strcmp(out[i], p) == 0) { dup = 1; break; }
        }
        if (!dup && n < 3u) {
            memcpy(out[n], p, plen + 1u);
            ++n;
        }
    }
    return n;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_MODEM_TFTP_RAM_H */
