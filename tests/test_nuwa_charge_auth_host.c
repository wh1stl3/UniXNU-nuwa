/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host C11 ASan+UBSan+-Werror test for ShengChargeAuth (#20). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ShengChargeAuth.h"

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void fake_random(void *buf, uint32_t len) {
    memset(buf, 0x42, len);
}
static void fake_hmac(const uint8_t *k, uint32_t kl, const uint8_t *m, uint32_t ml, uint8_t out[32]) {
    (void)k; (void)kl; (void)m; (void)ml;
    memset(out, 0xaa, 32);
}
static void make_scalar_reply(uint8_t out[24], uint32_t op, uint32_t prop, uint32_t val, int32_t rc) {
    wr32(out, 32778u);
    wr32(out + 4, 1u);
    wr32(out + 8, op);
    wr32(out + 12, prop);
    wr32(out + 16, val);
    wr32(out + 20, (uint32_t)rc);
}

static void test_single_cell_fast_path_and_diag_errors(void) {
    ShengChargeCrypto crypto = { fake_random, fake_hmac };
    ShengChargeAuth a;
    uint8_t req[SHENG_CHARGE_REQUEST_BYTES], rsp[24];
    sheng_charge_auth_init(&a, &crypto);
    a.single_cell = 1u;

    sheng_charge_auth_observe(&a, 1, 6, 0u);
    assert(sheng_charge_auth_next(&a, 0u, req) == 24u);
    assert(rd32(req + 16) == 0x03u); /* Authentic FG0 */
    make_scalar_reply(rsp, 0x50u, 0x03u, 1u, 0);
    assert(sheng_charge_auth_receive(&a, rsp, 24u, 10u) == 1);
    /* Single-cell MUST skip slave FG1 (0xa5) and jump straight to ChargeCheckPdVerified (0x18). */
    assert(a.slave == 0u);
    assert(a.state == ChargeCheckPdVerified);

    assert(sheng_charge_auth_next(&a, 510u, req) == 24u);
    assert(rd32(req + 16) == 0x18u); /* PdVerified */
    make_scalar_reply(rsp, 0x50u, 0x18u, 1u, 0);
    assert(sheng_charge_auth_receive(&a, rsp, 24u, 520u) == 1);
    assert(a.state == ChargeCheckFastchg);

    assert(sheng_charge_auth_next(&a, 520u, req) == 24u);
    assert(rd32(req + 16) == 0x2bu); /* FastchgMode */
    make_scalar_reply(rsp, 0x50u, 0x2bu, 1u, 0);
    assert(sheng_charge_auth_receive(&a, rsp, 24u, 530u) == 1);
    assert(a.adapter_verified == 1u);
    assert(a.state == ChargeDiagnostics);

    /* Diagnostic error increments diag_errors, NOT errors. */
    assert(sheng_charge_auth_next(&a, 530u, req) == 24u);
    make_scalar_reply(rsp, 0x50u, rd32(req + 16), 0u, -5);
    assert(sheng_charge_auth_receive(&a, rsp, 24u, 540u) == 1);
    assert(a.diag_errors == 1u);
    assert(a.errors == 0u);
}

static void test_pdo2_reprobe_and_revoke(void) {
    ShengChargeCrypto crypto = { fake_random, fake_hmac };
    ShengChargeAuth a;
    uint8_t req[SHENG_CHARGE_REQUEST_BYTES], rsp[24];
    sheng_charge_auth_init(&a, &crypto);
    a.single_cell = 1u;
    sheng_charge_auth_observe(&a, 1, 6, 0u);

    /* Skip FG0 -> PdVerified=0 -> ChargeAdapterCheck (0x19 PDO2) */
    assert(sheng_charge_auth_next(&a, 0u, req) == 24u);
    make_scalar_reply(rsp, 0x50u, 0x03u, 1u, 0);
    (void)sheng_charge_auth_receive(&a, rsp, 24u, 1u);
    assert(sheng_charge_auth_next(&a, 501u, req) == 24u);
    make_scalar_reply(rsp, 0x50u, 0x18u, 0u, 0);
    (void)sheng_charge_auth_receive(&a, rsp, 24u, 502u);
    assert(a.state == ChargeAdapterCheck);

    /* 6 empty PDO2 replies exhaust retries and schedule late reprobe. */
    uint64_t t = 600u;
    for (int i = 0; i < 6; ++i) {
        assert(sheng_charge_auth_next(&a, t, req) == 24u);
        assert(rd32(req + 16) == 0x19u);
        make_scalar_reply(rsp, 0x50u, 0x19u, 0u, 0);
        (void)sheng_charge_auth_receive(&a, rsp, 24u, t + 1u);
        t += 501u;
    }
    assert(a.state == ChargeDiagnostics);
    assert(a.pdo2_reprobe_due_ms > 0u);

    /* Revoke clears adapter_verified and any pending late reprobes. */
    a.fg1_late_due_ms = t + 10000u;
    sheng_charge_auth_revoke(&a, t);
    assert(a.adapter_verified == 0u);
    assert(a.state == ChargeFailed);
    assert(a.fg1_late_due_ms == 0u);
    assert(a.pdo2_reprobe_due_ms == 0u);
    assert(sheng_charge_auth_wait_ms(&a, t + 1000u) == 0u);
}

static void test_reconnect_preserves_single_cell(void) {
    ShengChargeCrypto crypto = { fake_random, fake_hmac };
    ShengChargeAuth a;
    sheng_charge_auth_init(&a, &crypto);
    a.single_cell = 1u;
    sheng_charge_auth_observe(&a, 1, 6, 0u);
    sheng_charge_auth_reconnect(&a, 100u);
    assert(a.single_cell == 1u);
    assert(a.online == 0u);
}

int main(void) {
    test_single_cell_fast_path_and_diag_errors();
    test_pdo2_reprobe_and_revoke();
    test_reconnect_preserves_single_cell();
    printf("test_nuwa_charge_auth_host: PASS\n");
    return 0;
}
