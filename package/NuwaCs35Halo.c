/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Cirrus Logic CS35L41 Halo DSP firmware loader for nuwa (2x CS35L41).
 * Ported from UniXNU-sheng/package/ShengCs35Halo.c with CS35L41 register map:
 *   PWR_CTRL1=0x2014 (GLOBAL_EN bit 0), PWR_CTRL2=0x2018 (AMP_EN bit 0, BST_EN bits 5:4),
 *   SP_ENABLES=0x4800, DAC_PCM1_SRC=0x4C00 (0x08 bypass, 0x0C DSP1 TX1),
 *   IRQ1_STATUS1=0x10010, IRQ1_STATUS3=0x10018,
 *   DSP1_CCM_CORE=0x2bc1000, SOFT_RESET=0x2b80010, MPU_LOCK=0x2bc3140. */
#include "NuwaCs35Halo.h"
#include "NuwaAudioPolicy.h"

#define CS41_TEST_KEY_CTL    0x00000040u
#define CS41_PWR_CTRL1       0x00002014u
#define CS41_PWR_CTRL2       0x00002018u
#define CS41_ERRATA_PUP_REG  0x00002084u
#define CS41_ERRATA_PUP_VAL  0x002F1AA0u
#define CS41_ERRATA_PDN_VAL  0x002F1AA3u
#define CS41_AMP_DIG_VOL_CTL 0x00006000u
#define CS41_SP_ENABLES      0x00004800u
#define CS41_DAC_PCM1_SRC    0x00004C00u
#define CS41_ASP_TX1_SRC     0x00004C20u
#define CS41_DSP1_RX1_SRC    0x00004C40u
#define CS41_DSP1_RX2_SRC    0x00004C44u
#define CS41_DSP1_RX5_SRC    0x00004C50u
#define CS41_DSP1_RX6_SRC    0x00004C54u
#define CS41_NG_CONFIG       0x00006808u
#define CS41_IRQ1_STATUS1    0x00010010u
#define CS41_IRQ1_STATUS3    0x00010018u
#define CS41_DSP_CCM_STAT    0x00002900u
#define CS41_ERROR_MASK      0x800281c0u /* NUWA_CS35L41_ERROR_MASK from NuwaAudioPd.h */
#define CS41_SRC_ASPRX1      0x08u
#define CS41_SRC_VMON        0x18u
#define CS41_SRC_IMON        0x19u
#define CS41_DAC_SRC_DSP1    0x32u /* CS35L41_INPUT_SRC_DSP1TX1 (0x0C was VMON!) */
#define CS41_NG_SPEAKER      51u    /* Keep Noise Gate off so quiet attacks & lock clicks are never gated */
#define CS41_NG_DEFAULT      51u    /* mixer_paths_overlay_static.xml default */

#define HALO_CORE            0x02BC1000u
#define HALO_SOFT_RESET      0x02B80010u
#define HALO_MPU_LOCK        0x02BC3140u
#define HALO_MBOX            0x00013020u

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static int window(uint32_t kind, uint32_t *base, uint32_t *span, uint32_t *stride) {
    switch (kind) {
    case 5:    *base = 0x2800000u; *span = 0x8000u; *stride = 4; break;
    case 6:    *base = 0x3400000u; *span = 0x1ff8u; *stride = 4; break;
    case 0x10: *base = 0x3800000u; *span = 0x4fecu; *stride = 5; break;
    case 0x11: *base = 0x2000000u; *span = 0x6000u; *stride = 3; break;
    case 0x12: *base = 0x2c00000u; *span = 0x17f4u; *stride = 3; break;
    default: return 0;
    }
    return 1;
}
static int region(uint32_t kind, uint32_t word, uint32_t bytes, uint32_t *reg) {
    uint32_t base, span, stride;
    if (!reg || !window(kind, &base, &span, &stride) || !bytes || (bytes & 3) || word > UINT32_MAX / stride) return 0;
    uint32_t offset = word * stride;
    if (stride == 3) offset &= ~3u;
    if ((offset & 3) || offset > span || bytes > span - offset) return 0;
    *reg = base + offset;
    return 1;
}
static int valid_algorithm(const Cs35Algorithm *a) {
    return a->id && a->xm <= 8192u && a->xm_words <= 8192u - a->xm &&
           a->ym <= 2046u && a->ym_words <= 2046u - a->ym;
}
int cs35_halo_algorithms(const uint8_t *p, uint32_t n, Cs35Algorithms *out) {
    if (!out) return 0;
    out->count = 0;
    if (!p || n < 44) return 0;
    const uint32_t count = be32(p + 36);
    if (!count || count > CS35_HALO_MAX_ALGORITHMS || n != 44 + 24 * count || be32(p + n - 4) != 0xbedeadu) return 0;
    Cs35Algorithm first = {be32(p + 12), be32(p + 16), be32(p + 20), be32(p + 24), be32(p + 28), be32(p + 32)};
    if (!valid_algorithm(&first)) return 0;
    out->algorithms[0] = first;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *q = p + 40 + 24 * i;
        Cs35Algorithm a = {be32(q), be32(q + 4), be32(q + 8), be32(q + 12), be32(q + 16), be32(q + 20)};
        if (!valid_algorithm(&a)) return 0;
        for (uint32_t j = 0; j <= i; ++j)
            if (out->algorithms[j].id == a.id) return 0;
        out->algorithms[i + 1] = a;
    }
    out->count = count + 1;
    return 1;
}
int cs35_halo_read_algorithms(const Cs35HaloIo *io, Cs35Algorithms *out) {
    uint8_t bytes[44 + 24 * CS35_HALO_MAX_ALGORITHMS];
    if (!out) return 0;
    out->count = 0;
    if (!io || !io->read || !io->read(io->context, 0x2800000u, bytes, 40)) return 0;
    const uint32_t count = be32(bytes + 36);
    if (!count || count > CS35_HALO_MAX_ALGORITHMS) return 0;
    const uint32_t size = 44 + 24 * count;
    for (uint32_t at = 40; at < size;) {
        const uint32_t take = size - at > CS35_HALO_TRANSFER_BYTES ? CS35_HALO_TRANSFER_BYTES : size - at;
        if (!io->read(io->context, 0x2800000u + at, bytes + at, take)) return 0;
        at += take;
    }
    return cs35_halo_algorithms(bytes, size, out);
}
static const Cs35Algorithm *find_alg(const Cs35Algorithms *t, uint32_t id) {
    if (!t || !t->count || t->count > CS35_HALO_MAX_ALGORITHMS + 1) return 0;
    for (uint32_t i = 0; i < t->count; ++i)
        if (t->algorithms[i].id == id) return &t->algorithms[i];
    return 0;
}
int cs35_halo_coefficient_register(const Cs35Algorithms *t, const Cs35Coefficient *c, uint32_t *reg) {
    if (!c || !c->data || !c->bytes || (c->bytes & 3) || (c->offset & 3)) return 0;
    const Cs35Algorithm *a = find_alg(t, c->algorithm);
    if (!a || !valid_algorithm(a) || c->kind == 0x10 || (c->version >> 8) != a->version) return 0;
    uint32_t base, span, stride;
    if (!window(c->kind, &base, &span, &stride)) return 0;
    const int xm = (c->kind == 5 || c->kind == 0x11);
    const uint32_t word = xm ? a->xm : a->ym, words = xm ? a->xm_words : a->ym_words;
    if (!words || words > UINT32_MAX / stride) return 0;
    uint32_t start;
    if (!region(c->kind, word, 4, &start)) return 0;
    const uint32_t available = words * stride + (word * stride - (start - base));
    if (c->offset > available || c->bytes > available - c->offset ||
        c->offset > span - (start - base) || c->bytes > span - (start - base) - c->offset) return 0;
    if (!reg) return 0;
    *reg = start + c->offset;
    return 1;
}
int cs35_halo_control_register(const Cs35Algorithms *t, const Cs35Control *c, uint32_t *reg) {
    if (!c || (c->kind != 5 && c->kind != 6) || !c->bytes || (c->bytes & 3)) return 0;
    const Cs35Algorithm *a = find_alg(t, c->algorithm);
    if (!a || !valid_algorithm(a)) return 0;
    const uint32_t base = c->kind == 5 ? a->xm : a->ym, words = c->kind == 5 ? a->xm_words : a->ym_words;
    if (c->words > words || c->bytes / 4 > words - c->words) return 0;
    return region(c->kind, base + c->words, c->bytes, reg);
}
static int valid_segment(const Cs35FirmwareSegment *s) {
    if (!s->data || !s->bytes || (s->bytes & 3) || (s->reg & 3)) return 0;
    const uint32_t types[] = {5, 6, 0x10, 0x11, 0x12};
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t base, span, stride;
        window(types[i], &base, &span, &stride);
        if (s->reg >= base && s->reg - base <= span && s->bytes <= span - (s->reg - base)) return 1;
    }
    return 0;
}
static int write_span(const Cs35HaloIo *io, uint32_t reg, const uint8_t *data, uint32_t n) {
    for (uint32_t at = 0; at < n;) {
        const uint32_t take = n - at > CS35_HALO_TRANSFER_BYTES ? CS35_HALO_TRANSFER_BYTES : n - at;
        if (!io->write(io->context, reg + at, data + at, take)) return 0;
        at += take;
    }
    return 1;
}
int cs35_halo_preload(const Cs35HaloIo *io, const NuwaStockAudio *s, unsigned amp, Cs35Algorithms *t) {
    if (t) t->count = 0;
    if (!t || !io || !io->read || !io->write || !s || !s->available || amp >= NUWA_CS35_AMPS ||
        !s->firmware || !s->firmware_count || s->firmware_count > 1024 ||
        !s->amps[amp].coefficients || !s->amps[amp].count || s->amps[amp].count > 4096) return 0;
    for (uint32_t i = 0; i < s->firmware_count; ++i)
        if (!valid_segment(s->firmware + i)) return 0;
    uint8_t state[4];
    if (!io->read(io->context, HALO_CORE, state, 4) || (be32(state) & 1u)) return 0;
    for (uint32_t i = 0; i < s->firmware_count; ++i) {
        const Cs35FirmwareSegment *f = s->firmware + i;
        if (!write_span(io, f->reg, f->data, f->bytes)) return 0;
    }
    if (!cs35_halo_read_algorithms(io, t)) return 0;
    for (uint32_t i = 0; i < s->amps[amp].count; ++i) {
        uint32_t reg;
        if (!cs35_halo_coefficient_register(t, s->amps[amp].coefficients + i, &reg)) {t->count = 0; return 0;}
    }
    for (uint32_t i = 0; i < s->amps[amp].count; ++i) {
        const Cs35Coefficient *c = s->amps[amp].coefficients + i;
        uint32_t reg;
        if (!cs35_halo_coefficient_register(t, c, &reg) || !write_span(io, reg, c->data, c->bytes)) {t->count = 0; return 0;}
    }
    return 1;
}

static uint32_t last_reg, last_value, last_io;
static int read_word(const Cs35HaloIo *io, uint32_t reg, uint32_t *value) {
    uint8_t b[4];
    last_reg = reg; last_value = 0; last_io = 2;
    if (!io->read(io->context, reg, b, 4)) return 0;
    *value = be32(b); last_value = *value; last_io = 1;
    return 1;
}
static int write_word(const Cs35HaloIo *io, uint32_t reg, uint32_t value) {
    const uint8_t b[] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value};
    const int ok = io->write(io->context, reg, b, 4);
    last_reg = reg; last_value = value; last_io = ok ? 3 : 4;
    return ok;
}
static int update_word(const Cs35HaloIo *io, uint32_t reg, uint32_t mask, uint32_t value) {
    uint32_t old;
    return read_word(io, reg, &old) && write_word(io, reg, (old & ~mask) | (value & mask));
}
static int valid_io(const Cs35HaloIo *io) {return io && io->read && io->write && io->delay_ms;}
static int equal_name(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (unsigned i = 0; i < 64; ++i) {if (a[i] != b[i]) return 0; if (!a[i]) return 1;}
    return 0;
}
static const Cs35Control *find_control(const NuwaStockAudio *s, const char *name, uint32_t algorithm) {
    if (!s || !s->controls || !s->control_count || s->control_count > 4096) return 0;
    const Cs35Control *found = 0;
    for (uint32_t i = 0; i < s->control_count; ++i) {
        const Cs35Control *c = s->controls + i;
        if (!equal_name(c->name, name) || c->algorithm != algorithm) continue;
        if (found || c->kind != 5 || c->bytes != 4) return 0;
        found = c;
    }
    return found;
}
static int resolve_controls(const NuwaStockAudio *s, Cs35HaloRuntime *r, int resolve) {
    static const char *const names[] = {"HALO_STATE", "CSPL_ENABLE", "CSPL_STATE", "CSPL_ERRORNO", "CAL_AMBIENT", "CH_BAL"};
    const uint32_t algorithms[] = {0x400a4u, 0xcdu, 0xcdu, 0xcdu, 0xcdu, 0xcdu};
    uint32_t *const regs[] = {&r->halo, &r->cspl_enable, &r->cspl_state, &r->cspl_error, &r->ambient, &r->balance};
    for (unsigned i = 0; i < 6; ++i) {
        const Cs35Control *c = find_control(s, names[i], algorithms[i]);
        if (!c || (resolve && !cs35_halo_control_register(&r->algorithms, c, regs[i]))) return 0;
    }
    if (resolve) {
        for (unsigned i = 0; i < 6; ++i)
            for (unsigned j = 0; j < i; ++j)
                if (*regs[i] == *regs[j]) return 0;
    }
    return 1;
}
int cs35_halo_shutdown(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io)) return 0;
    const int poisoned = r->phase == Cs35HaloPoisoned;
    int ok = 1;
    if (!update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, 0u)) ok = 0;
    if (!update_word(io, CS41_NG_CONFIG, 0x3fffu, CS41_NG_DEFAULT)) ok = 0;
    if (!update_word(io, CS41_PWR_CTRL2, 1u, 0u)) ok = 0;
    if (!update_word(io, HALO_CORE, 1u, 0u)) ok = 0;
    if (!update_word(io, HALO_SOFT_RESET, 1u, 1u)) ok = 0;
    if (!write_word(io, HALO_MPU_LOCK, 0u)) ok = 0;
    r->algorithms.count = 0;
    r->phase = (ok && !poisoned) ? Cs35HaloIdle : Cs35HaloPoisoned;
    return ok && !poisoned;
}
static int failed(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    r->fault_reg = last_reg; r->fault_value = last_value; r->fault_io = last_io; r->fault_phase = r->phase;
    r->phase = Cs35HaloPoisoned;
    (void)cs35_halo_shutdown(io, r);
    return 0;
}
static int healthy(const Cs35HaloIo *io, const Cs35HaloRuntime *r) {
    uint32_t v;
    if (!(read_word(io, HALO_CORE, &v) && (v & 1u) &&
          read_word(io, r->halo, &v) && v == 2u &&
          read_word(io, r->cspl_error, &v) && !v &&
          read_word(io, CS41_IRQ1_STATUS1, &v) && !(v & CS41_ERROR_MASK)))
        return 0;
    return 1;
}
int cs35_halo_load(const Cs35HaloIo *io, const NuwaStockAudio *s, unsigned amp, Cs35HaloRuntime *r) {
    if (!r || r->phase != Cs35HaloIdle || !valid_io(io) || !s || !s->available ||
        amp >= NUWA_CS35_AMPS || !resolve_controls(s, r, 0)) return 0;
    uint32_t v;
    if (!read_word(io, CS41_PWR_CTRL2, &v) || (v & 1u) ||
        !write_word(io, HALO_CORE, 0x80u) ||
        !update_word(io, HALO_SOFT_RESET, 1u, 1u) ||
        !update_word(io, CS41_DSP_CCM_STAT, 2u, 2u) ||
        !cs35_halo_preload(io, s, amp, &r->algorithms) ||
        !resolve_controls(s, r, 1))
        return failed(io, r);
    if (!write_word(io, r->halo, 0u) ||
        !write_word(io, r->ambient, 30u) ||
        !write_word(io, r->cspl_enable, 1u))
        return failed(io, r);
    r->phase = Cs35HaloLoaded;
    return 1;
}
int cs35_halo_start(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || r->phase != Cs35HaloLoaded) return 0;
    uint32_t v;
    if (!read_word(io, CS41_PWR_CTRL2, &v) || (v & 1u) ||
        !read_word(io, HALO_CORE, &v) || (v & 1u) ||
        !write_word(io, r->halo, 0u) ||
        !update_word(io, CS41_SP_ENABLES, 0x30001u, 0x30001u) ||
        !update_word(io, CS41_DSP1_RX1_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
        !update_word(io, CS41_DSP1_RX2_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
        !update_word(io, CS41_DSP1_RX5_SRC, 0x7fu, CS41_SRC_VMON) ||
        !update_word(io, CS41_DSP1_RX6_SRC, 0x7fu, CS41_SRC_IMON) ||
        !update_word(io, CS41_ASP_TX1_SRC, 0x7fu, CS41_DAC_SRC_DSP1) ||
        !update_word(io, CS41_PWR_CTRL2, 0x3700u, 0x3700u) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x00000055u) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x000000AAu) ||
        !write_word(io, CS41_ERRATA_PUP_REG, CS41_ERRATA_PUP_VAL) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x000000CCu) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x00000033u) ||
        !update_word(io, CS41_PWR_CTRL1, 1u, 1u))
        return failed(io, r);
    if (!write_word(io, HALO_MPU_LOCK, 0x5555u) || !write_word(io, HALO_MPU_LOCK, 0xaaaau))
        return failed(io, r);
    const uint32_t offsets[] = {0, 4, 8, 12, 20};
    for (unsigned bank = 0; bank < 4; ++bank) {
        for (unsigned i = 0; i < 5; ++i) {
            const uint32_t reg = 0x2bc3000u + bank * 24u + offsets[i];
            if (!write_word(io, reg, UINT32_MAX) || !read_word(io, reg, &v)) return failed(io, r);
        }
    }
    const uint32_t statuses[] = {0x2bc3104u, 0x2bc310cu, 0x2bc3114u};
    for (unsigned i = 0; i < 3; ++i)
        if (!write_word(io, statuses[i], 0u) || !read_word(io, statuses[i], &v) || v) return failed(io, r);
    if (!write_word(io, HALO_MPU_LOCK, 0u) ||
        !update_word(io, HALO_CORE, 0x281u, 0x281u))
        return failed(io, r);
    for (unsigned ms = 0; ms < 100; ++ms) {
        if (!read_word(io, r->halo, &v)) return failed(io, r);
        if (v == 2u) {
            uint32_t cspl_st = 0;
            if (!healthy(io, r) ||
                !update_word(io, CS41_DSP1_RX1_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
                !update_word(io, CS41_DSP1_RX2_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
                !update_word(io, CS41_DSP1_RX5_SRC, 0x7fu, CS41_SRC_VMON) ||
                !update_word(io, CS41_DSP1_RX6_SRC, 0x7fu, CS41_SRC_IMON) ||
                !update_word(io, CS41_ASP_TX1_SRC, 0x7fu, CS41_DAC_SRC_DSP1) ||
                !update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, CS41_DAC_SRC_DSP1) ||
                !update_word(io, CS41_NG_CONFIG, 0x3fffu, CS41_NG_SPEAKER) ||
                !write_word(io, r->balance, 0u) ||
                !update_word(io, CS41_AMP_DIG_VOL_CTL, (0x7ffu << 3) | 0x7u, 2u) ||
                !update_word(io, CS41_PWR_CTRL2, 1u, 1u) ||
                !write_word(io, HALO_MBOX, 0x0b000001u))
                return failed(io, r);
            for (unsigned t = 0; t < 15u; ++t) {
                io->delay_ms(io->context, 1);
                if (!read_word(io, r->cspl_state, &cspl_st)) break;
                if (cspl_st != 0u) break;
            }
            r->fault_value = cspl_st; /* diagnostic only when phase == Cs35HaloRunning */
            r->phase = Cs35HaloRunning;
            return 1;
        }
        io->delay_ms(io->context, 1);
    }
    return failed(io, r);
}
int cs35_halo_resume(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || r->phase != Cs35HaloRunning) return 0;
    uint32_t cspl_st = 0;
    if (!update_word(io, CS41_SP_ENABLES, 0x30001u, 0x30001u) ||
        !update_word(io, CS41_DSP1_RX1_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
        !update_word(io, CS41_DSP1_RX2_SRC, 0x7fu, CS41_SRC_ASPRX1) ||
        !update_word(io, CS41_DSP1_RX5_SRC, 0x7fu, CS41_SRC_VMON) ||
        !update_word(io, CS41_DSP1_RX6_SRC, 0x7fu, CS41_SRC_IMON) ||
        !update_word(io, CS41_ASP_TX1_SRC, 0x7fu, CS41_DAC_SRC_DSP1) ||
        !update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, CS41_DAC_SRC_DSP1) ||
        !update_word(io, CS41_NG_CONFIG, 0x3fffu, CS41_NG_SPEAKER) ||
        !update_word(io, CS41_PWR_CTRL2, 0x3700u, 0x3700u) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x00000055u) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x000000AAu) ||
        !write_word(io, CS41_ERRATA_PUP_REG, CS41_ERRATA_PUP_VAL) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x000000CCu) ||
        !write_word(io, CS41_TEST_KEY_CTL, 0x00000033u) ||
        !update_word(io, CS41_PWR_CTRL1, 1u, 1u))
        return failed(io, r);
    io->delay_ms(io->context, 2);
    if (!update_word(io, CS41_AMP_DIG_VOL_CTL, (0x7ffu << 3) | 0x7u, 1u) ||
        !update_word(io, CS41_PWR_CTRL2, 1u, 1u))
        return failed(io, r);
    io->delay_ms(io->context, 2);
    (void)read_word(io, r->cspl_state, &cspl_st);
    if (nuwa_audio_halo_needs_mbox(cspl_st)) {
        if (!write_word(io, HALO_MBOX, 0x0b000001u)) return failed(io, r);
        for (unsigned t = 0; t < 10u; ++t) {
            io->delay_ms(io->context, 1);
            if (!read_word(io, r->cspl_state, &cspl_st)) break;
            if (cspl_st != 0u) break;
        }
    }
    r->fault_value = cspl_st;
    return 1;
}
int cs35_halo_pause(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || (r->phase != Cs35HaloRunning && r->phase != Cs35HaloAudible)) return 0;
    int ok = 1;
    if (!update_word(io, CS41_AMP_DIG_VOL_CTL, (0x7ffu << 3) | 0x7u, (0x4cfu << 3) | 4u)) ok = 0;
    io->delay_ms(io->context, 5);
    if (!update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, 0u)) ok = 0;
    /* Keep Halo CSPL running state intact across idle pause so subsequent ringtone/lock-sound
     * wakes do not suffer a slow CSPL envelope re-ramp from quiet to loud (#1). */
    io->delay_ms(io->context, 2);
    if (!update_word(io, CS41_PWR_CTRL2, 1u, 0u)) ok = 0;
    if (!update_word(io, CS41_PWR_CTRL1, 1u, 0u)) ok = 0;
    io->delay_ms(io->context, 5);
    (void)write_word(io, CS41_TEST_KEY_CTL, 0x00000055u);
    (void)write_word(io, CS41_TEST_KEY_CTL, 0x000000AAu);
    if (!write_word(io, CS41_ERRATA_PUP_REG, CS41_ERRATA_PDN_VAL)) ok = 0;
    (void)write_word(io, CS41_TEST_KEY_CTL, 0x000000CCu);
    (void)write_word(io, CS41_TEST_KEY_CTL, 0x00000033u);
    if (!update_word(io, CS41_SP_ENABLES, 0x30001u, 0u)) ok = 0;
    r->phase = Cs35HaloRunning;
    return ok;
}
int cs35_halo_boot(const Cs35HaloIo *io, const NuwaStockAudio *s, unsigned amp, Cs35HaloRuntime *r) {
    return cs35_halo_load(io, s, amp, r) && cs35_halo_start(io, r);
}
int cs35_halo_check(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || (r->phase != Cs35HaloRunning && r->phase != Cs35HaloAudible)) return 0;
    if (!healthy(io, r)) return failed(io, r);
    return 1;
}
int cs35_halo_output(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || r->phase != Cs35HaloRunning) return 0;
    if (!healthy(io, r) ||
        !update_word(io, CS41_NG_CONFIG, 0x3fffu, CS41_NG_SPEAKER) ||
        !update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, CS41_DAC_SRC_DSP1))
        return failed(io, r);
    r->phase = Cs35HaloAudible;
    return 1;
}
int cs35_halo_mute(const Cs35HaloIo *io, Cs35HaloRuntime *r) {
    if (!r || !valid_io(io) || (r->phase != Cs35HaloRunning && r->phase != Cs35HaloAudible)) return 0;
    if (!update_word(io, CS41_DAC_PCM1_SRC, 0x7fu, 0u) ||
        !update_word(io, CS41_NG_CONFIG, 0x3fffu, CS41_NG_DEFAULT)) return failed(io, r);
    r->phase = Cs35HaloRunning;
    return 1;
}
