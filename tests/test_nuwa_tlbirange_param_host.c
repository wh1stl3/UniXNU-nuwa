/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* Mirror XNU 11417 RTLBI encoding (osfmk/arm64/proc_reg.h:1875 & pmap.c) */
static uint64_t sim_rtlbi_param(uint64_t va, uint64_t npages, uint64_t pgshift, uint16_t asid) {
    uint64_t tg = (pgshift == 14u) ? 2ULL : 1ULL; /* TG=1 for 4K, TG=2 for 16K */
    uint64_t scale = 0ULL;
    uint64_t num = 0ULL;
    uint64_t rem = npages;
    /* Find smallest (scale, num) covering npages: (num + 1) * 2^(5*scale + 1) >= npages */
    while (scale <= 3ULL) {
        uint64_t gran = 1ULL << (5ULL * scale + 1ULL);
        uint64_t units = (rem + gran - 1ULL) / gran;
        if (units <= 32ULL) {
            num = units ? (units - 1ULL) : 0ULL;
            break;
        }
        ++scale;
    }
    if (scale > 3ULL) {
        scale = 3ULL;
        num = 31ULL;
    }
    uint64_t base = (va >> pgshift) & ((1ULL << 37) - 1ULL);
    return ((uint64_t)asid << 48) | (tg << 46) | (scale << 44) | (num << 39) | base;
}

static uint64_t sim_rtlbi_covered_pages(uint64_t param) {
    uint64_t scale = (param >> 44) & 0x3ULL;
    uint64_t num = (param >> 39) & 0x1fULL;
    return (num + 1ULL) * (1ULL << (5ULL * scale + 1ULL));
}

static int sim_should_use_rtlbi(int feat_tlbirange, uint64_t npages, uint64_t *out_thresh) {
    *out_thresh = feat_tlbirange ? 4096ULL : 256ULL;
    return feat_tlbirange && npages >= 2ULL && npages < *out_thresh;
}

int main(void) {
    const uint64_t cases[] = {2, 3, 4, 32, 33, 64, 1024, 2048, 4095};
    for (int p = 0; p < 2; ++p) {
        uint64_t shift = p ? 14u : 12u;
        uint64_t exp_tg = p ? 2ULL : 1ULL;
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            uint64_t va = 0x104000000ULL;
            uint16_t asid = 0x1234u;
            uint64_t param = sim_rtlbi_param(va, cases[i], shift, asid);
            assert(((param >> 48) & 0xffffULL) == asid);
            assert(((param >> 46) & 0x3ULL) == exp_tg);
            assert((param & ((1ULL << 37) - 1ULL)) == (va >> shift));
            assert(sim_rtlbi_covered_pages(param) >= cases[i]);
        }
    }

    uint64_t thresh = 0;
    assert(!sim_should_use_rtlbi(0, 64, &thresh) && thresh == 256ULL);
    assert(sim_should_use_rtlbi(1, 64, &thresh) && thresh == 4096ULL);
    assert(!sim_should_use_rtlbi(1, 1, &thresh));
    assert(!sim_should_use_rtlbi(1, 4096, &thresh));

    printf("PASS test_nuwa_tlbirange_param_host\n");
    return 0;
}
