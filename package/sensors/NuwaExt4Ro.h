/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Minimal, allocation-free, read-only ext4 filesystem reader for nuwa (SM8550) UFS
 * LUN 0 partitions (e.g., persist @ LBA 8 and vendor @ super_6).
 *
 * Supports 4 KiB blocks, extent trees (depth 0..2), regular files, directories,
 * and linear directory iteration. Host-testable under ASan/UBSan.
 */
#ifndef NUWA_EXT4_RO_H
#define NUWA_EXT4_RO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*NuwaExt4ReadFn)(void *ctx, uint64_t lba4k, uint32_t count4k, uint8_t *dst);

typedef struct {
    NuwaExt4ReadFn read_blocks;
    void *ctx;
    uint64_t part_first_lba;
    uint64_t part_blocks;
    uint32_t blocks_count;
    uint32_t inodes_count;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint16_t inode_size;
    uint16_t desc_size;
    uint8_t mounted;
    /* Scratch 4 KiB buffers inside volume struct (keeps kernel stack tiny!) */
    uint8_t blk_a[4096];
    uint8_t blk_b[4096];
    uint8_t blk_c[4096];
} NuwaExt4Vol;

typedef struct {
    uint32_t ino;
    uint16_t mode;
    uint64_t size;
    uint8_t is_dir;
    uint8_t raw_inode[256];
} NuwaExt4Node;

typedef struct {
    char name[96];
    uint32_t ino;
    uint8_t file_type;
} NuwaExt4DirEnt;

int nuwa_ext4_mount(NuwaExt4Vol *vol, NuwaExt4ReadFn read_blocks, void *ctx,
                     uint64_t part_first_lba, uint64_t part_blocks);

int nuwa_ext4_lookup(NuwaExt4Vol *vol, const char *path, NuwaExt4Node *out);

int nuwa_ext4_read(NuwaExt4Vol *vol, const NuwaExt4Node *node,
                    uint64_t offset, void *dst, size_t len, size_t *out_read);

/* Enumerate directory entries starting at byte offset *io_cursor.
 * Returns 1 when an entry is produced, 0 at end of directory, <0 on error. */
int nuwa_ext4_readdir(NuwaExt4Vol *vol, const NuwaExt4Node *dir,
                       uint64_t *io_cursor, NuwaExt4DirEnt *out);

#ifdef __cplusplus
}
#endif

#endif /* NUWA_EXT4_RO_H */
