/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaAcmCore.h — Pure C11 'DRCS' v2 ACMLib protocol core for nuwa (#21).
 *
 * Implements the AppleCredentialManager selector-0 wire contract verified
 * against LocalAuthenticationCore (s33-passcode-ratchet.md):
 *   - Context create/v2/flags/ext/delete (cmd 1/2/18/19/36/37/52)
 *   - Passphrase credentials add/replace/contains/remove (cmd 4/5/9/13/15)
 *   - Context data set/get (cmd 40/41, including type=7 new passcode)
 *   - Environment / DTO KV store get/set (cmd 25/44; unset var=0x2b -> -7)
 *   - VerifyPolicy (cmd 3) and SEPControl ratchet {1,2,0} 331B response (cmd 51)
 *   - Ping (cmd 29/47) and GetInfo (cmd 46)
 */
#ifndef NUWA_ACM_CORE_H
#define NUWA_ACM_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NUWA_ACM_OK             = 0,
    NUWA_ACM_INVALID_PARAM  = -3,
    NUWA_ACM_NO_MEM         = -4,
    NUWA_ACM_COMM_ERROR     = -5,
    NUWA_ACM_NOT_FOUND      = -7,
    NUWA_ACM_ACCESS_DENIED  = -14,
};

#define NUWA_ACM_MAGIC_DRCS         0x53435244u /* 'DRCS' */
#define NUWA_ACM_VERSION            2u
#define NUWA_ACM_HANDLE_SIZE        16u
#define NUWA_ACM_MAX_CONTEXTS       32u
#define NUWA_ACM_MAX_CREDS          4u
#define NUWA_ACM_MAX_PW_LEN         128u
#define NUWA_ACM_MAX_DATA_SLOTS     16u
#define NUWA_ACM_MAX_DATA_BYTES     512u
#define NUWA_ACM_MAX_ENV_VARS       16u
#define NUWA_ACM_MAX_ENV_BYTES      256u
#define NUWA_ACM_DATA_PASSPHRASE    7u
#define NUWA_ACM_DATA_ENCODING_SEED 13u
#define NUWA_ACM_ENCODING_SEED_SIZE 32u
#define NUWA_ACM_ENV_DTO_KEY7       0x2bu
#define NUWA_ACM_RATCHET_RESP_SIZE  0x014Bu /* 331 bytes */

enum {
    NUWA_ACM_CMD_CREATE         = 1u,
    NUWA_ACM_CMD_DELETE         = 2u,
    NUWA_ACM_CMD_VERIFY_POLICY  = 3u,
    NUWA_ACM_CMD_CONTAINS_CRED  = 4u,
    NUWA_ACM_CMD_ADD_CRED       = 5u,
    NUWA_ACM_CMD_REMOVE_CREDS   = 9u,
    NUWA_ACM_CMD_CONTAINS_PW    = 13u,
    NUWA_ACM_CMD_REPLACE_PW     = 15u,
    NUWA_ACM_CMD_CREATE_EXT     = 18u,
    NUWA_ACM_CMD_GET_EXT        = 19u,
    NUWA_ACM_CMD_GET_ENV        = 25u,
    NUWA_ACM_CMD_KERNEL_CTRL    = 26u,
    NUWA_ACM_CMD_PING29         = 29u,
    NUWA_ACM_CMD_CREATE_V2      = 36u,
    NUWA_ACM_CMD_CREATE_EXT_V2  = 37u,
    NUWA_ACM_CMD_SET_DATA       = 40u,
    NUWA_ACM_CMD_GET_DATA       = 41u,
    NUWA_ACM_CMD_SET_ENV        = 44u,
    NUWA_ACM_CMD_GET_INFO       = 46u,
    NUWA_ACM_CMD_PING47         = 47u,
    NUWA_ACM_CMD_SEP_CTRL       = 51u,
    NUWA_ACM_CMD_CREATE_FLAGS   = 52u,
};

typedef struct {
    uint8_t  in_use;
    uint32_t type;
    uint32_t purpose;
    uint32_t scope;
    uint32_t len;
    uint8_t  data[NUWA_ACM_MAX_PW_LEN];
} NuwaAcmCred;

typedef struct {
    uint8_t     in_use;
    uint8_t     handle[NUWA_ACM_HANDLE_SIZE];
    uint32_t    cs_id;
    uint8_t     flags;
    uint8_t     encoding_seed[NUWA_ACM_ENCODING_SEED_SIZE];
    NuwaAcmCred creds[NUWA_ACM_MAX_CREDS];
} NuwaAcmCtx;

typedef struct {
    uint8_t  in_use;
    uint32_t cs_id;
    uint32_t type;
    uint32_t len;
    uint8_t  data[NUWA_ACM_MAX_DATA_BYTES];
} NuwaAcmDataSlot;

typedef struct {
    uint8_t  in_use;
    uint32_t var_id;
    uint32_t len;
    uint8_t  data[NUWA_ACM_MAX_ENV_BYTES];
} NuwaAcmEnvSlot;

typedef struct {
    uint32_t        next_cs_id;
    uint8_t         has_stash;
    uint8_t         stash_secret[32];
    NuwaAcmCtx      ctxs[NUWA_ACM_MAX_CONTEXTS];
    NuwaAcmDataSlot data[NUWA_ACM_MAX_DATA_SLOTS];
    NuwaAcmEnvSlot  env[NUWA_ACM_MAX_ENV_VARS];
} NuwaAcmState;

typedef struct {
    int  (*has_passcode)(void *ctx);
    int  (*verify_passcode)(void *ctx, const uint8_t *pw, size_t len);
    void (*fill_random)(void *ctx, uint8_t *buf, size_t len);
} NuwaAcmCallbacks;

static inline uint32_t nuwa_acm_rd32(const uint8_t *p) {
    uint32_t v = 0u;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline void nuwa_acm_wr32(uint8_t *p, uint32_t v) {
    memcpy(p, &v, sizeof(v));
}

static inline void nuwa_acm_wr64(uint8_t *p, uint64_t v) {
    memcpy(p, &v, sizeof(v));
}

static inline void nuwa_acm_init(NuwaAcmState *st) {
    memset(st, 0, sizeof(*st));
    st->next_cs_id = 1u;
}

static inline NuwaAcmCtx *nuwa_acm_find_ctx(NuwaAcmState *st, const uint8_t h[NUWA_ACM_HANDLE_SIZE]) {
    uint8_t nz = 0u;
    for (size_t i = 0; i < NUWA_ACM_HANDLE_SIZE; ++i) nz |= h[i];
    if (!nz) return NULL;
    for (size_t i = 0; i < NUWA_ACM_MAX_CONTEXTS; ++i) {
        if (st->ctxs[i].in_use && memcmp(st->ctxs[i].handle, h, NUWA_ACM_HANDLE_SIZE) == 0) {
            return &st->ctxs[i];
        }
    }
    return NULL;
}

static inline int nuwa_acm_lookup_passphrase_in_state(const NuwaAcmState *st,
                                                      const uint8_t handle16[NUWA_ACM_HANDLE_SIZE],
                                                      int prefer_new_data,
                                                      uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!st || !handle16 || !out || out_cap == 0u || !out_len) return 0;
    uint8_t nz = 0u;
    for (size_t i = 0; i < NUWA_ACM_HANDLE_SIZE; ++i) nz |= handle16[i];
    if (!nz) return 0;
    const NuwaAcmCtx *c = NULL;
    for (size_t i = 0; i < NUWA_ACM_MAX_CONTEXTS; ++i) {
        if (st->ctxs[i].in_use && memcmp(st->ctxs[i].handle, handle16, NUWA_ACM_HANDLE_SIZE) == 0) {
            c = &st->ctxs[i];
            break;
        }
    }
    if (!c) return 0;

    for (int pass = 0; pass < 2; ++pass) {
        const int search_data = prefer_new_data ? (pass == 0) : (pass == 1);
        if (search_data) {
            for (size_t i = 0; i < NUWA_ACM_MAX_DATA_SLOTS; ++i) {
                const NuwaAcmDataSlot *s = &st->data[i];
                if (s->in_use && s->cs_id == c->cs_id &&
                    s->type == NUWA_ACM_DATA_PASSPHRASE &&
                    s->len > 0u && s->len <= out_cap) {
                    memcpy(out, s->data, s->len);
                    *out_len = s->len;
                    return 1;
                }
            }
        } else {
            for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
                const NuwaAcmCred *cr = &c->creds[i];
                if (cr->in_use && cr->type == 2u &&
                    cr->len > 0u && cr->len <= out_cap) {
                    memcpy(out, cr->data, cr->len);
                    *out_len = cr->len;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static inline int32_t nuwa_acm_dispatch(NuwaAcmState *st,
                                        const NuwaAcmCallbacks *cb, void *cb_ctx,
                                        const uint8_t *in, size_t in_len,
                                        uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!st || !in || in_len < 8u || !out_len) return NUWA_ACM_INVALID_PARAM;
    if (nuwa_acm_rd32(in) != NUWA_ACM_MAGIC_DRCS ||
        (in[7] != 0u && in[7] != NUWA_ACM_VERSION)) {
        return NUWA_ACM_INVALID_PARAM;
    }
    const uint8_t cmd = in[4];
    const uint8_t *p = in + 8u;
    const size_t plen = in_len - 8u;

    switch (cmd) {
    case NUWA_ACM_CMD_PING29:
    case NUWA_ACM_CMD_PING47:
        return NUWA_ACM_OK;

    case NUWA_ACM_CMD_CREATE:
    case NUWA_ACM_CMD_CREATE_V2:
    case NUWA_ACM_CMD_CREATE_FLAGS: {
        const size_t need = (cmd == NUWA_ACM_CMD_CREATE) ? 17u : 21u;
        if (!out || out_cap < need) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = NULL;
        for (size_t i = 0; i < NUWA_ACM_MAX_CONTEXTS; ++i) {
            if (!st->ctxs[i].in_use) { c = &st->ctxs[i]; break; }
        }
        if (!c) return NUWA_ACM_NO_MEM;
        memset(c, 0, sizeof(*c));
        c->in_use = 1u;
        c->cs_id = st->next_cs_id++;
        if (cb && cb->fill_random) {
            cb->fill_random(cb_ctx, c->handle, NUWA_ACM_HANDLE_SIZE);
            cb->fill_random(cb_ctx, c->encoding_seed, NUWA_ACM_ENCODING_SEED_SIZE);
        } else {
            nuwa_acm_wr32(c->handle, c->cs_id);
            nuwa_acm_wr32(c->handle + 4u, 0x4e555741u);
            for (size_t i = 0; i < NUWA_ACM_ENCODING_SEED_SIZE; ++i) {
                c->encoding_seed[i] = (uint8_t)(0x5au ^ (uint8_t)(c->cs_id + (uint32_t)i * 13u));
            }
        }
        c->handle[0] |= 1u; /* ensure non-zero handle */
        memcpy(out, c->handle, NUWA_ACM_HANDLE_SIZE);
        out[16] = c->flags;
        if (need == 21u) nuwa_acm_wr32(out + 17u, c->cs_id);
        *out_len = need;
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_DELETE: {
        if (plen < NUWA_ACM_HANDLE_SIZE) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (c) {
            for (size_t i = 0; i < NUWA_ACM_MAX_DATA_SLOTS; ++i) {
                if (st->data[i].in_use && st->data[i].cs_id == c->cs_id) {
                    memset(&st->data[i], 0, sizeof(st->data[i]));
                }
            }
            memset(c, 0, sizeof(*c));
        }
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_CREATE_EXT:
    case NUWA_ACM_CMD_CREATE_EXT_V2: {
        const size_t need = (cmd == NUWA_ACM_CMD_CREATE_EXT) ? 5u : 9u;
        if (plen < NUWA_ACM_HANDLE_SIZE || !out || out_cap < need) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        nuwa_acm_wr32(out, c ? 1u : 0u);
        out[4] = c ? c->flags : 0u;
        if (need == 9u) nuwa_acm_wr32(out + 5u, c ? c->cs_id : 0u);
        *out_len = need;
        return c ? NUWA_ACM_OK : NUWA_ACM_NOT_FOUND;
    }

    case NUWA_ACM_CMD_GET_EXT:
        return (plen >= NUWA_ACM_HANDLE_SIZE && nuwa_acm_find_ctx(st, p)) ? NUWA_ACM_OK : NUWA_ACM_NOT_FOUND;

    case NUWA_ACM_CMD_ADD_CRED:
    case NUWA_ACM_CMD_REPLACE_PW: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 32u + 4u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        const uint8_t *cr = p + NUWA_ACM_HANDLE_SIZE;
        const uint32_t ctype = nuwa_acm_rd32(cr);
        const uint32_t dsize = nuwa_acm_rd32(cr + 28u);
        if (NUWA_ACM_HANDLE_SIZE + 32u + (size_t)dsize + 4u > plen) return NUWA_ACM_INVALID_PARAM;
        const uint32_t scope = nuwa_acm_rd32(cr + 32u + dsize);
        if (cmd == NUWA_ACM_CMD_REPLACE_PW) {
            for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
                if (c->creds[i].in_use && c->creds[i].type == 2u) memset(&c->creds[i], 0, sizeof(c->creds[i]));
            }
        }
        NuwaAcmCred *slot = NULL;
        for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
            if (!c->creds[i].in_use) { slot = &c->creds[i]; break; }
        }
        if (!slot) return NUWA_ACM_NO_MEM;
        slot->in_use = 1u;
        slot->type = ctype;
        slot->scope = scope;
        if (ctype == 2u && dsize >= 8u) {
            slot->purpose = nuwa_acm_rd32(cr + 32u);
            const uint32_t pwlen = nuwa_acm_rd32(cr + 36u);
            if (pwlen > NUWA_ACM_MAX_PW_LEN || 8u + (size_t)pwlen > dsize) return NUWA_ACM_INVALID_PARAM;
            slot->len = pwlen;
            if (pwlen) memcpy(slot->data, cr + 40u, pwlen);
        }
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_CONTAINS_CRED:
    case NUWA_ACM_CMD_CONTAINS_PW: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 8u || !out || out_cap < 4u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        const uint32_t target = nuwa_acm_rd32(p + NUWA_ACM_HANDLE_SIZE);
        uint32_t found = 0u;
        for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
            if (!c->creds[i].in_use) continue;
            if ((cmd == NUWA_ACM_CMD_CONTAINS_CRED && c->creds[i].type == target) ||
                (cmd == NUWA_ACM_CMD_CONTAINS_PW && c->creds[i].type == 2u && c->creds[i].purpose == target)) {
                found = 1u;
                break;
            }
        }
        nuwa_acm_wr32(out, found);
        *out_len = 4u;
        return found ? NUWA_ACM_OK : NUWA_ACM_NOT_FOUND;
    }

    case NUWA_ACM_CMD_REMOVE_CREDS: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 8u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        const uint32_t target = nuwa_acm_rd32(p + NUWA_ACM_HANDLE_SIZE);
        for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
            if (c->creds[i].in_use && c->creds[i].type == target) memset(&c->creds[i], 0, sizeof(c->creds[i]));
        }
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_SET_DATA: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 8u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        const uint32_t dtype = nuwa_acm_rd32(p + 16u);
        const uint32_t dlen = nuwa_acm_rd32(p + 20u);
        if (dtype == NUWA_ACM_DATA_ENCODING_SEED) return NUWA_ACM_ACCESS_DENIED;
        if (dlen > NUWA_ACM_MAX_DATA_BYTES || 24u + (size_t)dlen > plen) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmDataSlot *s = NULL;
        for (size_t i = 0; i < NUWA_ACM_MAX_DATA_SLOTS; ++i) {
            if (st->data[i].in_use && st->data[i].cs_id == c->cs_id && st->data[i].type == dtype) {
                s = &st->data[i];
                break;
            }
            if (!st->data[i].in_use && !s) s = &st->data[i];
        }
        if (!s) return NUWA_ACM_NO_MEM;
        s->in_use = 1u;
        s->cs_id = c->cs_id;
        s->type = dtype;
        s->len = dlen;
        if (dlen) memcpy(s->data, p + 24u, dlen);
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_GET_DATA: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 5u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        const uint32_t dtype = nuwa_acm_rd32(p + 16u);
        if (dtype == NUWA_ACM_DATA_ENCODING_SEED) {
            if (!out || out_cap < NUWA_ACM_ENCODING_SEED_SIZE) return NUWA_ACM_INVALID_PARAM;
            memcpy(out, c->encoding_seed, NUWA_ACM_ENCODING_SEED_SIZE);
            *out_len = NUWA_ACM_ENCODING_SEED_SIZE;
            return NUWA_ACM_OK;
        }
        for (size_t i = 0; i < NUWA_ACM_MAX_DATA_SLOTS; ++i) {
            if (st->data[i].in_use && st->data[i].cs_id == c->cs_id && st->data[i].type == dtype) {
                if (!out || out_cap < st->data[i].len) return NUWA_ACM_INVALID_PARAM;
                memcpy(out, st->data[i].data, st->data[i].len);
                *out_len = st->data[i].len;
                return NUWA_ACM_OK;
            }
        }
        return NUWA_ACM_NOT_FOUND;
    }

    case NUWA_ACM_CMD_GET_ENV: {
        if (plen < 4u) return NUWA_ACM_INVALID_PARAM;
        const uint32_t var_id = nuwa_acm_rd32(p);
        for (size_t i = 0; i < NUWA_ACM_MAX_ENV_VARS; ++i) {
            if (st->env[i].in_use && st->env[i].var_id == var_id) {
                if (!out || out_cap < st->env[i].len) return NUWA_ACM_INVALID_PARAM;
                memcpy(out, st->env[i].data, st->env[i].len);
                *out_len = st->env[i].len;
                return NUWA_ACM_OK;
            }
        }
        /* Unset var (incl. DTO key 7 -> 0x2b) returns -7 cleanly (DTO disabled). */
        return NUWA_ACM_NOT_FOUND;
    }

    case NUWA_ACM_CMD_SET_ENV: {
        if (plen < 44u) return NUWA_ACM_INVALID_PARAM;
        const uint32_t var_id = nuwa_acm_rd32(p);
        const uint32_t dlen = nuwa_acm_rd32(p + 8u);
        if (dlen > NUWA_ACM_MAX_ENV_BYTES || 44u + (size_t)dlen > plen) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmEnvSlot *s = NULL;
        for (size_t i = 0; i < NUWA_ACM_MAX_ENV_VARS; ++i) {
            if (st->env[i].in_use && st->env[i].var_id == var_id) { s = &st->env[i]; break; }
            if (!st->env[i].in_use && !s) s = &st->env[i];
        }
        if (!s) return NUWA_ACM_NO_MEM;
        s->in_use = 1u;
        s->var_id = var_id;
        s->len = dlen;
        if (dlen) memcpy(s->data, p + 44u, dlen);
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_GET_INFO: {
        if (plen < 24u || !out || out_cap < 12u) return NUWA_ACM_INVALID_PARAM;
        nuwa_acm_wr32(out, 0u);
        nuwa_acm_wr64(out + 4u, 0u);
        *out_len = 12u;
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_VERIFY_POLICY: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 2u || !out || out_cap < 20u) return NUWA_ACM_INVALID_PARAM;
        NuwaAcmCtx *c = nuwa_acm_find_ctx(st, p);
        if (!c) return NUWA_ACM_NOT_FOUND;
        int has_pw = (cb && cb->has_passcode) ? cb->has_passcode(cb_ctx) : 0;
        int ok = !has_pw;
        if (has_pw) {
            for (size_t i = 0; i < NUWA_ACM_MAX_CREDS; ++i) {
                if (c->creds[i].in_use && c->creds[i].type == 2u && cb && cb->verify_passcode) {
                    if (cb->verify_passcode(cb_ctx, c->creds[i].data, c->creds[i].len)) { ok = 1; break; }
                }
            }
        }
        nuwa_acm_wr32(out, ok ? 1u : 0u);
        /* Requirement header: type=1 (PasscodeValidated), state=2/1, prio=0, payload_len=4 */
        nuwa_acm_wr32(out + 4u, 1u);
        nuwa_acm_wr32(out + 8u, ok ? 2u : 1u);
        nuwa_acm_wr32(out + 12u, 0u);
        nuwa_acm_wr32(out + 16u, 0u);
        *out_len = 20u;
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_SEP_CTRL: {
        if (plen < NUWA_ACM_HANDLE_SIZE + 8u) return NUWA_ACM_INVALID_PARAM;
        size_t off = NUWA_ACM_HANDLE_SIZE;
        const uint32_t pcnt = nuwa_acm_rd32(p + off);
        off += 4u;
        for (uint32_t i = 0; i < pcnt; ++i) {
            if (off + 8u > plen) return NUWA_ACM_INVALID_PARAM;
            const uint32_t ps = nuwa_acm_rd32(p + off + 4u);
            off += 8u;
            if (ps > plen - off) return NUWA_ACM_INVALID_PARAM;
            off += ps;
        }
        if (off + 4u > plen) return NUWA_ACM_INVALID_PARAM;
        const uint32_t dlen = nuwa_acm_rd32(p + off);
        off += 4u;
        if (dlen > plen - off || dlen < 12u) return NUWA_ACM_INVALID_PARAM;
        const uint8_t *cmdp = p + off;
        const uint32_t rc_cmd = nuwa_acm_rd32(cmdp);
        const uint32_t rc_sub = nuwa_acm_rd32(cmdp + 4u);
        if (rc_cmd == 1u && rc_sub == 2u) {
            /* Ratchet status query: 331-byte response (56B config + [0x100..0x14B) status). */
            if (!out || out_cap < 4u + NUWA_ACM_RATCHET_RESP_SIZE) return NUWA_ACM_INVALID_PARAM;
            nuwa_acm_wr32(out, NUWA_ACM_RATCHET_RESP_SIZE);
            memset(out + 4u, 0, NUWA_ACM_RATCHET_RESP_SIZE);
            out[4u + 0x100u + 0x4au] = 3u; /* LACDTOGracePeriodState.nullInstance */
            *out_len = 4u + NUWA_ACM_RATCHET_RESP_SIZE;
            return NUWA_ACM_OK;
        }
        if (rc_cmd == 4u && rc_sub == 0u && dlen >= 44u) {
            st->has_stash = 1u;
            memcpy(st->stash_secret, cmdp + 12u, 32u);
        }
        if (out && out_cap >= 4u) {
            nuwa_acm_wr32(out, 0u);
            *out_len = 4u;
        }
        return NUWA_ACM_OK;
    }

    case NUWA_ACM_CMD_KERNEL_CTRL:
        return NUWA_ACM_OK;

    default:
        return NUWA_ACM_NOT_FOUND;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_ACM_CORE_H */
