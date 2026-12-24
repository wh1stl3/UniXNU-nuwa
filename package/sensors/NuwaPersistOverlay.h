/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-RAM write/rename/tombstone overlay layered over a strictly read-only
 * NuwaExt4Ro volume (zero writes ever hit physical UFS persist).
 * Host-testable under ASan+UBSan with custom alloc/free callbacks.
 */
#ifndef NUWA_PERSIST_OVERLAY_H
#define NUWA_PERSIST_OVERLAY_H

#include <stddef.h>
#include <stdint.h>
#include "NuwaExt4Ro.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_PERSIST_OV_MAX_ENTRIES 512u
#define NUWA_PERSIST_OV_MAX_PATH    160u
#define NUWA_PERSIST_OV_MAX_FILE    65536u

typedef void *(*NuwaOvAllocFn)(void *ctx, size_t bytes);
typedef void  (*NuwaOvFreeFn)(void *ctx, void *ptr, size_t bytes);

typedef struct {
    uint8_t used;
    uint8_t dead;       /* tombstone: hides underlying read-only ext4 file */
    uint8_t is_dir;
    uint8_t pad;
    uint32_t size;
    uint32_t cap;
    uint8_t *data;
    char path[NUWA_PERSIST_OV_MAX_PATH];
} NuwaPersistOvEntry;

typedef struct {
    NuwaExt4Vol *ro_vol;        /* strictly read-only backing ext4 (may be NULL) */
    NuwaOvAllocFn alloc_fn;
    NuwaOvFreeFn free_fn;
    void *mem_ctx;
    NuwaPersistOvEntry entries[NUWA_PERSIST_OV_MAX_ENTRIES];
    uint32_t used_count;
    uint32_t write_ops;
    uint32_t rename_ops;
    uint32_t remove_ops;
} NuwaPersistOverlay;

void nuwa_ov_init(NuwaPersistOverlay *ov, NuwaExt4Vol *ro_vol,
                  NuwaOvAllocFn alloc_fn, NuwaOvFreeFn free_fn, void *mem_ctx);
void nuwa_ov_destroy(NuwaPersistOverlay *ov);

/* Kind: 0 = missing, 1 = file, 2 = directory. Size set for files when non-NULL. */
int nuwa_ov_stat(NuwaPersistOverlay *ov, const char *path, uint64_t *out_size);
/* Read [offset, offset+len) from overlay (or RO ext4 if absent in overlay). */
int nuwa_ov_read(NuwaPersistOverlay *ov, const char *path,
                 uint64_t offset, void *dst, size_t len, size_t *out_read);
/* Create/truncate or append into RAM overlay only. Returns 0 or negative errno. */
int nuwa_ov_write(NuwaPersistOverlay *ov, const char *path,
                  const void *src, size_t len, uint8_t append, uint8_t truncate_first);
/* Ensure virtual directory exists in RAM overlay. */
int nuwa_ov_mkdir(NuwaPersistOverlay *ov, const char *path);
/* Rename file in RAM overlay (clones RO file if source only exists on RO ext4). */
int nuwa_ov_rename(NuwaPersistOverlay *ov, const char *src_path, const char *dst_path);
/* Tombstone file in RAM overlay (never modifies RO ext4). */
int nuwa_ov_remove(NuwaPersistOverlay *ov, const char *path);
/* Iterate direct children of dir_path (overlay + RO ext4, hiding tombstones).
 * *io_cursor starts at 0. Returns 1 per entry, 0 at end, <0 on error. */
int nuwa_ov_readdir(NuwaPersistOverlay *ov, const char *dir_path,
                    uint64_t *io_cursor, char out_name[96], uint8_t *out_is_dir);

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PERSIST_OVERLAY_H */
