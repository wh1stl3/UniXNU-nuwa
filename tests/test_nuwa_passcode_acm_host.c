/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan+-Werror test for Wave 4 (#21) NuwaAcmCore + NuwaPasscodeCore. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "passcode/NuwaAcmCore.h"
#include "passcode/NuwaPasscodeCore.h"

static void put_hdr(uint8_t *buf, uint8_t cmd) {
    nuwa_acm_wr32(buf, NUWA_ACM_MAGIC_DRCS);
    buf[4] = cmd;
    buf[5] = 0u;
    buf[6] = 0u;
    buf[7] = NUWA_ACM_VERSION;
}

static int cb_has_pw(void *ctx) {
    const NuwaAksState *st = (const NuwaAksState *)ctx;
    return st->sys_loaded && st->bags[0].in_use && st->bags[0].has_passcode;
}

static int cb_verify_pw(void *ctx, const uint8_t *pw, size_t len) {
    NuwaAksState *st = (NuwaAksState *)ctx;
    uint8_t calc[32];
    if (!cb_has_pw(ctx) || !pw || len == 0u) return 0;
    nuwa_pbkdf2_sha256(pw, len, st->bags[0].salt, st->bags[0].iterations, calc);
    int ok = nuwa_pc_ct_eq(calc, st->bags[0].verifier, 32u);
    nuwa_pc_zero(calc, sizeof(calc));
    return ok;
}

static void test_passcode_lifecycle(void) {
    NuwaAksState st;
    nuwa_aks_init(&st);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_DISABLED);
    assert((nuwa_aks_get_lock_state(&st) & NUWA_AKS_STATE_NO_PIN) != 0u);

    const uint8_t pw[] = "123456";
    const uint8_t bad[] = "000000";
    assert(nuwa_aks_set_passcode(&st, pw, 6u, NULL, NULL) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_UNLOCKED);

    /* Lock -> wrong rejected -> right unlocks */
    assert(nuwa_aks_lock_device(&st) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_LOCKED);
    assert(nuwa_aks_unlock_device(&st, bad, 6u, 100u) == NUWA_AKS_RET_BAD_PASSWORD);
    assert(st.bags[0].failed_attempts == 1u);
    assert(nuwa_aks_unlock_device(&st, pw, 6u, 101u) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_UNLOCKED);
    assert(st.bags[0].failed_attempts == 0u);

    /* Bio unlock sets sls=7 after first passcode unlock */
    assert(nuwa_aks_lock_device(&st) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_bio_unlock(&st) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_BIO_UNLOCKED);

    /* Backoff strictly capped at 900s, NEVER wipes */
    assert(nuwa_aks_lock_device(&st) == NUWA_AKS_RET_OK);
    for (int i = 0; i < 12; ++i) {
        (void)nuwa_aks_unlock_device(&st, bad, 6u, 10000u + (uint64_t)i * 1000u);
    }
    assert(st.bags[0].backoff_delay <= 900u);
    assert(nuwa_passcode_should_wipe(100u) == 0);
    assert(nuwa_aks_unlock_device(&st, pw, 6u, 10000u + 12000u + 901u) == NUWA_AKS_RET_OK);

    /* Save/load bag round-trip & integrity check */
    uint8_t blob[NUWA_AKS_BAG_BLOB_SIZE];
    size_t blen = 0u;
    assert(nuwa_aks_save_bag(&st.bags[0], blob, sizeof(blob), &blen) == NUWA_AKS_RET_OK);
    assert(blen == NUWA_AKS_BAG_BLOB_SIZE);

    NuwaAksState loaded;
    nuwa_aks_init(&loaded);
    assert(nuwa_aks_load_bag(&loaded.bags[0], blob, blen) == NUWA_AKS_RET_OK);
    loaded.sys_loaded = 1u;
    assert(nuwa_aks_get_sls(&loaded) == NUWA_AKS_SLS_LOCKED);
    /* Bio unlock refused before first passcode unlock after cold boot */
    assert(nuwa_aks_bio_unlock(&loaded) == NUWA_AKS_RET_NO_PERM);
    assert(nuwa_aks_unlock_device(&loaded, pw, 6u, 100u) == NUWA_AKS_RET_OK);
    assert(loaded.last_event == NUWA_AKS_EVENT_FIRST_UNLOCK);

    /* Tampered blob rejected */
    blob[50] ^= 0xffu;
    assert(nuwa_aks_load_bag(&loaded.bags[1], blob, blen) == NUWA_AKS_RET_BAD_ARG);

    /* Remove passcode restores no-pin state */
    assert(nuwa_aks_set_passcode(&st, NULL, 0u, NULL, NULL) == NUWA_AKS_RET_OK);
    assert(nuwa_aks_get_sls(&st) == NUWA_AKS_SLS_DISABLED);
}

static void test_acm_protocol(void) {
    NuwaAksState aks;
    nuwa_aks_init(&aks);
    NuwaAcmState acm;
    nuwa_acm_init(&acm);
    NuwaAcmCallbacks cb = { cb_has_pw, cb_verify_pw, NULL };

    uint8_t in[512], out[512];
    size_t olen = 0u;

    /* Bad magic rejected */
    memset(in, 0, 16u);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 16u, out, sizeof(out), &olen) == NUWA_ACM_INVALID_PARAM);

    /* Ping (version 2 and version 0 used by iOS 18.6.2 22G100 ACMLib) */
    put_hdr(in, NUWA_ACM_CMD_PING29);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 8u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    in[7] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 8u, out, sizeof(out), &olen) == NUWA_ACM_OK);

    /* CreateV2 */
    put_hdr(in, NUWA_ACM_CMD_CREATE_V2);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 8u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(olen == 21u);
    uint8_t handle[16];
    memcpy(handle, out, 16u);

    /* Unset DTO KVS key 7 (var 0x2b) returns -7 */
    put_hdr(in, NUWA_ACM_CMD_GET_ENV);
    nuwa_acm_wr32(in + 8u, NUWA_ACM_ENV_DTO_KEY7);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 12u, out, sizeof(out), &olen) == NUWA_ACM_NOT_FOUND);

    /* SetData type=7 (passcode) & GetData round-trip */
    put_hdr(in, NUWA_ACM_CMD_SET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_PASSPHRASE);
    nuwa_acm_wr32(in + 28u, 6u);
    memcpy(in + 32u, "123456", 6u);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 38u, out, sizeof(out), &olen) == NUWA_ACM_OK);

    put_hdr(in, NUWA_ACM_CMD_GET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_PASSPHRASE);
    in[28] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 29u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(olen == 6u && memcmp(out, "123456", 6u) == 0);

    /* SEPControl ratchet {1,2,0} returns 4 + 331 bytes with null grace state (3) */
    put_hdr(in, NUWA_ACM_CMD_SEP_CTRL);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, 0u);  /* param count */
    nuwa_acm_wr32(in + 28u, 12u); /* data len */
    nuwa_acm_wr32(in + 32u, 1u);  /* cmd */
    nuwa_acm_wr32(in + 36u, 2u);  /* sub */
    nuwa_acm_wr32(in + 40u, 0u);  /* flags */
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 44u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(olen == 4u + NUWA_ACM_RATCHET_RESP_SIZE);
    assert(nuwa_acm_rd32(out) == NUWA_ACM_RATCHET_RESP_SIZE);
    assert(out[4u + 0x100u + 0x4au] == 3u);

    /* VerifyPolicy with no passcode satisfied, with passcode checks credential */
    put_hdr(in, NUWA_ACM_CMD_VERIFY_POLICY);
    memcpy(in + 8u, handle, 16u);
    in[24] = 'D'; in[25] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 26u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(nuwa_acm_rd32(out) == 1u);

    assert(nuwa_aks_set_passcode(&aks, (const uint8_t *)"123456", 6u, NULL, NULL) == NUWA_AKS_RET_OK);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 26u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(nuwa_acm_rd32(out) == 0u);

    /* Add passphrase credential and verify satisfied */
    put_hdr(in, NUWA_ACM_CMD_ADD_CRED);
    memcpy(in + 8u, handle, 16u);
    memset(in + 24u, 0, 32u);
    nuwa_acm_wr32(in + 24u, 2u);  /* type=passphrase */
    nuwa_acm_wr32(in + 52u, 14u); /* dsize = 8 + 6 */
    nuwa_acm_wr32(in + 56u, 1u);  /* purpose */
    nuwa_acm_wr32(in + 60u, 6u);  /* pwlen */
    memcpy(in + 64u, "123456", 6u);
    nuwa_acm_wr32(in + 70u, 1u);  /* scope */
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 74u, out, sizeof(out), &olen) == NUWA_ACM_OK);

    put_hdr(in, NUWA_ACM_CMD_VERIFY_POLICY);
    memcpy(in + 8u, handle, 16u);
    in[24] = 'D'; in[25] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 26u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(nuwa_acm_rd32(out) == 1u);

    /* GET_DATA(type=13) returns 32-byte per-context encoding_seed; SET_DATA(type=13) is denied. */
    put_hdr(in, NUWA_ACM_CMD_GET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_ENCODING_SEED);
    in[28] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 29u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(olen == NUWA_ACM_ENCODING_SEED_SIZE);
    uint8_t seed_nz = 0u;
    for (size_t i = 0; i < NUWA_ACM_ENCODING_SEED_SIZE; ++i) seed_nz |= out[i];
    assert(seed_nz != 0u);

    put_hdr(in, NUWA_ACM_CMD_SET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_ENCODING_SEED);
    nuwa_acm_wr32(in + 28u, 4u);
    nuwa_acm_wr32(in + 32u, 0x12345678u);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 36u, out, sizeof(out), &olen) == NUWA_ACM_ACCESS_DENIED);

    /* Lookup passphrase from data(type=7) before any cred is added. */
    uint8_t resolved[64];
    size_t rlen = 0u;
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, handle, 0, resolved, sizeof(resolved), &rlen) == 1);
    assert(rlen == 6u && memcmp(resolved, "123456", 6u) == 0);
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, handle, 1, resolved, sizeof(resolved), &rlen) == 1);
    assert(rlen == 6u && memcmp(resolved, "123456", 6u) == 0);

    /* Zero / unknown handle misses cleanly. */
    uint8_t zero_h[16];
    memset(zero_h, 0, sizeof(zero_h));
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, zero_h, 0, resolved, sizeof(resolved), &rlen) == 0);
    uint8_t bogus_h[16];
    memset(bogus_h, 0xaa, sizeof(bogus_h));
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, bogus_h, 1, resolved, sizeof(resolved), &rlen) == 0);

    /* Update data(type=7) to new passcode while cred(type=2) holds old passcode. */
    put_hdr(in, NUWA_ACM_CMD_SET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_PASSPHRASE);
    nuwa_acm_wr32(in + 28u, 6u);
    memcpy(in + 32u, "654321", 6u);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 38u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, handle, 0, resolved, sizeof(resolved), &rlen) == 1);
    assert(rlen == 6u && memcmp(resolved, "123456", 6u) == 0);
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, handle, 1, resolved, sizeof(resolved), &rlen) == 1);
    assert(rlen == 6u && memcmp(resolved, "654321", 6u) == 0);

    /* Delete context clears data slot and encoding_seed */
    put_hdr(in, NUWA_ACM_CMD_DELETE);
    memcpy(in + 8u, handle, 16u);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 24u, out, sizeof(out), &olen) == NUWA_ACM_OK);
    put_hdr(in, NUWA_ACM_CMD_GET_DATA);
    memcpy(in + 8u, handle, 16u);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_PASSPHRASE);
    in[28] = 0u;
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 29u, out, sizeof(out), &olen) == NUWA_ACM_NOT_FOUND);
    nuwa_acm_wr32(in + 24u, NUWA_ACM_DATA_ENCODING_SEED);
    assert(nuwa_acm_dispatch(&acm, &cb, &aks, in, 29u, out, sizeof(out), &olen) == NUWA_ACM_NOT_FOUND);
    assert(nuwa_acm_lookup_passphrase_in_state(&acm, handle, 0, resolved, sizeof(resolved), &rlen) == 0);
}

int main(void) {
    test_passcode_lifecycle();
    test_acm_protocol();
    printf("test_nuwa_passcode_acm_host: PASS\n");
    return 0;
}
