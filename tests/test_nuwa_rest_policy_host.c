/* Host unit test for NuwaRestPolicy.h 250ms beat alignment and busy arbitration. */
#include <assert.h>
#include <stdio.h>
#include "power/NuwaRestPolicy.h"

int main(void) {
    assert(nuwa_rest_deadline_ms(120u, 0u, 1) == 120u);
    assert(nuwa_rest_deadline_ms(120u, 0u, 0) == 250u);
    assert(nuwa_rest_deadline_ms(250u, 0u, 0) == 250u);
    assert(nuwa_rest_deadline_ms(251u, 0u, 0) == 500u);
    assert(nuwa_rest_deadline_ms(100u, 600u, 0) == 750u);

    struct nuwa_rest_state rs = {0};
    nuwa_rest_set_busy(&rs, NUWA_BUSY_BT, 1);
    assert(nuwa_rest_sample_busy(&rs) == (1u << NUWA_BUSY_BT));
    nuwa_rest_set_busy(&rs, NUWA_BUSY_WIFI, 1);
    assert(nuwa_rest_sample_busy(&rs) == ((1u << NUWA_BUSY_BT) | (1u << NUWA_BUSY_WIFI)));
    nuwa_rest_set_busy(&rs, NUWA_BUSY_WIFI, 0);
    assert(nuwa_rest_sample_busy(&rs) == (1u << NUWA_BUSY_BT));
    uint32_t cnt = 0;
    assert(nuwa_rest_top_keeper(&rs, &cnt) == NUWA_BUSY_BT && cnt == 3u);

    printf("TEST_NUWA_REST_POLICY PASS\n");
    return 0;
}
