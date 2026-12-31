/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "NuwaJetsamPolicy.h"

struct FakeHealth {
    int checks;
    int healthy_at;
};

static bool fake_is_healthy(void *ctx) {
    struct FakeHealth *h = (struct FakeHealth *)ctx;
    h->checks++;
    return h->checks >= h->healthy_at;
}

int main(void) {
    assert(nuwa_jetsam_policy_is_protected(1, 0, "amfid"));
    assert(nuwa_jetsam_policy_is_protected(1, 100, "SpringBoard"));
    assert(nuwa_jetsam_policy_is_protected(1, 100, "backboardd"));
    assert(nuwa_jetsam_policy_is_protected(1, 140, "locationd"));
    assert(!nuwa_jetsam_policy_is_protected(1, 100, "MobileSafari"));
    assert(!nuwa_jetsam_policy_is_protected(0, 160, "SpringBoard"));
    assert(!nuwa_jetsam_policy_is_protected(1, 0, NULL));
    assert(!nuwa_jetsam_policy_is_protected(1, 0, ""));

    assert(nuwa_jetsam_settle_clamp_ms(-10) == 0);
    assert(nuwa_jetsam_settle_clamp_ms(750) == 750);
    assert(nuwa_jetsam_settle_clamp_ms(9999) == 2000);
    assert(nuwa_jetsam_settle_clamp_step_ms(0) == 25);
    assert(nuwa_jetsam_settle_clamp_step_ms(500) == 25);
    assert(nuwa_jetsam_settle_clamp_step_ms(50) == 50);

    struct FakeHealth h = {0, 4};
    assert(nuwa_jetsam_settle_wait_ms(1, 100, 100, 140, 750, 25, fake_is_healthy, &h) == 75);
    assert(h.checks == 4);

    h.checks = 0; h.healthy_at = 999;
    assert(nuwa_jetsam_settle_wait_ms(1, 100, 100, 140, 750, 25, fake_is_healthy, &h) == 750);

    h.checks = 0; h.healthy_at = 999;
    assert(nuwa_jetsam_settle_wait_ms(1, 140, 100, 140, 750, 25, fake_is_healthy, &h) == 0);
    assert(nuwa_jetsam_settle_wait_ms(1, 50, 100, 140, 750, 25, fake_is_healthy, &h) == 0);
    assert(nuwa_jetsam_settle_wait_ms(0, 100, 100, 140, 750, 25, fake_is_healthy, &h) == 0);

    printf("test_nuwa_jetsam_policy_host: PASS\n");
    return 0;
}
