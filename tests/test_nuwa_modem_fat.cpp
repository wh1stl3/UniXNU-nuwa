// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan test for NuwaModemFat.h (4096 B /image/* and 512 B root FAT16).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "NuwaModemFat.h"

static bool memRead(void *ctx, uint64_t lba, uint32_t blocks, void *dst) {
    const auto *disk = static_cast<const std::vector<uint8_t> *>(ctx);
    const size_t off = static_cast<size_t>(lba) * 4096u;
    const size_t bytes = static_cast<size_t>(blocks) * 4096u;
    if (off + bytes > disk->size()) return false;
    memcpy(dst, disk->data() + off, bytes);
    return true;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = v >> 24; }

int main(void) {
    // 512-byte sector FAT16 image with root file "HMTBTFW20TLV" (8.3 "HMTBTFW20TLV")
    std::vector<uint8_t> disk(64u * 4096u, 0);
    uint8_t *bpb = disk.data();
    put16(bpb + 11, 512u);   // bps = 512
    bpb[13] = 4u;            // spc = 4 (2 KiB cluster)
    put16(bpb + 14, 1u);     // rsv = 1
    bpb[16] = 1u;            // nfats = 1
    put16(bpb + 17, 16u);    // rootEnt = 16 -> rootBlocks = 1 sector (sector 2)
    put16(bpb + 19, 128u);   // totSec = 128
    put16(bpb + 22, 1u);     // spf16 = 1 -> fatStart=1, rootStart=2, dataStart=3
    // FAT at sector 1 (offset 512): cluster 2 -> EOC (0xFFFF)
    put16(disk.data() + 512u + 2u * 2u, 0xFFFFu);
    // Root dir at sector 2 (offset 1024): LFN + 8.3 entry for "hmtbtfw20.tlv"
    uint8_t *ent = disk.data() + 1024u;
    memcpy(ent, "HMTBTFW2TLV", 11);
    ent[11] = 0x20u;
    put16(ent + 26, 2u);     // cluster 2
    put32(ent + 28, 12u);    // size 12
    memcpy(disk.data() + 3u * 512u, "QCA_BT_FW_20", 12);

    NuwaModemFat::Fs fs = {};
    fs.readBlocks = memRead;
    fs.ctx = &disk;
    assert(fs.mountFat16At(0u, 64u));
    assert(fs.bps == 512u);
    uint8_t out[32] = {};
    assert(fs.readFile("hmtbtfw2.tlv", out, sizeof(out)) == 12u);
    assert(memcmp(out, "QCA_BT_FW_20", 12) == 0);
    printf("NUWA_MODEM_FAT_TEST_OK\n");
    return 0;
}
