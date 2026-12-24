/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit tests for nuwa SM8550 ADSP Sensors core stack:
 *   1. NuwaExt4Ro (read-only 4 KiB ext4 mount/lookup/read/readdir)
 *   2. NuwaPersistOverlay (pure-RAM write/append/rename/tombstone/readdir, zero RO writes)
 *   3. SensorsPb + SensorsSsc (QMI/protobuf SUID & sensor event encode/decode)
 *   4. SensorsFixed (float->16.16/lux conversions, axis maps)
 *   5. SensorsOrient (portrait/landscape/face-up, 250 ms hold, shake rejection)
 */
#include "../NuwaExt4Ro.h"
#include "../NuwaPersistOverlay.h"
#include "../SensorsFixed.h"
#include "../SensorsFastrpc.h"
#include "../SensorsOrient.h"
#include "../SensorsPb.h"
#include "../SensorsSsc.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLK_SZ 4096u
#define IMG_BLKS 32u

static uint8_t g_img[IMG_BLKS * BLK_SZ];
static uint8_t g_img_snap[IMG_BLKS * BLK_SZ];

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t float_bits(float f) {
    uint32_t u = 0u;
    memcpy(&u, &f, 4u);
    return u;
}

static int mem_read_blocks(void *ctx, uint64_t lba4k, uint32_t count4k, uint8_t *dst) {
    (void)ctx;
    if (lba4k + count4k > IMG_BLKS) return -5;
    memcpy(dst, g_img + lba4k * BLK_SZ, (size_t)count4k * BLK_SZ);
    return 0;
}

static void *test_alloc(void *ctx, size_t n) { (void)ctx; return malloc(n); }
static void  test_free(void *ctx, void *p, size_t n) { (void)ctx; (void)n; free(p); }

static void put_extent0(uint8_t *inode, uint32_t pblk) {
    wr32(inode + 0x20u, 0x80000u); /* EXT4_EXTENTS_FL */
    wr16(inode + 0x28u, 0xF30Au);  /* magic */
    wr16(inode + 0x2Au, 1u);       /* entries */
    wr16(inode + 0x2Cu, 4u);       /* max */
    wr16(inode + 0x2Eu, 0u);       /* depth 0 */
    wr32(inode + 0x34u, 0u);       /* ee_block */
    wr16(inode + 0x38u, 1u);       /* ee_len */
    wr16(inode + 0x3Au, 0u);       /* ee_start_hi */
    wr32(inode + 0x3Cu, pblk);     /* ee_start_lo */
}

static uint32_t add_dirent(uint8_t *blk, uint32_t off, uint32_t ino, const char *name, uint8_t ftype, uint16_t rec_len) {
    uint8_t nl = (uint8_t)strlen(name);
    wr32(blk + off, ino);
    wr16(blk + off + 4u, rec_len);
    blk[off + 6u] = nl;
    blk[off + 7u] = ftype;
    memcpy(blk + off + 8u, name, nl);
    return off + rec_len;
}

static void build_test_ext4(void) {
    memset(g_img, 0, sizeof(g_img));
    /* Block 0: superblock at +1024 */
    uint8_t *sb = g_img + 1024u;
    wr32(sb + 0x00u, 64u);     /* inodes_count */
    wr32(sb + 0x04u, IMG_BLKS);/* blocks_count */
    wr32(sb + 0x18u, 2u);      /* log_block_size = 2 -> 4 KiB */
    wr32(sb + 0x20u, IMG_BLKS);/* blocks_per_group */
    wr32(sb + 0x28u, 64u);     /* inodes_per_group */
    wr16(sb + 0x38u, 0xEF53u); /* magic */
    wr16(sb + 0x58u, 256u);    /* inode_size */
    wr16(sb + 0xFEu, 32u);     /* desc_size */
    /* Block 1: group descriptor -> inode table @ block 2 */
    wr32(g_img + 1u * BLK_SZ + 8u, 2u);
    /* Inode 2: root dir @ block 6 */
    uint8_t *in2 = g_img + 2u * BLK_SZ + 1u * 256u;
    wr16(in2, 0x41EDu); wr32(in2 + 4u, BLK_SZ); put_extent0(in2, 6u);
    /* Inode 12: /sensors dir @ block 7 */
    uint8_t *in12 = g_img + 2u * BLK_SZ + 11u * 256u;
    wr16(in12, 0x41EDu); wr32(in12 + 4u, BLK_SZ); put_extent0(in12, 7u);
    /* Inode 13: /sensors/nuwa_cal.json @ block 8 */
    const char *cal = "{\"chip\":\"nuwa_imu\",\"bias\":[1,2,3]}";
    uint8_t *in13 = g_img + 2u * BLK_SZ + 12u * 256u;
    wr16(in13, 0x81A4u); wr32(in13 + 4u, (uint32_t)strlen(cal)); put_extent0(in13, 8u);
    memcpy(g_img + 8u * BLK_SZ, cal, strlen(cal));
    /* Root dir entries */
    uint8_t *droot = g_img + 6u * BLK_SZ;
    uint32_t o = add_dirent(droot, 0u, 2u, ".", 2u, 12u);
    o = add_dirent(droot, o, 2u, "..", 2u, 12u);
    (void)add_dirent(droot, o, 12u, "sensors", 2u, (uint16_t)(BLK_SZ - o));
    /* /sensors dir entries */
    uint8_t *dsens = g_img + 7u * BLK_SZ;
    o = add_dirent(dsens, 0u, 12u, ".", 2u, 12u);
    o = add_dirent(dsens, o, 2u, "..", 2u, 12u);
    (void)add_dirent(dsens, o, 13u, "nuwa_cal.json", 1u, (uint16_t)(BLK_SZ - o));
    memcpy(g_img_snap, g_img, sizeof(g_img));
}

static void test_ext4_and_overlay(void) {
    build_test_ext4();
    NuwaExt4Vol vol;
    assert(nuwa_ext4_mount(&vol, mem_read_blocks, NULL, 0u, IMG_BLKS) == 0);
    NuwaPersistOverlay ov;
    nuwa_ov_init(&ov, &vol, test_alloc, test_free, NULL);

    uint64_t sz = 0u;
    assert(nuwa_ov_stat(&ov, "/sensors", &sz) == 2);
    assert(nuwa_ov_stat(&ov, "/sensors/nuwa_cal.json", &sz) == 1 && sz == 34u);

    char buf[128] = {0};
    size_t got = 0u;
    assert(nuwa_ov_read(&ov, "/sensors/nuwa_cal.json", 0u, buf, sizeof(buf) - 1u, &got) == 0);
    assert(got == 34u && strstr(buf, "nuwa_imu") != NULL);

    /* Write temp file in RAM overlay and atomic rename over RO file. */
    const char *upd = "{\"chip\":\"nuwa_imu\",\"cal\":99}";
    assert(nuwa_ov_write(&ov, "/sensors/temp.json", upd, strlen(upd), 0u, 1u) == 0);
    assert(nuwa_ov_rename(&ov, "/sensors/temp.json", "/sensors/nuwa_cal.json") == 0);
    assert(nuwa_ov_stat(&ov, "/sensors/temp.json", &sz) == 0);
    memset(buf, 0, sizeof(buf));
    assert(nuwa_ov_read(&ov, "/sensors/nuwa_cal.json", 0u, buf, sizeof(buf) - 1u, &got) == 0);
    assert(got == strlen(upd) && strcmp(buf, upd) == 0);

    /* Append into new RAM file + remove RO file via tombstone. */
    assert(nuwa_ov_write(&ov, "/sensors/live.log", "A", 1u, 1u, 0u) == 0);
    assert(nuwa_ov_write(&ov, "/sensors/live.log", "B", 1u, 1u, 0u) == 0);
    memset(buf, 0, sizeof(buf));
    assert(nuwa_ov_read(&ov, "/sensors/live.log", 0u, buf, sizeof(buf) - 1u, &got) == 0);
    assert(got == 2u && strcmp(buf, "AB") == 0);

    /* Readdir sees nuwa_cal.json + live.log, then after removing nuwa_cal.json sees only live.log. */
    uint64_t cur = 0u;
    char name[96];
    uint8_t isd = 0u;
    int seen_cal = 0, seen_live = 0;
    while (nuwa_ov_readdir(&ov, "/sensors", &cur, name, &isd) > 0) {
        if (strcmp(name, "nuwa_cal.json") == 0) seen_cal++;
        if (strcmp(name, "live.log") == 0) seen_live++;
    }
    assert(seen_cal == 1 && seen_live == 1);
    assert(nuwa_ov_remove(&ov, "/sensors/nuwa_cal.json") == 0);
    assert(nuwa_ov_stat(&ov, "/sensors/nuwa_cal.json", &sz) == 0);

    /* CRITICAL INVARIANT: physical backing ext4 image is 100% untouched byte-for-byte. */
    assert(memcmp(g_img, g_img_snap, sizeof(g_img)) == 0);
    nuwa_ov_destroy(&ov);
}

static void test_fixed_and_orient(void) {
    /* Gravity +9.80665 m/s^2 on hub -> -1.0 g (-65536) in iOS convention. */
    int32_t g_ios = sfx_accel_ios(float_bits(9.80665f));
    assert(g_ios >= -65600 && g_ios <= -65470);
    assert(sfx_lux(float_bits(345.6f), 1000u) == 346u);
    assert(sfx_lux(float_bits(-10.0f), 1000u) == 0u);
    int32_t w_ios = sfx_fixed(float_bits(1.5f));
    assert(w_ios == 98304);

    SfxAxes a, g, m;
    sfx_axes_identity(&a); sfx_axes_identity(&g); sfx_axes_identity(&m);
    assert(sfx_axes_parse("a+x+y+z,g-y+x+z,m+x-y+z", &a, &g, &m) == 0);
    int32_t in[3] = {10, 20, 30}, out[3] = {0};
    sfx_axes_apply(&g, in, out);
    assert(out[0] == -20 && out[1] == 10 && out[2] == 30);

    SnoState st;
    sno_init(&st);
    const int32_t one_g = 1 << 16;
    /* Portrait held for 250 ms. */
    assert(sno_update(&st, 0, -one_g, 0, 1000u) == -1);
    assert(sno_update(&st, 0, -one_g, 0, 1200u) == -1);
    assert(sno_update(&st, 0, -one_g, 0, 1250u) == SNO_PORTRAIT);
    /* Shaking (2g) rejected. */
    assert(sno_update(&st, 2 * one_g, 0, 0, 1600u) == -1);
    /* Landscape left held 250 ms. */
    assert(sno_update(&st, -one_g, 0, 0, 2000u) == -1);
    assert(sno_update(&st, -one_g, 0, 0, 2250u) == SNO_LANDSCAPE_LEFT);
    /* Face up held 250 ms. */
    assert(sno_update(&st, 0, 0, -one_g, 3000u) == -1);
    assert(sno_update(&st, 0, 0, -one_g, 3250u) == SNO_FACE_UP);
}

static void test_ssc_pb_roundtrip(void) {
    uint8_t suid_pay[128];
    uint32_t pn = ssc_build_suid_req(suid_pay, sizeof(suid_pay), "accel", 1, 1);
    assert(pn > 0u);
    const SscSuid lookup_suid = {0xababababababababULL, 0xababababababababULL};
    uint8_t req_pb[256];
    uint32_t rn = ssc_build_request(req_pb, sizeof(req_pb), &lookup_suid, SSC_MSG_SUID_REQ, 0u, suid_pay, pn, -1);
    assert(rn > pn);
    uint8_t qmi[320];
    uint32_t qn = ssc_build_qmi_request(qmi, sizeof(qmi), 1u, req_pb, rn, -1);
    assert(qn > rn + SSC_QMI_HEADER);
    SscQmi parsed;
    assert(ssc_qmi_parse(qmi, qn, &parsed) == 0);
    assert(parsed.type == SSC_QMI_REQUEST && parsed.transaction == 1u && parsed.message == SSC_QMI_REQ);

    uint8_t cfg_pay[64];
    uint32_t cn = ssc_build_sensor_config(cfg_pay, sizeof(cfg_pay), float_bits(25.0f));
    assert(cn > 0u);
    const SscSuid dummy = {0x1122334455667788ULL, 0x99aabbccddeeff00ULL};
    uint8_t sreq[256];
    uint32_t sn = ssc_build_request(sreq, sizeof(sreq), &dummy, SSC_MSG_SENSOR_CONFIG, 0u, cfg_pay, cn, -1);
    assert(sn > cn);
    uint8_t oreq[256];
    uint32_t on = ssc_build_request(oreq, sizeof(oreq), &dummy, SSC_MSG_ON_CHANGE_CONFIG, 0u, NULL, 0u, -1);
    assert(on > 10u);
}

static void test_fastrpc_wire_layout(void) {
    const uint64_t dspA = 0x4d0800000ULL;
    const uint64_t dspB = dspA + SFRPC_B_META_OFF;
    uint8_t meta[SFRPC_META_CAP];
    SfrpcRemoteArg ra;
    SfrpcInvokeBuf ib;
    SfrpcPhyPage pp;
    uint32_t pages = 0u;

    /* 1. INIT_ATTACH_SNS: N=1, rpra@0, inv@16, phy@24, total=40 <= 512, IN0@0x200 disjoint */
    SfrpcBuf init_bufs[1] = {{dspA + SFRPC_A_IN0_OFF, 4ULL, dspA, 4096ULL}};
    assert(sfrpc_pack_meta(meta, sizeof(meta), init_bufs, 1u, &pages) == 0);
    assert(pages == 1u);
    memcpy(&ra, meta + 0u, sizeof(ra));
    memcpy(&ib, meta + 16u, sizeof(ib));
    memcpy(&pp, meta + 24u, sizeof(pp));
    assert(ra.pv == dspA + SFRPC_A_IN0_OFF && ra.len == 4ULL);
    assert(ib.num_pages == 1u && ib.pgidx == 0u);
    assert(pp.addr == dspA && pp.size == 4096ULL);
    assert(24u + 16u <= SFRPC_A_IN0_OFF);

    /* 2. LISTENER_NEXT2 initial (buf[1].len == 0): N=4, rpra@0, inv@64, phy@96, pages=3 */
    SfrpcBuf next_init[4] = {
        {dspA + SFRPC_A_IN0_OFF, 16ULL, dspA, SFRPC_A_WINDOW_SIZE},
        {0ULL, 0ULL, 0ULL, 0ULL},
        {dspA + SFRPC_A_OUT0_OFF, 16ULL, dspA, SFRPC_A_WINDOW_SIZE},
        {dspA + SFRPC_A_REQ_OFF, SFRPC_A_REQ_CAP, dspA, SFRPC_A_WINDOW_SIZE},
    };
    assert(sfrpc_pack_meta(meta, sizeof(meta), next_init, 4u, &pages) == 0);
    assert(pages == 3u);
    const uint32_t exp_np[4] = {1u, 0u, 1u, 1u};
    const uint32_t exp_pi[4] = {0u, 0u, 1u, 2u};
    for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(&ib, meta + 64u + i * 8u, sizeof(ib));
        assert(ib.num_pages == exp_np[i] && ib.pgidx == exp_pi[i]);
    }
    for (uint32_t p = 0u; p < 3u; ++p) {
        memcpy(&pp, meta + 96u + p * 16u, sizeof(pp));
        assert(pp.addr == dspA && pp.size == SFRPC_A_WINDOW_SIZE);
    }
    assert(96u + 3u * 16u <= SFRPC_A_IN0_OFF);

    /* 3. LISTENER_NEXT2 reply (buf[1].len == 64): N=4, pages=4, meta_end=160 <= 512 */
    SfrpcBuf next_rep[4] = {
        {dspA + SFRPC_A_IN0_OFF, 16ULL, dspA, SFRPC_A_WINDOW_SIZE},
        {dspA + SFRPC_A_PBUF_OFF, 64ULL, dspA, SFRPC_A_WINDOW_SIZE},
        {dspA + SFRPC_A_OUT0_OFF, 16ULL, dspA, SFRPC_A_WINDOW_SIZE},
        {dspA + SFRPC_A_REQ_OFF, SFRPC_A_REQ_CAP, dspA, SFRPC_A_WINDOW_SIZE},
    };
    assert(sfrpc_pack_meta(meta, sizeof(meta), next_rep, 4u, &pages) == 0);
    assert(pages == 4u);
    for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(&ib, meta + 64u + i * 8u, sizeof(ib));
        assert(ib.num_pages == 1u && ib.pgidx == i);
        memcpy(&pp, meta + 96u + i * 16u, sizeof(pp));
        assert(pp.addr == dspA && pp.size == SFRPC_A_WINDOW_SIZE);
    }
    assert(96u + 4u * 16u == 160u && 160u <= SFRPC_META_CAP);

    /* 4. OPEN(adsp_default_listener) in Region B (disjoint from Region A 0x0000..0x7fff) */
    SfrpcBuf open_bufs[4] = {
        {dspA + SFRPC_B_IN0_OFF, 8ULL, dspB, SFRPC_B_WINDOW_SIZE},
        {dspA + SFRPC_B_URI_OFF, 22ULL, dspB, SFRPC_B_WINDOW_SIZE},
        {dspA + SFRPC_B_OUT0_OFF, 8ULL, dspB, SFRPC_B_WINDOW_SIZE},
        {dspA + SFRPC_B_OUT1_OFF, SFRPC_B_OUT1_CAP, dspB, SFRPC_B_WINDOW_SIZE},
    };
    assert(SFRPC_B_META_OFF >= SFRPC_A_WINDOW_SIZE);
    assert(SFRPC_B_IN0_OFF >= SFRPC_B_META_OFF + SFRPC_META_CAP);
    assert(SFRPC_B_URI_OFF > SFRPC_B_IN0_OFF + 8u);
    assert(SFRPC_B_OUT0_OFF > SFRPC_B_URI_OFF + 22u);
    assert(SFRPC_B_OUT1_OFF > SFRPC_B_OUT0_OFF + 8u);
    assert(SFRPC_B_OUT1_OFF + SFRPC_B_OUT1_CAP <= SFRPC_B_META_OFF + SFRPC_B_WINDOW_SIZE);
    assert(sfrpc_pack_meta(meta, sizeof(meta), open_bufs, 4u, &pages) == 0);
    assert(pages == 4u);
    for (uint32_t i = 0u; i < 4u; ++i) {
        memcpy(&pp, meta + 96u + i * 16u, sizeof(pp));
        assert(pp.addr == dspB && pp.size == SFRPC_B_WINDOW_SIZE);
    }

    /* 5. Reject missing page_addr/page_size and metadata overflow */
    SfrpcBuf bad[1] = {{dspA + SFRPC_A_IN0_OFF, 4ULL, 0ULL, 4096ULL}};
    assert(sfrpc_pack_meta(meta, sizeof(meta), bad, 1u, &pages) == -1);
    assert(sfrpc_pack_meta(meta, 32u, init_bufs, 1u, &pages) == -1);
}

int main(void) {
    test_ext4_and_overlay();
    test_fixed_and_orient();
    test_ssc_pb_roundtrip();
    test_fastrpc_wire_layout();
    printf("PASS: nuwa SM8550 Sensors host tests (ext4 RO, RAM overlay 0-write, fixed/axes, orient, SSC/PB, FastRPC)\n");
    return 0;
}
