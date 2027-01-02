// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan/UBSan test for package/NuwaDpu9Backend.cpp (1-LM fallback + 2-LM 1440x3200 & boot 2-LM preservation).
#define NUWA_DPU9_HOST_TEST 1
#include "../NuwaDpu9Backend.cpp"

#include <cassert>
#include <cstdio>
#include <unordered_map>

namespace {

struct MockRegs {
    std::unordered_map<uint32_t, uint32_t> mdss;
    std::unordered_map<uint32_t, uint32_t> mdp;
    uint64_t ticks = 1000u;
    uint32_t hbb = 15u;
    uint32_t barriers = 0u;
};

uint32_t mRdMdss(void *c, uint32_t o) { auto *m = static_cast<MockRegs *>(c); return m->mdss[o]; }
void     mWrMdss(void *c, uint32_t o, uint32_t v) { static_cast<MockRegs *>(c)->mdss[o] = v; }
uint32_t mRdMdp(void *c, uint32_t o) { auto *m = static_cast<MockRegs *>(c); return m->mdp[o]; }
void     mWrMdp(void *c, uint32_t o, uint32_t v) { static_cast<MockRegs *>(c)->mdp[o] = v; }
uint64_t mNow(void *c) { return ++static_cast<MockRegs *>(c)->ticks; }
uint32_t mHbb(void *c) { return static_cast<MockRegs *>(c)->hbb; }
void     mBar(void *c) { ++static_cast<MockRegs *>(c)->barriers; }

static void resetCounters() {
    gDpu9.presents = 0u;
    gDpu9.fastFlips = 0u;
    gDpu9.fullPrograms = 0u;
    gDpu9.latches = 0u;
    gDpu9.ubwcFlips = 0u;
}

} // namespace

int main() {
    const NativeDpuBackendOps *ops = nuwa_dpu9_backend_ops();
    assert(nativeDpuBackendOpsValid(ops));
    assert((ops->capabilities & native_dpu::kCapVfpDcs) == 0u);
    assert(ops->scheduleVfpDcs == nullptr);
    assert(ops->querySurfaceFences == nullptr);

    // =========================================================================
    // A. Real nuwa hardware 2-LM boot geometry: logical 1320x2934 -> panel 1440x3200
    //    VIG0: 660x2934 @ (0,0) -> 720x3200; VIG1: 660x2934 @ (660,0) -> 720x3200
    // =========================================================================
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40030001u;
        const uint32_t v0 = sm8550_dpu9::vigBase(0u);
        const uint32_t v1 = sm8550_dpu9::vigBase(1u);
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcSize] = 0x0b760294u; // 660x2934
        mock.mdp[v0 + sm8550_dpu9::kSsppOutSize] = 0x0c8002d0u; // 720x3200
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcXy]   = 0x00000000u;
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        mock.mdp[v0 + sm8550_dpu9::kSsppQseed4OpMode] = 0xdeadbeefu; // sentinel: must be preserved!
        mock.mdp[v1 + sm8550_dpu9::kSsppSrcSize] = 0x0b760294u; // 660x2934
        mock.mdp[v1 + sm8550_dpu9::kSsppOutSize] = 0x0c8002d0u; // 720x3200
        mock.mdp[v1 + sm8550_dpu9::kSsppSrcXy]   = 0x00000294u; // x=660
        mock.mdp[v1 + sm8550_dpu9::kSsppQseed4OpMode] = 0xcafebabeu;

        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 1320u, 2934u, 120u));
        assert(gDpu9.topo.mixers == 2u);
        assert(gDpu9.topo.width == 1440u && gDpu9.topo.height == 3200u);
        assert(gDpu9.topo.sliceWidth() == 720u);
        assert(gDpu9.liveSplit2Lm && gDpu9.preservedBoot2Lm);
        assert(native_dpu9_stats[7] == 0x102);
        assert(native_dpu_ubwc_ready());
        assert(mock.mdss[kMdssUbwcStaticReg] == (6u | (1u << 3) | (2u << 4) | (1u << 12)));
        assert(mock.mdss[kMdssUbwcCtrl2Reg] == 2u);
        assert(mock.mdss[kMdssUbwcPredModeReg] == 1u);

        // First fullscreen linear BGRA frame preserves bootloader's 2-LM QSEED4 scaler and updates BOTH VIG0+VIG1.
        native_dpu::LayerDesc fs{};
        fs.active = true;
        fs.mrEligible = true;
        fs.format = native_dpu::kFmtBgra8;
        fs.stride = 1320u * 4u;
        fs.iova = 0x28000000u;
        fs.geom = {0, 0, 1320, 2934, 0, 0, 1320, 2934};
        fs.surface = {0x900000000ull, 0x900800000ull, 0x901000000ull, 0x28000000u, 3850u, 1u};

        uint64_t hint = 0u, confirm = 0u;
        assert(ops->canScanout(ops->context, &fs, 1u));
        assert(ops->present(ops->context, &fs, 1u, false, &hint));
        assert(gDpu9.fastFlips == 1u && gDpu9.fullPrograms == 0u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrc0Addr] == 0x28000000u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrc0Addr] == 0x28000000u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcYstride0] == 1320u * 4u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcYstride0] == 1320u * 4u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppQseed4OpMode] == 0xdeadbeefu);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppQseed4OpMode] == 0xcafebabeu);
        assert(mock.mdp[sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush] == 0x3u);
        assert(gDpu9.pendingFlushMask == 0x3u);
        assert(!ops->pollLatched(ops->context, &confirm));
        mock.mdp[sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush] = 0u;
        assert(ops->pollLatched(ops->context, &confirm));
        assert(gDpu9.latches == 1u);

        // Second fullscreen frame fast-flips BOTH VIG0 and VIG1.
        fs.iova = 0x2c000000u;
        assert(ops->present(ops->context, &fs, 1u, true, &hint));
        assert(gDpu9.fastFlips == 2u && gDpu9.fullPrograms == 0u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrc0Addr] == 0x2c000000u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrc0Addr] == 0x2c000000u);

        // Full 2-LM reprogram for NV12 video splits across VIG0 (0..720) and VIG1 (720..1440) and flushes LM0+LM1.
        native_dpu::LayerDesc vid{};
        vid.active = true;
        vid.format = native_dpu::kFmtNv12Video;
        vid.iova = 0x20000000u;
        vid.geom = {0, 0, 1920, 1080, 0, 0, 1320, 2934};
        vid.video = {0u, 1920u * 1088u, 1920u, 1920u, 1920u * 1088u * 3u / 2u, 709u, false, false, 0u};
        vid.surface = {0x910000000ull, 0x910100000ull, 0x910200000ull, 0x20000000u, 768u, 2u};
        assert(ops->canScanout(ops->context, &vid, 1u));
        assert(ops->present(ops->context, &vid, 1u, false, &hint));
        assert(!gDpu9.preservedBoot2Lm && gDpu9.fullPrograms == 1u);
        assert((gDpu9.pendingFlushMask & (kCtlFlushLm0 | kCtlFlushLm1)) == (kCtlFlushLm0 | kCtlFlushLm1));
        assert((gDpu9.pendingFlushMask & 0x3u) == 0x3u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppOutSize] == ((3200u << 16) | 720u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppOutSize] == ((3200u << 16) | 720u));
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppOutXy] == 0u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppOutXy] == 0u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcSize] == ((1080u << 16) | 960u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcSize] == ((1080u << 16) | 960u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcXy] == 960u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppCsc10Offset] == 3u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppCsc10Offset] == 3u);

        // Blank in 2-LM flushes BOTH LM0 and LM1.
        assert(ops->blank(ops->context, true));
        assert((gDpu9.pendingFlushMask & (kCtlFlushLm0 | kCtlFlushLm1)) == (kCtlFlushLm0 | kCtlFlushLm1));
        ops->stop(ops->context);
        assert(!gDpu9.started && !gDpu9.liveSplit2Lm && !native_dpu_ubwc_ready());
    }

    // =========================================================================
    // B. Native 2-LM 1440x3200 UBWC 4.0 + linear return + registry hooks + bk36 guard
    // =========================================================================
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40000000u;
        mock.hbb = 16u;
        const uint32_t v0 = sm8550_dpu9::vigBase(0u);
        const uint32_t v1 = sm8550_dpu9::vigBase(1u);
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 1440u, 3200u, 120u));
        assert(gDpu9.topo.mixers == 2u && gDpu9.topo.sliceWidth() == 720u);
        assert(mock.mdss[kMdssUbwcStaticReg] == 0x103eu);
        assert(mock.mdss[kMdssUbwcCtrl2Reg] == 2u);
        assert(mock.mdss[kMdssUbwcPredModeReg] == 1u);

        native_dpu::LayerDesc ubwcLayer{};
        ubwcLayer.active = true;
        ubwcLayer.format = native_dpu::kFmtBgra8;
        ubwcLayer.stride = 5888u;
        ubwcLayer.iova = 0x30000000u;
        ubwcLayer.geom = {0, 0, 1440, 3200, 0, 0, 1440, 3200};
        ubwcLayer.ubwc = {true, 102400u, 5888u, 128u, 102400u + 5888u * 3200u};
        ubwcLayer.surface = {0x920000000ull, 0x920800000ull, 0x921000000ull, 0x30000000u, 4620u, 4u};
        uint64_t hint = 0u, confirm = 0u;
        assert(ops->canScanout(ops->context, &ubwcLayer, 1u));
        assert(ops->present(ops->context, &ubwcLayer, 1u, false, &hint));
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrc0Addr] == 0x30000000u + 102400u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrc0Addr] == 0x30000000u + 102400u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrc2Addr] == 0x30000000u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrc2Addr] == 0x30000000u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcSize] == ((3200u << 16) | 720u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcSize] == ((3200u << 16) | 720u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcXy] == 720u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcFormat] == 0x800237ffu);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcUnpackPat] == 0x03010002u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppUbwcStaticCtrl] == (1u << 30));
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppFetchConfig] == (0x87u | (3u << 18))); // hbb=16 -> 3
        assert(native_dpu9_ubwc_diag[5] == 1u);

        // Return to linear clears UBWC state on BOTH VIG0 and VIG1.
        native_dpu::LayerDesc lin{};
        lin.active = true;
        lin.mrEligible = true;
        lin.format = native_dpu::kFmtBgra8;
        lin.stride = 1440u * 4u;
        lin.iova = 0x10000000u;
        lin.geom = {0, 0, 1440, 3200, 0, 0, 1440, 3200};
        lin.surface = {0x900000000ull, 0x900800000ull, 0x901000000ull, 0x10000000u, 4500u, 5u};
        assert(ops->present(ops->context, &lin, 1u, false, &hint));
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppUbwcStaticCtrl] == 0u);
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppUbwcStaticCtrl] == 0u);
        assert((mock.mdp[v0 + sm8550_dpu9::kSsppSrcOpMode] & kMdpOpBwcEn) == 0u);
        assert((mock.mdp[v1 + sm8550_dpu9::kSsppSrcOpMode] & kMdpOpBwcEn) == 0u);

        // Regression guard for bk36 flicker: pendingFlushMask==0 must NOT fake immediate latch when CTL_FLUSH!=0.
        gDpu9.pendingFlushMask = 0u;
        mock.mdp[sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush] = 0x3u;
        assert(!ops->pollLatched(ops->context, &confirm));
        mock.mdp[sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush] = 0x0u;
        assert(ops->pollLatched(ops->context, &confirm));
        assert(ops->setRefreshRate(ops->context, 120u) && ops->getRefreshRate(ops->context) == 120u);
        assert(!ops->setRefreshRate(ops->context, 75u));
        ops->stop(ops->context);
    }

    // =========================================================================
    // C. Narrow 1-LM fallback (width=720, VIG1 unused)
    // =========================================================================
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40030001u;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 720u, 1600u, 120u));
        assert(gDpu9.topo.mixers == 1u && gDpu9.topo.sliceWidth() == 720u);
        assert(native_dpu9_stats[7] == 0x1);
        native_dpu::LayerDesc narrow{};
        narrow.active = true;
        narrow.mrEligible = true;
        narrow.format = native_dpu::kFmtBgra8;
        narrow.stride = 720u * 4u;
        narrow.iova = 0x11000000u;
        narrow.geom = {0, 0, 720, 1600, 0, 0, 720, 1600};
        narrow.surface = {0x930000000ull, 0x930100000ull, 0x930200000ull, 0x11000000u, 1200u, 6u};
        uint64_t hint = 0u;
        assert(ops->present(ops->context, &narrow, 1u, false, &hint));
        assert((gDpu9.pendingFlushMask & kCtlFlushLm0) == kCtlFlushLm0);
        assert((gDpu9.pendingFlushMask & kCtlFlushLm1) == 0u);
        ops->stop(ops->context);
    }

    // D. UBWC surface/companion registry hooks
    native_dpu_set_scanout_slot(0u, 0x930000000ull);
    assert(native_adreno_is_dpu_scanout_surface(0x930000000ull));
    assert(!native_adreno_is_dpu_scanout_surface(0x940000000ull));
    assert(native_adreno_note_ubwc_surface(0x930000000ull, 102400u + 5888u * 3200u, 102400u, 5888u, 128u));
    void *compOut = nullptr;
    uint32_t uTotal = 0, uOff = 0, uPitch = 0, uFlag = 0;
    assert(native_dpu_retain_ubwc_companion(0x930000000ull, &compOut, &uTotal, &uOff, &uPitch, &uFlag));
    assert(compOut == nullptr && uTotal == 102400u + 5888u * 3200u && uOff == 102400u && uPitch == 5888u && uFlag == 128u);
    assert(native_dpu_ubwc_companion_matches(0x930000000ull, nullptr, true));
    native_adreno_clear_ubwc_surface(0x930000000ull);
    assert(native_dpu_ubwc_companion_matches(0x930000000ull, nullptr, false));

    // E. 2-LM linear QSEED4 scaled (1320x2934 -> 1440x3200) must set kMdpOpPeOverride and SW_PIX_EXT.
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40030001u;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 1320u, 2934u, 120u));
        gDpu9.topo = {1440u, 3200u, 2u};
        gDpu9.liveSplit2Lm = true;
        gDpu9.preservedBoot2Lm = false;
        native_dpu::LayerDesc linScaled{};
        linScaled.active = true;
        linScaled.mrEligible = false;
        linScaled.format = native_dpu::kFmtBgra8;
        linScaled.stride = 1320u * 4u;
        linScaled.iova = 0x24000000u;
        linScaled.geom = {0, 0, 1320, 2934, 0, 0, 1320, 2934};
        linScaled.surface = {0x940000000ull, 0x940100000ull, 0x940200000ull, 0x24000000u, 3800u, 7u};
        uint64_t hint = 0u;
        assert(ops->present(ops->context, &linScaled, 1u, false, &hint));
        const uint32_t expectHalfReq = (2934u << 16) | 660u;
        for (uint32_t pipe = 0; pipe < 2u; ++pipe) {
            const uint32_t base = sm8550_dpu9::vigBase(pipe);
            assert((mock.mdp[base + sm8550_dpu9::kSsppSrcOpMode] & kMdpOpPeOverride) == kMdpOpPeOverride);
            assert((mock.mdp[base + sm8550_dpu9::kSsppSrcOpMode] & kMdpOpBwcEn) == 0u);
            assert(mock.mdp[base + kSsppSwPixExtC0Req] == expectHalfReq);
            assert(mock.mdp[base + kSsppSwPixExtC1Req] == expectHalfReq);
            assert(mock.mdp[base + kSsppSwPixExtC3Req] == expectHalfReq);
        }
        ops->stop(ops->context);
    }

    // F. 2-LM UBWC 4.0 alignment guard & kSsppSrcImgSize check:
    // - Non-16px-aligned 1284x2856 -> 1440x3200 (642 px/slice) must be rejected cleanly (avoids fsr=0x402 / uerr=3).
    // - 16px-aligned 1440x3200 (720 px/slice) must be accepted with kSsppSrcImgSize written.
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40030001u;
        const uint32_t v0 = sm8550_dpu9::vigBase(0u);
        const uint32_t v1 = sm8550_dpu9::vigBase(1u);
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[v0 + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 1284u, 2856u, 120u));
        gDpu9.topo = {1440u, 3200u, 2u};
        gDpu9.liveSplit2Lm = true;
        gDpu9.preservedBoot2Lm = false;
        native_dpu::LayerDesc ubwcUnaligned{};
        ubwcUnaligned.active = true;
        ubwcUnaligned.format = native_dpu::kFmtBgra8;
        ubwcUnaligned.stride = 5376u;
        ubwcUnaligned.iova = 0x30000000u;
        ubwcUnaligned.geom = {0, 0, 1284, 2856, 0, 0, 1440, 3200};
        ubwcUnaligned.ubwc = {true, 102400u, 5376u, 128u, 102400u + 5376u * 2856u};
        ubwcUnaligned.surface = {0x950000000ull, 0x950800000ull, 0x951000000ull, 0x30000000u, 4200u, 8u};
        assert(!ops->canScanout(ops->context, &ubwcUnaligned, 1u));
        assert(native_adreno_note_ubwc_surface(0x950000000ull, 102400u + 5376u * 2856u, 102400u, 5376u, 128u));
        void *compTmp = nullptr;
        assert(!native_dpu_retain_ubwc_companion(0x950000000ull, &compTmp, nullptr, nullptr, nullptr, nullptr));
        native_adreno_clear_ubwc_surface(0x950000000ull);
        ops->stop(ops->context);

        assert(ops->start(ops->context, 1440u, 3200u, 120u));
        gDpu9.topo = {1440u, 3200u, 2u};
        gDpu9.liveSplit2Lm = true;
        gDpu9.preservedBoot2Lm = false;
        native_dpu::LayerDesc ubwcAligned{};
        ubwcAligned.active = true;
        ubwcAligned.format = native_dpu::kFmtBgra8;
        ubwcAligned.stride = 5888u;
        ubwcAligned.iova = 0x30000000u;
        ubwcAligned.geom = {0, 0, 1440, 3200, 0, 0, 1440, 3200};
        ubwcAligned.ubwc = {true, 102400u, 5888u, 128u, 102400u + 5888u * 3200u};
        ubwcAligned.surface = {0x960000000ull, 0x960800000ull, 0x961000000ull, 0x30000000u, 4620u, 9u};
        uint64_t hint = 0u;
        assert(ops->canScanout(ops->context, &ubwcAligned, 1u));
        assert(ops->present(ops->context, &ubwcAligned, 1u, false, &hint));
        assert(native_dpu9_ubwc_diag[5] == 1u);
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcImgSize] == ((3200u << 16) | 1440u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcImgSize] == ((3200u << 16) | 1440u));
        assert(mock.mdp[v0 + sm8550_dpu9::kSsppSrcSize] == ((3200u << 16) | 720u));
        assert(mock.mdp[v1 + sm8550_dpu9::kSsppSrcSize] == ((3200u << 16) | 720u));
        ops->stop(ops->context);
    }

    // Regression check (#63 P1-2): ext[4] must be written to CTL_LAYER_EXT4 (0x00b8), never EXT3 (0x00b0).
    {
        MockRegs mock;
        resetCounters();
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        gDpu9.topo = {1440u, 3200u, 2u};
        sm8550_dpu9::rm::Plan extPlan{};
        extPlan.count = 1u;
        extPlan.items[0].pipe = 8u; // DMA4 -> encodes into ext[4]
        extPlan.items[0].rect = 0u;
        extPlan.items[0].slice = 0u;
        extPlan.items[0].stage = 1u;
        const uint32_t ctl = sm8550_dpu9::ctlBase(0u);
        mock.mdp[ctl + sm8550_dpu9::kCtlLayerExt3] = 0xdeadbeefu;
        mock.mdp[ctl + kCtlLayerExt4] = 0u;
        programCtl0Mixers(gDpu9, extPlan, false);
        assert(mock.mdp[ctl + sm8550_dpu9::kCtlLayerExt3] == 0xdeadbeefu);
        assert(mock.mdp[ctl + kCtlLayerExt4] == 1u);
    }

    // Regression check (#7): dpu9Present() reuses validated Plan from dpu9CanScanout(),
    // invalidates on geometry change or blank.
    {
        MockRegs mock;
        resetCounters();
        mock.mdss[kMdssUbwcDecHwVer] = 0x40030001u;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcFormat] = 0x237ffu;
        mock.mdp[sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcUnpackPat] = 0x03020001u;
        gDpu9.io = {&mock, mRdMdss, mWrMdss, mRdMdp, mWrMdp, mNow, mHbb, mBar};
        assert(ops->start(ops->context, 720u, 1600u, 120u));
        native_dpu::LayerDesc lay{};
        lay.active = true;
        lay.mrEligible = true;
        lay.format = native_dpu::kFmtBgra8;
        lay.stride = 720u * 4u;
        lay.iova = 0x12000000u;
        lay.geom = {0, 0, 720, 1600, 0, 0, 720, 1600};
        lay.surface = {0x940000000ull, 0ull, 0ull, 0x12000000u, 1200u, 1u};
        const uint64_t hits0 = gDpu9.planCacheHits;
        assert(ops->canScanout(ops->context, &lay, 1u));
        lay.iova = 0x13000000u; // address change still reuses validated Plan
        uint64_t hint = 0u;
        assert(ops->present(ops->context, &lay, 1u, false, &hint));
        assert(gDpu9.planCacheHits == hits0 + 1u);
        assert(ops->blank(ops->context, true));
        assert(!gDpu9.canScanoutCache.valid);
        ops->stop(ops->context);
    }

    std::printf("PASS: NuwaDpu9Backend host test (2-LM boot 1320x2934->1440x3200 preserve + NV12 split + UBWC 4.0 2-LM + 1-LM fallback + bk36 guard + linear PE_OVERRIDE + UBWC pre-mapped panel rect + EXT4 fix + Plan cache)\n");
    return 0;
}
