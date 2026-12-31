/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "GpuIfpc.h"

struct FakePoll {
    unsigned calls;
    unsigned clear_at;
    unsigned delays;
};

static int fake_read_gmu(void *cookie, uint32_t dword, uint32_t *val) {
    struct FakePoll *p = (struct FakePoll *)cookie;
    (void)dword;
    p->calls++;
    *val = (p->calls >= p->clear_at) ? 0u : 1u;
    return 0;
}

static void fake_delay_us(void *cookie, uint32_t us) {
    struct FakePoll *p = (struct FakePoll *)cookie;
    p->delays += us;
}

int main(void) {
    assert(SHENG_A740_IFPC_REG_COUNT == 61u);
    assert(ShengA740IfpcRegs[58] == 0x00000e3cu);
    assert(ShengA740IfpcRegs[59] == 0x0000098du);
    assert(ShengA740IfpcRegs[60] == 0x00000b09u);

    struct sheng_gpu_ifpc_ops ops = {0};
    ops.read_gmu = fake_read_gmu;
    ops.delay_us = fake_delay_us;

    struct FakePoll p = {0u, 350u, 0u};
    assert(sheng_gpu_ifpc_irq_poll_fence(&ops, &p) == 0);
    assert(p.calls == 350u);
    assert(p.delays == 349u);

    p.calls = 0u; p.clear_at = 600u; p.delays = 0u;
    assert(sheng_gpu_ifpc_irq_poll_fence(&ops, &p) == -3);
    assert(p.calls == 500u);

    /* Light compositor resume after >= 500 ms at level <= 2 and busy_pm < 80 */
    assert(sheng_gpu_ifpc_should_pause_ex(2u, 1u, 50u, 0, 0, 0ull, 499999999ull, 1) == 1);
    assert(sheng_gpu_ifpc_should_pause_ex(2u, 1u, 50u, 0, 0, 0ull, 500000000ull, 1) == 0);
    assert(sheng_gpu_ifpc_should_pause_ex(2u, 1u, 80u, 0, 0, 0ull, 900000000ull, 1) == 1);
    assert(sheng_gpu_ifpc_should_pause_ex(3u, 1u, 50u, 0, 0, 0ull, 900000000ull, 1) == 1);
    assert(sheng_gpu_ifpc_should_pause_ex(1u, 1u, 10u, 1, 0, 900000000ull, 900000000ull, 1) == 1);
    assert(sheng_gpu_ifpc_should_pause_ex(8u, 1u, 900u, 1, 1, 0ull, 0ull, 1) == 0);

    printf("test_nuwa_gpu_ifpc_align_host: PASS\n");
    return 0;
}
