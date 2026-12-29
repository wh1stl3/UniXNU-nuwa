/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaPasscodeCore.h — Pure C11 software keybag core for nuwa (#21).
 *
 * Implements:
 *   - RFC 6234 / RFC 2898 SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256 salted verifier
 *   - Serialized keybag blob ('NKSB' v1, 136 bytes) for aks_save_bag / aks_load_bag
 *   - Lock / unlock / bio-unlock (sls=7) state machine
 *   - Capped backoff (<= 900s) and hard no-wipe guarantee via NuwaPasscodeEscapePolicy.h
 *
 * Zero IOKit dependencies so host ASan+UBSan+-Werror tests verify every path directly.
 */
#ifndef NUWA_PASSCODE_CORE_H
#define NUWA_PASSCODE_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../NuwaPasscodeEscapePolicy.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NUWA_AKS_RET_OK             = 0,
    NUWA_AKS_RET_ERROR          = (int32_t)0xE00002BC,
    NUWA_AKS_RET_NO_SPACE       = (int32_t)0xE00002BF,
    NUWA_AKS_RET_BAD_ARG        = (int32_t)0xE00002C2,
    NUWA_AKS_RET_BAD_PASSWORD   = (int32_t)0xE00002CE,
    NUWA_AKS_RET_BUSY           = (int32_t)0xE00002D8,
    NUWA_AKS_RET_NO_PERM        = (int32_t)0xE00002E2,
    NUWA_AKS_RET_NOT_FOUND      = (int32_t)0xE00002F0,
};

enum {
    NUWA_AKS_STATE_LOCKED        = 0x0001u,
    NUWA_AKS_STATE_NO_PIN        = 0x0002u,
    NUWA_AKS_STATE_BEEN_UNLOCKED = 0x0004u,
    NUWA_AKS_STATE_MESA_TOKEN    = 0x0010u,
};

enum {
    NUWA_AKS_EVENT_LOCK_STATE    = 0xe3ffd00du,
    NUWA_AKS_EVENT_FIRST_UNLOCK  = 0xe3ffd00fu,
};

enum {
    NUWA_AKS_SLS_UNLOCKED        = 0u,
    NUWA_AKS_SLS_LOCKED          = 1u,
    NUWA_AKS_SLS_LOCKING         = 2u,
    NUWA_AKS_SLS_DISABLED        = 3u,
    NUWA_AKS_SLS_BIO_UNLOCKED    = 7u,
};

#define NUWA_AKS_MAX_BAGS        16u
#define NUWA_AKS_MAX_SECRET_LEN  256u
#define NUWA_AKS_PBKDF2_ITERS    10000u
#define NUWA_AKS_BAG_BLOB_SIZE   136u
#define NUWA_AKS_BAG_MAGIC       0x42534B4Eu /* 'NKSB' */
#define NUWA_AKS_BAG_VERSION     1u

typedef struct {
    uint8_t  in_use;
    uint8_t  from_load;
    uint8_t  has_passcode;
    uint8_t  locked;
    uint8_t  unlocked_since_boot;
    uint8_t  bio_unlocked;
    uint32_t generation;
    uint8_t  uuid[16];
    uint8_t  salt[16];
    uint32_t iterations;
    uint8_t  verifier[32];
    uint32_t failed_attempts;
    uint32_t max_unlock_attempts;
    uint32_t grace_period;
    uint32_t backoff_delay;
    uint64_t backoff_until_sec;
} NuwaAksBag;

typedef struct {
    uint8_t    sys_loaded;
    uint8_t    notify_state_set;
    uint32_t   last_event;
    uint32_t   event_count;
    NuwaAksBag bags[NUWA_AKS_MAX_BAGS]; /* 0 = system bag */
} NuwaAksState;

typedef void (*NuwaAksRandFn)(void *ctx, uint8_t *buf, size_t len);

static inline void nuwa_pc_zero(void *ptr, size_t len) {
    volatile uint8_t *vp = (volatile uint8_t *)ptr;
    while (len--) *vp++ = 0u;
}

static inline int nuwa_pc_ct_eq(const uint8_t *a, const uint8_t *b, size_t len) {
    uint8_t diff = 0u;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0u;
}

static inline uint32_t nuwa_pc_rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void nuwa_pc_wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline uint32_t nuwa_pc_rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void nuwa_pc_wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static inline uint32_t nuwa_pc_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

typedef struct {
    uint32_t state[8];
    uint64_t bits;
    uint32_t buf_len;
    uint8_t  buf[64];
} NuwaSha256Ctx;

static inline void nuwa_sha256_transform(uint32_t s[8], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = nuwa_pc_rd32be(block + i * 4);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = nuwa_pc_rotr(w[i - 15], 7u) ^ nuwa_pc_rotr(w[i - 15], 18u) ^ (w[i - 15] >> 3);
        uint32_t s1 = nuwa_pc_rotr(w[i - 2], 17u) ^ nuwa_pc_rotr(w[i - 2], 19u) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = nuwa_pc_rotr(e, 6u) ^ nuwa_pc_rotr(e, 11u) ^ nuwa_pc_rotr(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = nuwa_pc_rotr(a, 2u) ^ nuwa_pc_rotr(a, 13u) ^ nuwa_pc_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
    s[4] += e; s[5] += f; s[6] += g; s[7] += h;
}

static inline void nuwa_sha256_init(NuwaSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bits = 0u;
    ctx->buf_len = 0u;
}

static inline void nuwa_sha256_update(NuwaSha256Ctx *ctx, const uint8_t *data, size_t len) {
    ctx->bits += (uint64_t)len * 8u;
    while (len > 0u) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += (uint32_t)take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            nuwa_sha256_transform(ctx->state, ctx->buf);
            ctx->buf_len = 0u;
        }
    }
}

static inline void nuwa_sha256_final(NuwaSha256Ctx *ctx, uint8_t out[32]) {
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        while (ctx->buf_len < 64u) ctx->buf[ctx->buf_len++] = 0u;
        nuwa_sha256_transform(ctx->state, ctx->buf);
        ctx->buf_len = 0u;
    }
    while (ctx->buf_len < 56u) ctx->buf[ctx->buf_len++] = 0u;
    nuwa_pc_wr32be(ctx->buf + 56u, (uint32_t)(ctx->bits >> 32));
    nuwa_pc_wr32be(ctx->buf + 60u, (uint32_t)(ctx->bits & 0xffffffffu));
    nuwa_sha256_transform(ctx->state, ctx->buf);
    for (int i = 0; i < 8; ++i) nuwa_pc_wr32be(out + i * 4, ctx->state[i]);
    nuwa_pc_zero(ctx, sizeof(*ctx));
}

static inline void nuwa_hmac_sha256(const uint8_t *key, size_t key_len,
                                    const uint8_t *msg, size_t msg_len,
                                    uint8_t out[32]) {
    uint8_t kpad[64];
    uint8_t ipad[64];
    uint8_t opad[64];
    uint8_t inner[32];
    NuwaSha256Ctx ctx;

    memset(kpad, 0, sizeof(kpad));
    if (key_len > 64u) {
        nuwa_sha256_init(&ctx);
        nuwa_sha256_update(&ctx, key, key_len);
        nuwa_sha256_final(&ctx, kpad);
    } else if (key_len > 0u) {
        memcpy(kpad, key, key_len);
    }
    for (size_t i = 0; i < 64u; ++i) {
        ipad[i] = (uint8_t)(kpad[i] ^ 0x36u);
        opad[i] = (uint8_t)(kpad[i] ^ 0x5cu);
    }
    nuwa_sha256_init(&ctx);
    nuwa_sha256_update(&ctx, ipad, 64u);
    if (msg_len > 0u) nuwa_sha256_update(&ctx, msg, msg_len);
    nuwa_sha256_final(&ctx, inner);

    nuwa_sha256_init(&ctx);
    nuwa_sha256_update(&ctx, opad, 64u);
    nuwa_sha256_update(&ctx, inner, 32u);
    nuwa_sha256_final(&ctx, out);

    nuwa_pc_zero(kpad, sizeof(kpad));
    nuwa_pc_zero(ipad, sizeof(ipad));
    nuwa_pc_zero(opad, sizeof(opad));
    nuwa_pc_zero(inner, sizeof(inner));
}

static inline void nuwa_pbkdf2_sha256(const uint8_t *pw, size_t pw_len,
                                      const uint8_t salt[16], uint32_t iters,
                                      uint8_t out[32]) {
    uint8_t msg[20];
    uint8_t u[32];
    uint8_t t[32];
    memcpy(msg, salt, 16u);
    nuwa_pc_wr32be(msg + 16u, 1u);
    nuwa_hmac_sha256(pw, pw_len, msg, sizeof(msg), u);
    memcpy(t, u, 32u);
    for (uint32_t i = 1u; i < iters; ++i) {
        uint8_t next[32];
        nuwa_hmac_sha256(pw, pw_len, u, 32u, next);
        memcpy(u, next, 32u);
        for (size_t j = 0; j < 32u; ++j) t[j] ^= u[j];
    }
    memcpy(out, t, 32u);
    nuwa_pc_zero(u, sizeof(u));
    nuwa_pc_zero(t, sizeof(t));
}

static inline void nuwa_aks_init(NuwaAksState *st) {
    memset(st, 0, sizeof(*st));
}

static inline void nuwa_aks_emit_event(NuwaAksState *st, uint32_t event_id) {
    st->last_event = event_id;
    st->event_count++;
}

static inline uint32_t nuwa_aks_get_lock_state(const NuwaAksState *st) {
    if (!st->sys_loaded || !st->bags[0].in_use) {
        return NUWA_AKS_STATE_NO_PIN | NUWA_AKS_STATE_BEEN_UNLOCKED;
    }
    const NuwaAksBag *b = &st->bags[0];
    uint32_t mask = 0u;
    if (!b->has_passcode) {
        mask |= NUWA_AKS_STATE_NO_PIN | NUWA_AKS_STATE_BEEN_UNLOCKED;
    } else if (b->locked) {
        mask |= NUWA_AKS_STATE_LOCKED;
    }
    if (b->unlocked_since_boot) mask |= NUWA_AKS_STATE_BEEN_UNLOCKED;
    if (b->bio_unlocked) mask |= NUWA_AKS_STATE_MESA_TOKEN;
    return mask;
}

static inline uint32_t nuwa_aks_get_sls(const NuwaAksState *st) {
    if (!st->sys_loaded || !st->bags[0].in_use || !st->bags[0].has_passcode) {
        return NUWA_AKS_SLS_DISABLED;
    }
    if (st->bags[0].locked) return NUWA_AKS_SLS_LOCKED;
    if (st->bags[0].bio_unlocked) return NUWA_AKS_SLS_BIO_UNLOCKED;
    return NUWA_AKS_SLS_UNLOCKED;
}

static inline int32_t nuwa_aks_set_passcode(NuwaAksState *st, const uint8_t *pw, size_t pw_len,
                                            NuwaAksRandFn rand_fn, void *rand_ctx) {
    if (!st || pw_len > NUWA_AKS_MAX_SECRET_LEN) return NUWA_AKS_RET_BAD_ARG;
    NuwaAksBag *b = &st->bags[0];
    b->in_use = 1u;
    st->sys_loaded = 1u;
    b->generation++;
    b->failed_attempts = 0u;
    b->backoff_until_sec = 0u;
    b->bio_unlocked = 0u;
    if (pw_len == 0u || !pw) {
        b->has_passcode = 0u;
        b->locked = 0u;
        b->unlocked_since_boot = 1u;
        memset(b->salt, 0, sizeof(b->salt));
        memset(b->verifier, 0, sizeof(b->verifier));
        b->iterations = 0u;
        nuwa_aks_emit_event(st, NUWA_AKS_EVENT_LOCK_STATE);
        return NUWA_AKS_RET_OK;
    }
    if (rand_fn) {
        rand_fn(rand_ctx, b->salt, sizeof(b->salt));
    } else {
        for (size_t i = 0; i < sizeof(b->salt); ++i) b->salt[i] = (uint8_t)(0x5au ^ (uint8_t)i);
    }
    b->iterations = NUWA_AKS_PBKDF2_ITERS;
    nuwa_pbkdf2_sha256(pw, pw_len, b->salt, b->iterations, b->verifier);
    b->has_passcode = 1u;
    b->locked = 0u;
    b->unlocked_since_boot = 1u;
    nuwa_aks_emit_event(st, NUWA_AKS_EVENT_LOCK_STATE);
    return NUWA_AKS_RET_OK;
}

static inline int32_t nuwa_aks_lock_device(NuwaAksState *st) {
    if (!st || !st->sys_loaded || !st->bags[0].in_use || !st->bags[0].has_passcode) {
        return NUWA_AKS_RET_OK;
    }
    st->bags[0].locked = 1u;
    st->bags[0].bio_unlocked = 0u;
    nuwa_aks_emit_event(st, NUWA_AKS_EVENT_LOCK_STATE);
    return NUWA_AKS_RET_OK;
}

static inline int32_t nuwa_aks_unlock_device(NuwaAksState *st, const uint8_t *pw, size_t pw_len,
                                               uint64_t now_sec) {
    if (!st || !st->sys_loaded || !st->bags[0].in_use || !st->bags[0].has_passcode) {
        return NUWA_AKS_RET_OK;
    }
    NuwaAksBag *b = &st->bags[0];
    if (now_sec < b->backoff_until_sec) {
        return NUWA_AKS_RET_BUSY;
    }
    if (!pw || pw_len == 0u || pw_len > NUWA_AKS_MAX_SECRET_LEN) {
        return NUWA_AKS_RET_BAD_PASSWORD;
    }
    uint8_t calc[32];
    nuwa_pbkdf2_sha256(pw, pw_len, b->salt, b->iterations ? b->iterations : NUWA_AKS_PBKDF2_ITERS, calc);
    int ok = nuwa_pc_ct_eq(calc, b->verifier, 32u);
    nuwa_pc_zero(calc, sizeof(calc));
    if (!ok) {
        b->failed_attempts++;
        /* Enforce Wave 4 safety invariant: backoff capped at 900s, NEVER wipe. */
        uint32_t delay = nuwa_passcode_backoff_sec(b->failed_attempts);
        b->backoff_delay = delay;
        b->backoff_until_sec = (delay > 0u) ? (now_sec + (uint64_t)delay) : 0u;
        return NUWA_AKS_RET_BAD_PASSWORD;
    }
    uint8_t first_unlock = !b->unlocked_since_boot;
    b->failed_attempts = 0u;
    b->backoff_delay = 0u;
    b->backoff_until_sec = 0u;
    b->locked = 0u;
    b->bio_unlocked = 0u;
    b->unlocked_since_boot = 1u;
    nuwa_aks_emit_event(st, first_unlock ? NUWA_AKS_EVENT_FIRST_UNLOCK : NUWA_AKS_EVENT_LOCK_STATE);
    return NUWA_AKS_RET_OK;
}

static inline int32_t nuwa_aks_bio_unlock(NuwaAksState *st) {
    if (!st || !st->sys_loaded || !st->bags[0].in_use || !st->bags[0].has_passcode) {
        return NUWA_AKS_RET_NO_PERM;
    }
    NuwaAksBag *b = &st->bags[0];
    /* Require first passcode unlock after boot before allowing 2D face unlock. */
    if (!b->unlocked_since_boot) return NUWA_AKS_RET_NO_PERM;
    b->failed_attempts = 0u;
    b->backoff_delay = 0u;
    b->backoff_until_sec = 0u;
    b->locked = 0u;
    b->bio_unlocked = 1u;
    nuwa_aks_emit_event(st, NUWA_AKS_EVENT_LOCK_STATE);
    return NUWA_AKS_RET_OK;
}

static inline int32_t nuwa_aks_save_bag(const NuwaAksBag *b, uint8_t *out, size_t cap, size_t *out_len) {
    if (!b || !out || !out_len || cap < NUWA_AKS_BAG_BLOB_SIZE) return NUWA_AKS_RET_BAD_ARG;
    memset(out, 0, NUWA_AKS_BAG_BLOB_SIZE);
    nuwa_pc_wr32le(out + 0u, NUWA_AKS_BAG_MAGIC);
    nuwa_pc_wr32le(out + 4u, NUWA_AKS_BAG_VERSION);
    nuwa_pc_wr32le(out + 8u, b->generation);
    out[12] = b->has_passcode ? 1u : 0u;
    nuwa_pc_wr32le(out + 16u, b->iterations);
    memcpy(out + 20u, b->uuid, 16u);
    memcpy(out + 36u, b->salt, 16u);
    memcpy(out + 52u, b->verifier, 32u);
    nuwa_pc_wr32le(out + 84u, b->failed_attempts);
    nuwa_pc_wr32le(out + 88u, b->max_unlock_attempts);
    nuwa_pc_wr32le(out + 92u, b->grace_period);
    nuwa_pc_wr32le(out + 96u, b->backoff_delay);
    uint8_t digest[32];
    NuwaSha256Ctx ctx;
    nuwa_sha256_init(&ctx);
    nuwa_sha256_update(&ctx, out, 104u);
    nuwa_sha256_final(&ctx, digest);
    memcpy(out + 104u, digest, 32u);
    *out_len = NUWA_AKS_BAG_BLOB_SIZE;
    return NUWA_AKS_RET_OK;
}

static inline int32_t nuwa_aks_load_bag(NuwaAksBag *b, const uint8_t *blob, size_t len) {
    if (!b || !blob || len < NUWA_AKS_BAG_BLOB_SIZE) return NUWA_AKS_RET_BAD_ARG;
    if (nuwa_pc_rd32le(blob + 0u) != NUWA_AKS_BAG_MAGIC ||
        nuwa_pc_rd32le(blob + 4u) != NUWA_AKS_BAG_VERSION) {
        return NUWA_AKS_RET_BAD_ARG;
    }
    uint8_t digest[32];
    NuwaSha256Ctx ctx;
    nuwa_sha256_init(&ctx);
    nuwa_sha256_update(&ctx, blob, 104u);
    nuwa_sha256_final(&ctx, digest);
    if (!nuwa_pc_ct_eq(digest, blob + 104u, 32u)) return NUWA_AKS_RET_BAD_ARG;

    memset(b, 0, sizeof(*b));
    b->in_use = 1u;
    b->from_load = 1u;
    b->generation = nuwa_pc_rd32le(blob + 8u);
    b->has_passcode = blob[12] ? 1u : 0u;
    b->iterations = nuwa_pc_rd32le(blob + 16u);
    memcpy(b->uuid, blob + 20u, 16u);
    memcpy(b->salt, blob + 36u, 16u);
    memcpy(b->verifier, blob + 52u, 32u);
    b->failed_attempts = nuwa_pc_rd32le(blob + 84u);
    b->max_unlock_attempts = nuwa_pc_rd32le(blob + 88u);
    b->grace_period = nuwa_pc_rd32le(blob + 92u);
    b->backoff_delay = nuwa_pc_rd32le(blob + 96u);
    b->locked = b->has_passcode ? 1u : 0u;
    b->unlocked_since_boot = b->has_passcode ? 0u : 1u;
    return NUWA_AKS_RET_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PASSCODE_CORE_H */
