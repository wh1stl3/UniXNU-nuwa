/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for ShengChargeAuth (Xiaomi PD/PPS HMAC auth state machine). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/power/ShengChargeAuth.h"

static void mock_rand(void *dst, uint32_t n) { memset(dst, 0xA5, n); }
static void mock_hmac(const uint8_t *k, uint32_t kl, const uint8_t *m, uint32_t ml, uint8_t out[32]) {
	(void)k; (void)kl; (void)m; (void)ml;
	for (unsigned i = 0; i < 32u; ++i) out[i] = (uint8_t)(i ^ 0x5Au);
}

int main(void) {
	ShengChargeAuth a;
	ShengChargeCrypto c = { mock_rand, mock_hmac };
	sheng_charge_auth_init(&a, &c);
	assert(a.enabled == 1 && a.state == ChargeIdle);

	/* Non-PD (BC 1.2 CDP usb_type=3) stays idle and emits zero requests */
	uint8_t req[SHENG_CHARGE_REQUEST_BYTES];
	sheng_charge_auth_observe(&a, 1, 3, 1000);
	assert(a.online == 0 && a.state == ChargeIdle);
	assert(sheng_charge_auth_next(&a, 1000, req) == 0);

	/* PD attachment (usb_type=6) enters ChargeGaugeCheck and emits Owner=32778 op=0x50 */
	sheng_charge_auth_observe(&a, 1, 6, 2000);
	assert(a.online == 1 && a.state == ChargeGaugeCheck);
	uint32_t len = sheng_charge_auth_next(&a, 2000, req);
	assert(len == 24u);
	assert((uint32_t)(req[0] | (req[1] << 8)) == 32778u);
	assert(req[8] == 0x50u);

	/* Disconnect resets cleanly */
	sheng_charge_auth_observe(&a, 0, 0, 3000);
	assert(a.online == 0 && a.state == ChargeIdle);

	printf("TEST_SHENG_CHARGE_AUTH PASS\n");
	return 0;
}
