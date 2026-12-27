/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "NuwaPersistOverlay.h"

#include <string.h>

static void normalize_path(const char *in, char out[NUWA_PERSIST_OV_MAX_PATH]) {
    if (!in || !in[0]) {
        out[0] = '/';
        out[1] = '\0';
        return;
    }
    /* Split into path components while resolving "." and "..". */
    const char *seg_ptr[32];
    size_t seg_len[32];
    uint32_t depth = 0u;
    const char *p = in;
    while (*p) {
        while (*p == '/') ++p;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') ++p;
        size_t len = (size_t)(p - start);
        if (len == 1u && start[0] == '.') continue;
        if (len == 2u && start[0] == '.' && start[1] == '.') {
            if (depth > 0u) --depth;
            continue;
        }
        if (depth < 32u) {
            seg_ptr[depth] = start;
            seg_len[depth] = len;
            ++depth;
        }
    }
    size_t j = 0u;
    if (depth == 0u) {
        out[0] = '/';
        out[1] = '\0';
        return;
    }
    for (uint32_t i = 0u; i < depth; ++i) {
        if (j + 1u + seg_len[i] >= NUWA_PERSIST_OV_MAX_PATH) break;
        out[j++] = '/';
        memcpy(out + j, seg_ptr[i], seg_len[i]);
        j += seg_len[i];
    }
    out[j] = '\0';
}

static int find_entry(const NuwaPersistOverlay *ov, const char *norm) {
    for (uint32_t i = 0u; i < NUWA_PERSIST_OV_MAX_ENTRIES; ++i) {
        if (ov->entries[i].used && strcmp(ov->entries[i].path, norm) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int alloc_entry(NuwaPersistOverlay *ov, const char *norm) {
    int idx = find_entry(ov, norm);
    if (idx >= 0) return idx;
    for (uint32_t i = 0u; i < NUWA_PERSIST_OV_MAX_ENTRIES; ++i) {
        if (!ov->entries[i].used) {
            memset(&ov->entries[i], 0, sizeof(ov->entries[i]));
            ov->entries[i].used = 1u;
            size_t n = strlen(norm);
            if (n >= NUWA_PERSIST_OV_MAX_PATH) n = NUWA_PERSIST_OV_MAX_PATH - 1u;
            memcpy(ov->entries[i].path, norm, n);
            ov->entries[i].path[n] = '\0';
            ++ov->used_count;
            return (int)i;
        }
    }
    return -1;
}

static void free_entry_data(NuwaPersistOverlay *ov, NuwaPersistOvEntry *e) {
    if (e->data && e->cap && ov->free_fn) {
        ov->free_fn(ov->mem_ctx, e->data, e->cap);
    }
    e->data = NULL;
    e->cap = 0u;
    e->size = 0u;
}

static int ensure_cap(NuwaPersistOverlay *ov, NuwaPersistOvEntry *e, size_t need) {
    if (need > NUWA_PERSIST_OV_MAX_FILE) return -27;
    if (need <= e->cap) return 0;
    if (!ov->alloc_fn) return -12;
    size_t ncap = e->cap ? (size_t)e->cap : 1024u;
    while (ncap < need) {
        if (ncap >= NUWA_PERSIST_OV_MAX_FILE) {
            ncap = NUWA_PERSIST_OV_MAX_FILE;
            break;
        }
        ncap *= 2u;
    }
    if (ncap > NUWA_PERSIST_OV_MAX_FILE) ncap = NUWA_PERSIST_OV_MAX_FILE;
    uint8_t *buf = (uint8_t *)ov->alloc_fn(ov->mem_ctx, ncap);
    if (!buf) return -12;
    if (e->data && e->size) memcpy(buf, e->data, e->size);
    if (e->data && e->cap && ov->free_fn) ov->free_fn(ov->mem_ctx, e->data, e->cap);
    e->data = buf;
    e->cap = (uint32_t)ncap;
    return 0;
}

void nuwa_ov_init(NuwaPersistOverlay *ov, NuwaExt4Vol *ro_vol,
                  NuwaOvAllocFn alloc_fn, NuwaOvFreeFn free_fn, void *mem_ctx) {
    if (!ov) return;
    memset(ov, 0, sizeof(*ov));
    ov->ro_vol = ro_vol;
    ov->alloc_fn = alloc_fn;
    ov->free_fn = free_fn;
    ov->mem_ctx = mem_ctx;
}

void nuwa_ov_destroy(NuwaPersistOverlay *ov) {
    if (!ov) return;
    for (uint32_t i = 0u; i < NUWA_PERSIST_OV_MAX_ENTRIES; ++i) {
        if (ov->entries[i].used) {
            free_entry_data(ov, &ov->entries[i]);
            ov->entries[i].used = 0u;
        }
    }
    ov->used_count = 0u;
}

int nuwa_ov_stat(NuwaPersistOverlay *ov, const char *path, uint64_t *out_size) {
    if (out_size) *out_size = 0ULL;
    if (!ov || !path) return 0;
    char norm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(path, norm);
    const int idx = find_entry(ov, norm);
    if (idx >= 0) {
        const NuwaPersistOvEntry *e = &ov->entries[idx];
        if (e->dead) return 0;
        if (out_size && !e->is_dir) *out_size = e->size;
        return e->is_dir ? 2 : 1;
    }
    if (ov->ro_vol && ov->ro_vol->mounted) {
        NuwaExt4Node node;
        if (nuwa_ext4_lookup(ov->ro_vol, norm, &node) == 0) {
            if (out_size && !node.is_dir) *out_size = node.size;
            return node.is_dir ? 2 : 1;
        }
    }
    return 0;
}

int nuwa_ov_read(NuwaPersistOverlay *ov, const char *path,
                 uint64_t offset, void *dst, size_t len, size_t *out_read) {
    if (out_read) *out_read = 0u;
    if (!ov || !path || (!dst && len > 0u)) return -22;
    char norm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(path, norm);
    const int idx = find_entry(ov, norm);
    if (idx >= 0) {
        const NuwaPersistOvEntry *e = &ov->entries[idx];
        if (e->dead) return -2;
        if (e->is_dir) return -21;
        if (offset >= e->size || len == 0u) return 0;
        size_t take = (size_t)(e->size - offset);
        if (take > len) take = len;
        memcpy(dst, e->data + offset, take);
        if (out_read) *out_read = take;
        return 0;
    }
    if (ov->ro_vol && ov->ro_vol->mounted) {
        NuwaExt4Node node;
        int rc = nuwa_ext4_lookup(ov->ro_vol, norm, &node);
        if (rc != 0) return rc;
        if (node.is_dir) return -21;
        return nuwa_ext4_read(ov->ro_vol, &node, offset, dst, len, out_read);
    }
    return -2;
}

static int seed_from_ro(NuwaPersistOverlay *ov, const char *norm, NuwaPersistOvEntry *e) {
    if (!ov->ro_vol || !ov->ro_vol->mounted) return -2;
    NuwaExt4Node node;
    int rc = nuwa_ext4_lookup(ov->ro_vol, norm, &node);
    if (rc != 0) return rc;
    if (node.is_dir) return -21;
    if (node.size > NUWA_PERSIST_OV_MAX_FILE) return -27;
    if (node.size > 0ULL) {
        rc = ensure_cap(ov, e, (size_t)node.size);
        if (rc != 0) return rc;
        size_t got = 0u;
        rc = nuwa_ext4_read(ov->ro_vol, &node, 0ULL, e->data, (size_t)node.size, &got);
        if (rc != 0) return rc;
        e->size = (uint32_t)got;
    } else {
        e->size = 0u;
    }
    e->is_dir = 0u;
    e->dead = 0u;
    return 0;
}

int nuwa_ov_write(NuwaPersistOverlay *ov, const char *path,
                  const void *src, size_t len, uint8_t append, uint8_t truncate_first) {
    if (!ov || !path || (!src && len > 0u)) return -22;
    char norm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(path, norm);
    const int existing = find_entry(ov, norm);
    const int idx = alloc_entry(ov, norm);
    if (idx < 0) return -28;
    NuwaPersistOvEntry *e = &ov->entries[idx];
    if ((append || !truncate_first) && existing < 0) {
        (void)seed_from_ro(ov, norm, e);
    }
    if (truncate_first && !append) {
        e->size = 0u;
    }
    e->is_dir = 0u;
    e->dead = 0u;
    if (len == 0u && !truncate_first) {
        /* Opening with "r+"/"a" must preserve existing contents. */
        ++ov->write_ops;
        return 0;
    }
    const size_t base = append ? (size_t)e->size : 0u;
    if (len > NUWA_PERSIST_OV_MAX_FILE || base > NUWA_PERSIST_OV_MAX_FILE - len) return -27;
    int rc = ensure_cap(ov, e, base + len);
    if (rc != 0) return rc;
    if (len > 0u) memcpy(e->data + base, src, len);
    if (truncate_first || append || (uint32_t)(base + len) > e->size) {
        e->size = (uint32_t)(base + len);
    }
    ++ov->write_ops;
    return 0;
}

int nuwa_ov_mkdir(NuwaPersistOverlay *ov, const char *path) {
    if (!ov || !path) return -22;
    char norm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(path, norm);
    int idx = alloc_entry(ov, norm);
    if (idx < 0) return -28;
    NuwaPersistOvEntry *e = &ov->entries[idx];
    free_entry_data(ov, e);
    e->is_dir = 1u;
    e->dead = 0u;
    return 0;
}

int nuwa_ov_rename(NuwaPersistOverlay *ov, const char *src_path, const char *dst_path) {
    if (!ov || !src_path || !dst_path) return -22;
    char sn[NUWA_PERSIST_OV_MAX_PATH], dn[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(src_path, sn);
    normalize_path(dst_path, dn);
    if (strcmp(sn, dn) == 0) return 0;

    int sidx = find_entry(ov, sn);
    uint8_t *buf = NULL;
    uint32_t sz = 0u;
    uint32_t cap = 0u;
    uint8_t is_dir = 0u;
    if (sidx >= 0) {
        if (ov->entries[sidx].dead) return -2;
        buf = ov->entries[sidx].data;
        sz = ov->entries[sidx].size;
        cap = ov->entries[sidx].cap;
        is_dir = ov->entries[sidx].is_dir;
        ov->entries[sidx].data = NULL;
        ov->entries[sidx].size = 0u;
        ov->entries[sidx].cap = 0u;
        ov->entries[sidx].dead = 1u;
    } else {
        int tmp = alloc_entry(ov, sn);
        if (tmp < 0) return -28;
        int rc = seed_from_ro(ov, sn, &ov->entries[tmp]);
        if (rc != 0) {
            ov->entries[tmp].used = 0u;
            if (ov->used_count) --ov->used_count;
            return rc;
        }
        buf = ov->entries[tmp].data;
        sz = ov->entries[tmp].size;
        cap = ov->entries[tmp].cap;
        ov->entries[tmp].data = NULL;
        ov->entries[tmp].size = 0u;
        ov->entries[tmp].cap = 0u;
        ov->entries[tmp].dead = 1u;
    }

    int didx = alloc_entry(ov, dn);
    if (didx < 0) {
        if (buf && cap && ov->free_fn) ov->free_fn(ov->mem_ctx, buf, cap);
        return -28;
    }
    NuwaPersistOvEntry *dst = &ov->entries[didx];
    free_entry_data(ov, dst);
    dst->data = buf;
    dst->size = sz;
    dst->cap = cap;
    dst->is_dir = is_dir;
    dst->dead = 0u;
    ++ov->rename_ops;
    return 0;
}

int nuwa_ov_remove(NuwaPersistOverlay *ov, const char *path) {
    if (!ov || !path) return -22;
    char norm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(path, norm);
    int idx = find_entry(ov, norm);
    if (idx < 0) {
        if (ov->ro_vol && ov->ro_vol->mounted) {
            NuwaExt4Node node;
            if (nuwa_ext4_lookup(ov->ro_vol, norm, &node) != 0) return -2;
        } else {
            return -2;
        }
        idx = alloc_entry(ov, norm);
        if (idx < 0) return -28;
    } else if (ov->entries[idx].dead) {
        return -2;
    }
    free_entry_data(ov, &ov->entries[idx]);
    ov->entries[idx].dead = 1u;
    ++ov->remove_ops;
    return 0;
}

static int direct_child(const char *dir_norm, const char *full, char out_name[96]) {
    size_t dl = strlen(dir_norm);
    const char *rest = NULL;
    if (dl == 1u && dir_norm[0] == '/') {
        if (full[0] != '/' || full[1] == '\0') return 0;
        rest = full + 1;
    } else {
        if (strncmp(full, dir_norm, dl) != 0 || full[dl] != '/') return 0;
        rest = full + dl + 1;
    }
    if (!rest[0] || strchr(rest, '/') != NULL) return 0;
    size_t nl = strlen(rest);
    if (nl >= 96u) nl = 95u;
    memcpy(out_name, rest, nl);
    out_name[nl] = '\0';
    return 1;
}

/* Cursor encoding: high bit 0 = RO ext4 byte cursor; high bit 1 = overlay slot index. */
int nuwa_ov_readdir(NuwaPersistOverlay *ov, const char *dir_path,
                    uint64_t *io_cursor, char out_name[96], uint8_t *out_is_dir) {
    if (!ov || !dir_path || !io_cursor || !out_name) return -22;
    char dnorm[NUWA_PERSIST_OV_MAX_PATH];
    normalize_path(dir_path, dnorm);
    const uint64_t kOvFlag = 1ULL << 63;

    if ((*io_cursor & kOvFlag) == 0ULL) {
        if (ov->ro_vol && ov->ro_vol->mounted) {
            NuwaExt4Node dir;
            if (nuwa_ext4_lookup(ov->ro_vol, dnorm, &dir) == 0 && dir.is_dir) {
                NuwaExt4DirEnt de;
                while (nuwa_ext4_readdir(ov->ro_vol, &dir, io_cursor, &de) > 0) {
                    if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) continue;
                    char child_full[NUWA_PERSIST_OV_MAX_PATH];
                    size_t dl = strlen(dnorm);
                    size_t nl = strlen(de.name);
                    if (dl + 1u + nl + 1u <= sizeof(child_full)) {
                        if (dl == 1u && dnorm[0] == '/') {
                            child_full[0] = '/';
                            memcpy(child_full + 1, de.name, nl + 1u);
                        } else {
                            memcpy(child_full, dnorm, dl);
                            child_full[dl] = '/';
                            memcpy(child_full + dl + 1u, de.name, nl + 1u);
                        }
                        int ov_idx = find_entry(ov, child_full);
                        if (ov_idx >= 0 && ov->entries[ov_idx].dead) continue;
                    }
                    memcpy(out_name, de.name, 96u);
                    if (out_is_dir) *out_is_dir = (de.file_type == 2u) ? 1u : 0u;
                    return 1;
                }
            }
        }
        *io_cursor = kOvFlag;
    }

    uint64_t idx = *io_cursor & ~kOvFlag;
    while (idx < NUWA_PERSIST_OV_MAX_ENTRIES) {
        const NuwaPersistOvEntry *e = &ov->entries[idx++];
        if (!e->used || e->dead) continue;
        char cname[96];
        if (!direct_child(dnorm, e->path, cname)) continue;
        /* Skip if this entry shadows an existing RO ext4 entry (already emitted in phase 1). */
        if (ov->ro_vol && ov->ro_vol->mounted) {
            NuwaExt4Node ro_n;
            if (nuwa_ext4_lookup(ov->ro_vol, e->path, &ro_n) == 0) continue;
        }
        memcpy(out_name, cname, 96u);
        if (out_is_dir) *out_is_dir = e->is_dir;
        *io_cursor = kOvFlag | idx;
        return 1;
    }
    *io_cursor = kOvFlag | NUWA_PERSIST_OV_MAX_ENTRIES;
    return 0;
}
