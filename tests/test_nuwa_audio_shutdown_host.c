/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host unit test (ASan+UBSan) for NuwaAudioShutdownCore.h (#26 reboot pop elimination) */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "NuwaAudioShutdownCore.h"

typedef struct {
    uint32_t reg[2][8];
    uint32_t log_len;
    uint32_t log_amp[256];
    uint32_t log_reg[256];
    uint32_t log_val[256];
    uint32_t total_delay_us;
    uint32_t pdn_after_reads;
    uint32_t read_count[2];
    uint32_t fail_amp_mask;
    uint32_t reset_count[2];
    uint32_t reset_order[2];
} MockCtx;

static int slot_for(uint32_t r)
{
    switch (r) {
    case NUWA_CS41_AMP_DIG_VOL_CTRL: return 0;
    case NUWA_CS41_DAC_PCM1_SRC: return 1;
    case NUWA_CS41_HALO_CORE: return 2;
    case NUWA_CS41_PWR_CTRL2: return 3;
    case NUWA_CS41_PWR_CTRL1: return 4;
    case NUWA_CS41_IRQ1_STATUS1: return 5;
    case NUWA_CS41_SP_ENABLES: return 6;
    default: return 7;
    }
}

static int mock_read(void *p, uint32_t amp, uint32_t reg, uint32_t *val)
{
    MockCtx *m = (MockCtx *)p;
    if (m->fail_amp_mask & (1u << amp)) return 0;
    if (reg == NUWA_CS41_IRQ1_STATUS1) {
        m->read_count[amp]++;
        *val = (m->pdn_after_reads && m->read_count[amp] >= m->pdn_after_reads) ? NUWA_CS41_PDN_DONE : 0u;
        return 1;
    }
    *val = m->reg[amp][slot_for(reg)];
    return 1;
}

static int mock_write(void *p, uint32_t amp, uint32_t reg, uint32_t val)
{
    MockCtx *m = (MockCtx *)p;
    if (m->fail_amp_mask & (1u << amp)) return 0;
    if (m->log_len < 256u) {
        m->log_amp[m->log_len] = amp;
        m->log_reg[m->log_len] = reg;
        m->log_val[m->log_len] = val;
        m->log_len++;
    }
    m->reg[amp][slot_for(reg)] = val;
    return 1;
}

static void mock_delay(void *p, uint32_t us) { ((MockCtx *)p)->total_delay_us += us; }

static void mock_reset(void *p, uint32_t amp)
{
    MockCtx *m = (MockCtx *)p;
    m->reset_count[amp]++;
    m->reset_order[amp] = m->log_len;
}

static void init_mock(MockCtx *m, uint32_t pdn_after)
{
    memset(m, 0, sizeof(*m));
    m->pdn_after_reads = pdn_after;
    for (int a = 0; a < 2; ++a) {
        m->reg[a][slot_for(NUWA_CS41_AMP_DIG_VOL_CTRL)] = 0u;
        m->reg[a][slot_for(NUWA_CS41_DAC_PCM1_SRC)] = 0x32u;
        m->reg[a][slot_for(NUWA_CS41_HALO_CORE)] = 0x281u;
        m->reg[a][slot_for(NUWA_CS41_PWR_CTRL2)] = 0x3721u;
        m->reg[a][slot_for(NUWA_CS41_PWR_CTRL1)] = 1u;
        m->reg[a][slot_for(NUWA_CS41_SP_ENABLES)] = 0x30001u;
    }
}

static void test_normal_halo_sequence(void)
{
    MockCtx m;
    init_mock(&m, 2u);
    NuwaCs35QuiesceOps ops = { &m, mock_read, mock_write, mock_delay, mock_reset };
    NuwaCs35QuiesceDiag diag;
    nuwa_cs35_quiesce_amps(&ops, 3u, 1, 1, &diag);

    assert(diag.amps_attempted == 3u);
    assert(diag.pdn_done_mask == 3u);
    assert(diag.pdn_timeout_mask == 0u);
    assert(diag.io_errors == 0u);
    assert(diag.resets_asserted == 3u);
    assert(m.total_delay_us >= 5000u + 2000u + 2000u);
    /* First two writes must be soft-mute with 4 ms ramp */
    assert(m.log_reg[0] == NUWA_CS41_AMP_DIG_VOL_CTRL);
    assert(m.log_val[0] == (NUWA_CS41_VOL_MUTE_ENC | NUWA_CS41_VOL_RAMP_4MS));
    assert(m.log_reg[1] == NUWA_CS41_AMP_DIG_VOL_CTRL);
    assert(m.reg[0][slot_for(NUWA_CS41_SP_ENABLES)] == 0u);
    assert(m.reg[1][slot_for(NUWA_CS41_SP_ENABLES)] == 0u);
    assert(m.reset_order[0] == m.log_len && m.reset_order[1] == m.log_len);
}

static void test_timeout_and_nack_resilience(void)
{
    MockCtx m;
    init_mock(&m, 0u); /* PDN_DONE never asserts */
    NuwaCs35QuiesceOps ops = { &m, mock_read, mock_write, mock_delay, mock_reset };
    NuwaCs35QuiesceDiag diag;
    nuwa_cs35_quiesce_amps(&ops, 3u, 0, 1, &diag);
    assert(diag.pdn_timeout_mask == 3u);
    assert(diag.resets_asserted == 3u);

    /* Ensure bypass mode never touches HALO_CORE */
    for (uint32_t i = 0; i < m.log_len; ++i) assert(m.log_reg[i] != NUWA_CS41_HALO_CORE);

    /* Amp 0 NACK must not prevent amp 1 shutdown & both resets */
    init_mock(&m, 1u);
    m.fail_amp_mask = 1u;
    nuwa_cs35_quiesce_amps(&ops, 3u, 1, 1, &diag);
    assert(diag.io_errors > 0u);
    assert(diag.pdn_done_mask == 2u);
    assert(diag.resets_asserted == 3u);
}

int main(void)
{
    test_normal_halo_sequence();
    test_timeout_and_nack_resilience();
    printf("TEST_NUWA_AUDIO_SHUTDOWN PASS\n");
    return 0;
}
