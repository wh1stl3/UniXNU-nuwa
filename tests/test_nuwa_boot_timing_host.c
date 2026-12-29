/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/NuwaBootTimingCore.h"

/* Minimal standalone FIPS 180-4 SHA-256 context to prove subpage-0 flat-context
 * midstate reuse produces bit-for-bit identical 16 KiB + 4x 4 KiB digests (#9). */
struct mini_sha256_ctx {
    uint64_t nbits;
    uint32_t h[8];
    uint8_t  buf[64];
    uint32_t num;
};

static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void mini_sha256_block(uint32_t h[8], const uint8_t blk[64]) {
    static const uint32_t K[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t w[64];
    for (unsigned i = 0u; i < 16u; ++i) {
        w[i] = ((uint32_t)blk[i * 4u] << 24) | ((uint32_t)blk[i * 4u + 1u] << 16) |
               ((uint32_t)blk[i * 4u + 2u] << 8) | (uint32_t)blk[i * 4u + 3u];
    }
    for (unsigned i = 16u; i < 64u; ++i) {
        uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (unsigned i = 0u; i < 64u; ++i) {
        uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void mini_sha256_init(struct mini_sha256_ctx *c) {
    memset(c, 0, sizeof(*c));
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu; c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
}

static void mini_sha256_update(struct mini_sha256_ctx *c, const uint8_t *data, size_t len) {
    c->nbits += (uint64_t)len * 8ULL;
    for (size_t i = 0u; i < len; ++i) {
        c->buf[c->num++] = data[i];
        if (c->num == 64u) {
            mini_sha256_block(c->h, c->buf);
            c->num = 0u;
        }
    }
}

static void mini_sha256_final(uint8_t out[32], struct mini_sha256_ctx *c) {
    c->buf[c->num++] = 0x80u;
    if (c->num > 56u) {
        while (c->num < 64u) c->buf[c->num++] = 0u;
        mini_sha256_block(c->h, c->buf);
        c->num = 0u;
    }
    while (c->num < 56u) c->buf[c->num++] = 0u;
    for (unsigned i = 0u; i < 8u; ++i) {
        c->buf[56u + i] = (uint8_t)(c->nbits >> (56u - i * 8u));
    }
    mini_sha256_block(c->h, c->buf);
    for (unsigned i = 0u; i < 8u; ++i) {
        out[i * 4u + 0u] = (uint8_t)(c->h[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(c->h[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(c->h[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)c->h[i];
    }
}

static void verify_subpage0_midstate_equivalence(void) {
    static uint8_t block[16384];
    for (size_t i = 0u; i < sizeof(block); ++i) {
        block[i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
    }
    const size_t test_lengths[] = { 16384u, 8192u, 4096u, 4097u, 1500u, 1u };
    for (size_t t = 0u; t < sizeof(test_lengths) / sizeof(test_lengths[0]); ++t) {
        const size_t length = test_lengths[t];
        uint8_t ref_16k[32], ref_sub[4][32];
        uint8_t opt_16k[32], opt_sub[4][32];
        memset(ref_sub, 0, sizeof(ref_sub));
        memset(opt_sub, 0, sizeof(opt_sub));

        struct mini_sha256_ctx ctx, sub0_ctx;
        /* Reference double-hash path */
        mini_sha256_init(&ctx);
        mini_sha256_update(&ctx, block, length);
        mini_sha256_final(ref_16k, &ctx);
        for (size_t sub = 0u; sub < length; sub += 4096u) {
            size_t bytes = (length - sub < 4096u) ? (length - sub) : 4096u;
            mini_sha256_init(&ctx);
            mini_sha256_update(&ctx, block + sub, bytes);
            mini_sha256_final(ref_sub[sub >> 12], &ctx);
        }

        /* Optimized subpage-0 midstate reuse path (as in ubc_subr.c) */
        const size_t sub0_bytes = (length < 4096u) ? length : 4096u;
        mini_sha256_init(&ctx);
        mini_sha256_update(&ctx, block, sub0_bytes);
        sub0_ctx = ctx;
        if (length > sub0_bytes) {
            mini_sha256_update(&ctx, block + sub0_bytes, length - sub0_bytes);
        }
        mini_sha256_final(opt_16k, &ctx);
        assert(memcmp(ref_16k, opt_16k, 32u) == 0);

        uint8_t d0[32];
        memcpy(d0, opt_16k, 32u);
        if (length > sub0_bytes) {
            mini_sha256_final(d0, &sub0_ctx);
        }
        memcpy(opt_sub[0], d0, 32u);
        for (size_t sub = 4096u; sub < length; sub += 4096u) {
            size_t bytes = (length - sub < 4096u) ? (length - sub) : 4096u;
            mini_sha256_init(&ctx);
            mini_sha256_update(&ctx, block + sub, bytes);
            mini_sha256_final(opt_sub[sub >> 12], &ctx);
        }
        assert(memcmp(ref_sub, opt_sub, sizeof(ref_sub)) == 0);
    }
}

int main(void) {
    struct nuwa_bt_table t;
    memset(&t, 0, sizeof(t));
    t.cntfrq = 19200000ULL; /* SM8550 QTimer 19.2 MHz */
    t.epoch_cntpct = 19200000ULL * 5ULL; /* 5.0s pre-XNU */

    /* 1. Ticks to ms & 0.1s rounding */
    assert(nuwa_bt_ticks_to_ms(19200000ULL, 19200000ULL) == 1000ULL);
    assert(nuwa_bt_ticks_to_ms(19200000ULL * 100ULL, 19200000ULL) == 100000ULL);
    assert(nuwa_bt_ticks_to_ms(100ULL, 0ULL) == 0ULL);

    uint64_t s = 0, f = 0;
    nuwa_bt_ms_to_ds(1249ULL, &s, &f);
    assert(s == 1u && f == 2u);
    nuwa_bt_ms_to_ds(1250ULL, &s, &f);
    assert(s == 1u && f == 3u);
    nuwa_bt_ms_to_ds(1999ULL, &s, &f);
    assert(s == 2u && f == 0u);

    /* 2. Record Stage 1 + Stage 2 + overflow safety */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 18ULL, NUWA_BT_PHASE_STAGE1, 0u, "ufs_ready"));
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 30ULL, NUWA_BT_PHASE_STAGE1, 1u, "handoff"));
    assert(t.handoff_idx == 2u);
    /* Late S1 daemon after handoff must NOT overwrite stage1_bar */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 33ULL, NUWA_BT_PHASE_STAGE1, 0u, "exec:trustd"));
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 40ULL, NUWA_BT_PHASE_STAGE2, 0u, "first_swap"));
    /* Lazy installd after first_swap must NOT inflate stage2_logo */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 65ULL, NUWA_BT_PHASE_STAGE2, 0u, "exec:installd"));

    char buf[4096];
    int n = nuwa_bt_format_table(&t, buf, sizeof(buf));
    assert(n > 0 && (size_t)n < sizeof(buf));
    assert(strstr(buf, "stage1_bar=35.0s") != NULL);
    assert(strstr(buf, "stage2_logo=10.0s") != NULL);

    for (uint32_t i = 0; i < NUWA_BT_MAX_SLOTS + 10u; ++i) {
        (void)nuwa_bt_record(&t, t.epoch_cntpct + i * 1000ULL, NUWA_BT_PHASE_STAGE2, 0u, "overflow_check");
    }
    assert(t.count == NUWA_BT_MAX_SLOTS);

    /* 3. .addon-digest FNV-1a determinism & mutation sensitivity */
    const char a[] = "NGPUADD2-sample-payload";
    const char b[] = "NGPUADD2-sample-payloae";
    uint64_t ha1 = nuwa_addon_fnv1a64(0ULL, a, sizeof(a) - 1u);
    uint64_t ha2 = nuwa_addon_fnv1a64(0ULL, a, sizeof(a) - 1u);
    uint64_t hb = nuwa_addon_fnv1a64(0ULL, b, sizeof(b) - 1u);
    assert(ha1 == ha2 && ha1 != hb && ha1 != 0ULL);

    /* 4. CS4K summary line at 24 MHz scaled Mach timebase & zero-Hz safety (#9) */
    struct nuwa_cs4k_snap cs = {
        .ready_blobs = 75ULL,
        .parallel_blobs = 69ULL,
        .full_blocks = 260608ULL,
        .bytes = 4072ULL * 1024ULL * 1024ULL,
        .read_ticks = 24000000ULL * 2ULL,
        .hash_ticks = 24000000ULL * 16ULL,
        .wall_ticks = 24000000ULL * 3ULL + 2400000ULL, /* 3100 ms */
        .tb_hz = 24000000ULL,
    };
    char cs_buf[256];
    int cn = nuwa_bt_format_cs4k_line(&cs, cs_buf, sizeof(cs_buf));
    assert(cn > 0 && (size_t)cn < sizeof(cs_buf));
    assert(strcmp(cs_buf, "CS4K blobs=75 par=69 blocks=260608 MiB=4072 wall=3100ms cpu_read=2000ms cpu_hash=16000ms\n") == 0);

    int tn = nuwa_bt_format_table_with_cs4k(&t, &cs, buf, sizeof(buf));
    assert(tn > n && (size_t)tn < sizeof(buf));
    assert(strstr(buf, "CS4K blobs=75 par=69 blocks=260608 MiB=4072 wall=3100ms") != NULL);

    struct nuwa_cs4k_snap cs_zero_hz = cs;
    cs_zero_hz.tb_hz = 0ULL;
    assert(nuwa_bt_format_cs4k_line(&cs_zero_hz, cs_buf, sizeof(cs_buf)) > 0);
    assert(strstr(cs_buf, "wall=0ms cpu_read=0ms cpu_hash=0ms") != NULL);

    char tiny[16];
    int trunc_n = nuwa_bt_format_cs4k_line(&cs, tiny, sizeof(tiny));
    assert(trunc_n == (int)(sizeof(tiny) - 1u));
    assert(tiny[sizeof(tiny) - 1u] == '\0');

    /* 5. Subpage-0 SHA-256 midstate reuse equivalence across full/partial blocks */
    verify_subpage0_midstate_equivalence();

    printf("PASS test_nuwa_boot_timing_host\n");
    return 0;
}
