// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 DPU 9.0 Display Backend for Xiaomi 13 Pro (nuwa, Samsung E6 m2_38_0c_0a_dsc_cmd 1440x3200).
//
// Registers with GopFramebuffer's NativeDpuBackend.h interface and uses the shared
// SM8550 DPU 9.0 kit (Sm8550Dpu9Catalog/Planes/Color/Sync.h) to provide:
//   - 2-LM (1440x3200, 720x3200/LM, VIG0+VIG1, DSC 1.2 720x25, splash 0xb8000000, command-mode 120Hz)
//   - Multi-layer SSPP allocation (VIG0..3 + DMA0..5) and SmartDMA v2.5 Multi-Rect
//   - QSEED4 v3.2 scaling, NV12/P010 CSC10, 10-bit l10r, FP16 RGhA
//   - UBWC 4.0 (MDSS+0x58 readback + FDT highest_bank_bit) and per-pipe error counters
//   - Same-layout FetchLayout fast-flip (address + CTL_FLUSH only)
//   - DSPP PCC/GC/IGC/Dither helpers and GPU<->DPU scanout sync (RecoveryDrain,
//     ProofCache, ScanoutWaitCoordinator, DeferredFenceQuery)
//
// Command-mode DSC panel: omits NT36532E video-mode VFP DCS scheduling (kCapVfpDcs).
// All MMIO mappings align down to PAGE_SIZE so this driver works identically on
// 16 KiB CPU + 4 KiB GPU hybrid kernels and 4 KiB CPU kernels.

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "NativeDpuBackend.h"
#include "dpu/Sm8550Dpu9Catalog.h"
#include "dpu/Sm8550Dpu9Planes.h"
#include "dpu/Sm8550Dpu9Color.h"
#include "dpu/Sm8550Dpu9Sync.h"

#ifndef NUWA_DPU9_HOST_TEST
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSharedPtr.h>
#include <mach/mach_time.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#endif

namespace {

constexpr uint32_t kNuwaPanelWidth  = 1440u;
constexpr uint32_t kNuwaPanelHeight = 3200u;
constexpr uint8_t  kNuwaPanelMixers = 2u;
constexpr uint32_t kNuwaDscSliceW   = 720u;
constexpr uint32_t kNuwaDscSliceH   = 25u;
constexpr uint64_t kNuwaSplashBase  = 0xb8000000ull;
constexpr uint32_t kNuwaDefaultHz   = 120u;

// SM8550 DPU 9.0 / MDSS UBWC 4.0 register offsets & bitfields (aligned with
// ianchb/sm8550-mainline: drivers/gpu/drm/msm/registers/display/mdss.xml,
// drivers/gpu/drm/msm/msm_mdss.c, include/linux/soc/qcom/ubwc.h,
// drivers/soc/qcom/ubwc_config.c, drivers/gpu/drm/msm/disp/dpu1/dpu_hw_sspp.c).
constexpr uint32_t kMdssUbwcDecHwVer     = 0x0058u;
constexpr uint32_t kMdssUbwcStaticReg    = 0x0144u;
constexpr uint32_t kMdssUbwcCtrl2Reg     = 0x0150u;
constexpr uint32_t kMdssUbwcPredModeReg  = 0x0154u;
constexpr uint32_t kSsppSwPixExtC0Lr     = 0x0100u;
constexpr uint32_t kSsppSwPixExtC0Tb     = 0x0104u;
constexpr uint32_t kSsppSwPixExtC0Req    = 0x0108u;
constexpr uint32_t kSsppSwPixExtC1Lr     = 0x0110u;
constexpr uint32_t kSsppSwPixExtC1Tb     = 0x0114u;
constexpr uint32_t kSsppSwPixExtC1Req    = 0x0118u;
constexpr uint32_t kSsppSwPixExtC3Lr     = 0x0120u;
constexpr uint32_t kSsppSwPixExtC3Tb     = 0x0124u;
constexpr uint32_t kSsppSwPixExtC3Req    = 0x0128u;
constexpr uint32_t kDpuFetchCfgReset     = 0x00000087u;
constexpr uint32_t kMdpOpBwcEn           = 1u << 0;
constexpr uint32_t kMdpOpPeOverride      = 1u << 31;
constexpr uint32_t kUbwcFetchMode        = 2u << 30;
constexpr uint32_t kUbwcBgraUnpackWzyx   = 0x03010002u;
constexpr uint32_t kUbwcStaticCtrlRgb40  = 1u << 30;
constexpr uint32_t kUbwcErrClearBit      = 1u << 31;

// Mainline msm_mdss_6x_setup_ubwc() encoding for MDSS_UBWC_STATIC (0x144).
constexpr uint32_t encodeMainlineMdssUbwcStatic(uint32_t swizzle, uint32_t hbb,
                                                bool bankSpread, bool macrotile) {
    const uint32_t hbbEnc = (hbb >= 13u && hbb <= 20u) ? (hbb - 13u) : 3u;
    return (swizzle & 0x7u) |
           (bankSpread ? (1u << 3) : 0u) |
           ((hbbEnc & 0x7u) << 4) |
           (macrotile ? (1u << 12) : 0u);
}

// Mainline qcom_ubwc_version_tag() encoding for MDSS_UBWC_CTRL_2 (0x150).
// SM8550 uses UBWC 4.0 encoding (ubwc_config.c: ubwc_4_0_hbb16 -> tag 2),
// even though MDSS_UBWC_DEC_HW_VERSION reports a 4.3-capable decoder (0x40030001).
constexpr uint32_t mainlineUbwcCtrl2Tag(uint32_t decHwVer) {
    (void)decHwVer;
    return 2u; // UBWC 4.0
}

// Mainline dpu_hw_sspp.c SSPP_FETCH_CONFIG (0x48) encoding for UBWC fetch.
constexpr uint32_t encodeMainlineFetchConfig(uint32_t hbb) {
    const uint32_t hbbEnc = (hbb >= 13u && hbb <= 20u) ? (hbb - 13u) : 3u;
    return kDpuFetchCfgReset | (hbbEnc << 18);
}

extern "C" void syncUbwcDiag(void);
constexpr uint32_t kSsppRec1SrcSize   = 0x0160u;
constexpr uint32_t kSsppRec1OutSize   = 0x0164u;
constexpr uint32_t kSsppRec1SrcXy     = 0x0168u;
constexpr uint32_t kSsppRec1OutXy     = 0x016cu;
constexpr uint32_t kSsppMultirectOp   = 0x0158u;

// CTL_LAYER_EXT4 base offset (aligned with Linux dpu_hw_ctl.c for SM8550 DPU 9.0).
// LM0..LM4 sit at 0x00b8 + s * 4; LM5 sits at 0x00e8.
constexpr uint32_t kCtlLayerExt4      = 0x00b8u;
constexpr uint32_t kCtlLayerExt4Lm5   = 0x00e8u;

// CTL flush bits for Layer Mixers 0..1.
// Note: BIT(31) in CTL_FLUSH is the CTL_INTF_FLUSH summary bit in DPU 9.0
// (dpu_hw_ctl.c); it only clears once CTL_INTF_FLUSH is also written and cleared.
// Setting it without programming CTL_INTF_FLUSH keeps CTL_FLUSH & pendingFlushMask
// permanently non-zero, forcing every direct flip into the 50 ms latch timeout (20 FPS).
constexpr uint32_t kCtlFlushLm0       = 1u << 6;
constexpr uint32_t kCtlFlushLm1       = 1u << 7;

// MMIO abstraction (real IODeviceMemory in kernel, mock register bank in host tests).
struct MmioOps {
    void *cookie;
    uint32_t (*rdMdss)(void *cookie, uint32_t off);
    void     (*wrMdss)(void *cookie, uint32_t off, uint32_t val);
    uint32_t (*rdMdp)(void *cookie, uint32_t off);
    void     (*wrMdp)(void *cookie, uint32_t off, uint32_t val);
    uint64_t (*nowAbs)(void *cookie);
    uint32_t (*fdtHbb)(void *cookie);
    void     (*barrier)(void *cookie);
};

#ifndef NUWA_DPU9_HOST_TEST
struct MmioRegion {
    OSSharedPtr<IOMemoryMap> map;
    volatile uint8_t *va = nullptr;

    bool mapPhys(uint64_t phys, uint64_t bytes) {
        const uint64_t pageMask = uint64_t(PAGE_SIZE) - 1u;
        const uint64_t offset = phys & pageMask;
        const uint64_t span = (bytes + offset + pageMask) & ~pageMask;
        IODeviceMemory *mem = IODeviceMemory::withRange(phys - offset, span);
        if (!mem) return false;
        map = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
        mem->release();
        va = map ? reinterpret_cast<volatile uint8_t *>(map->getVirtualAddress() + offset) : nullptr;
        return va != nullptr;
    }

    void unmap() {
        map.reset();
        va = nullptr;
    }

    uint32_t rd32(uint32_t off) const {
        return va ? *reinterpret_cast<const volatile uint32_t *>(va + off) : 0u;
    }

    void wr32(uint32_t off, uint32_t val) const {
        if (va) *reinterpret_cast<volatile uint32_t *>(va + off) = val;
    }
};

struct KernelMmio {
    MmioRegion mdss;
    MmioRegion mdp;

    bool mapAll() {
        return mdss.mapPhys(sm8550_dpu9::kMdssPhysBase, sm8550_dpu9::kMdssRegionSize) &&
               mdp.mapPhys(sm8550_dpu9::kMdpPhysBase, sm8550_dpu9::kMdpRegionSize);
    }

    void unmapAll() {
        mdp.unmap();
        mdss.unmap();
    }
};

KernelMmio gKernelMmio;

uint32_t kRdMdss(void *c, uint32_t off) { return static_cast<KernelMmio *>(c)->mdss.rd32(off); }
void     kWrMdss(void *c, uint32_t off, uint32_t v) { static_cast<KernelMmio *>(c)->mdss.wr32(off, v); }
uint32_t kRdMdp(void *c, uint32_t off) { return static_cast<KernelMmio *>(c)->mdp.rd32(off); }
void     kWrMdp(void *c, uint32_t off, uint32_t v) { static_cast<KernelMmio *>(c)->mdp.wr32(off, v); }
uint64_t kNowAbs(void *) { return mach_absolute_time(); }
void     kBarrier(void *) { __asm__ volatile("dsb sy" ::: "memory"); }

uint32_t kFdtHbb(void *) {
    static const char *const kPaths[] = {
        "/soc@0/display-subsystem@ae00000",
        "/soc/display-subsystem@ae00000",
        "/chosen",
    };
    for (const char *path : kPaths) {
        IORegistryEntry *entry = IORegistryEntry::fromPath(path, gIODTPlane);
        if (!entry) continue;
        OSData *prop = OSDynamicCast(OSData, entry->getProperty("qcom,highest-bank-bit"));
        if (!prop) prop = OSDynamicCast(OSData, entry->getProperty("highest-bank-bit"));
        uint32_t hbb = 0u;
        if (prop && prop->getLength() == 4u) {
            memcpy(&hbb, prop->getBytesNoCopy(), 4u);
            // FDT cells are big-endian if raw; handle both little and big endian values in 14..16.
            if (hbb < 14u || hbb > 16u) {
                const uint32_t swapped = __builtin_bswap32(hbb);
                if (swapped >= 14u && swapped <= 16u) hbb = swapped;
            }
        }
        entry->release();
        if (hbb >= 14u && hbb <= 16u) return hbb;
    }
    return 0u;
}
#endif

struct Dpu9State {
    MmioOps io{};
    sm8550_dpu9::PanelTopology topo{kNuwaPanelWidth, kNuwaPanelHeight, kNuwaPanelMixers};
    sm8550_dpu9::UbwcConfig ubwc{};
    sm8550_dpu9::UbwcErrorCounters ubwcErrors{};
    sm8550_dpu9::RecoveryDrain recoveryDrain{};
    sm8550_dpu9::ProofCache proofCache{};
    sm8550_dpu9::ScanoutWaitCoordinator waitCoord{};
    sm8550_dpu9::DeferredFenceQuery deferredFence{};

    bool started = false;
    bool blanked = false;
    bool hasLayout = false;
    bool ubwcReady = false;
    bool liveSplit2Lm = false;
    bool preservedBoot2Lm = false;
    uint32_t fbWidth = kNuwaPanelWidth;
    uint32_t fbHeight = kNuwaPanelHeight;
    uint32_t liveVig0SrcSize = 0u;
    uint32_t liveVig0OutSize = 0u;
    uint32_t liveVig1SrcSize = 0u;
    uint32_t liveVig1OutSize = 0u;
    uint32_t liveVig1SrcXy = 0u;
    uint32_t ubwcPipeMask = 0u;
    uint32_t ubwcDecVer = 0u;
    uint32_t ubwcMdss144 = 0u;
    uint32_t ubwcCtrl2 = 0u;
    uint32_t ubwcPred = 0u;
    uint32_t refreshHz = kNuwaDefaultHz;
    uint32_t defaultBgraFmt = 0x237ffu;
    uint32_t defaultBgraPat = 0x03020001u;
    uint32_t pendingFlushMask = 0u;
    uint64_t splashBase = kNuwaSplashBase;
    uint32_t dscSliceW = kNuwaDscSliceW;
    uint32_t dscSliceH = kNuwaDscSliceH;

    native_dpu::FetchLayout lastLayout{};
    sm8550_dpu9::rm::Plan lastPlan{};
    native_dpu::SurfaceKey liveKeys[native_dpu::kMaxLayers]{};
    uint32_t liveKeyCount = 0u;
    native_dpu::SurfaceKey stagedKeys[native_dpu::kMaxLayers]{};
    uint32_t stagedKeyCount = 0u;

    // Telemetry counters for diagnostics.
    uint32_t presents = 0u;
    uint32_t fastFlips = 0u;
    uint32_t fullPrograms = 0u;
    uint32_t latches = 0u;
    uint32_t ubwcFlips = 0u;
    uint32_t topoGen = 1u;
    uint64_t planCacheHits = 0u;
    struct CanScanoutCache {
        bool valid = false;
        uint32_t topoGen = 0u;
        uint32_t layerCount = 0u;
        native_dpu::FetchLayout layout{};
        bool mrEligible[native_dpu::kMaxLayers]{};
        native_dpu::LayerDesc mapped[native_dpu::kMaxLayers]{};
        sm8550_dpu9::rm::Plan plan{};
    } canScanoutCache{};
};

Dpu9State gDpu9;

static void convertLayers(const native_dpu::LayerDesc *layers, uint32_t count,
                          bool active[sm8550_dpu9::kMaxLayers],
                          sm8550_dpu9::Geometry geom[sm8550_dpu9::kMaxLayers],
                          sm8550_dpu9::Video video[sm8550_dpu9::kMaxLayers],
                          sm8550_dpu9::UbwcSurface ubwc[sm8550_dpu9::kMaxLayers],
                          sm8550_dpu9::rm::LayerCaps caps[sm8550_dpu9::kMaxLayers]) {
    const uint32_t n = count < sm8550_dpu9::kMaxLayers ? count : sm8550_dpu9::kMaxLayers;
    for (uint32_t i = 0; i < sm8550_dpu9::kMaxLayers; ++i) {
        active[i] = false;
        geom[i] = {};
        video[i] = {};
        ubwc[i] = {};
        caps[i] = {false};
    }
    for (uint32_t i = 0; i < n; ++i) {
        const auto &L = layers[i];
        active[i] = L.active;
        if (!L.active) continue;
        geom[i] = {L.geom.sx, L.geom.sy, L.geom.sw, L.geom.sh,
                   L.geom.dx, L.geom.dy, L.geom.dw, L.geom.dh};
        video[i] = {L.video.yBase, L.video.uvBase, L.video.yPitch, L.video.uvPitch,
                    L.video.bytes, L.video.matrix, L.video.tenBit, L.video.fullRange, L.video.transfer};
        ubwc[i] = {L.ubwc.active, L.ubwc.pixelOffset, L.ubwc.pixelPitch, L.ubwc.flagPitch, L.ubwc.totalBytes};
        const bool isRgbSingle = !L.video.enabled() && L.format != native_dpu::kFmtRgba16f && !L.ubwc.active;
        caps[i] = {L.mrEligible && isRgbSingle && !geom[i].scaled()};
    }
}

static bool validateAndPlan(const Dpu9State &st, const native_dpu::LayerDesc *layers, uint32_t count,
                            sm8550_dpu9::rm::Plan &plan) {
    if (!layers || !count || count > native_dpu::kMaxLayers) return false;
    bool active[sm8550_dpu9::kMaxLayers];
    sm8550_dpu9::Geometry geom[sm8550_dpu9::kMaxLayers];
    sm8550_dpu9::Video video[sm8550_dpu9::kMaxLayers];
    sm8550_dpu9::UbwcSurface ubwc[sm8550_dpu9::kMaxLayers];
    sm8550_dpu9::rm::LayerCaps caps[sm8550_dpu9::kMaxLayers];
    convertLayers(layers, count, active, geom, video, ubwc, caps);

    for (uint32_t i = 0; i < count; ++i) {
        if (!layers[i].active) continue;
        const auto &L = layers[i];
        if (!L.iova) return false;
        if (L.video.enabled()) {
            if (!sm8550_dpu9::isVideoFourcc(L.format)) return false;
            sm8550_dpu9::Qseed4Config qcfg{};
            if (!sm8550_dpu9::computeQseed4Config(L.geom.sw, L.geom.sh, L.geom.dw, L.geom.dh, true, qcfg))
                return false;
        } else {
            sm8550_dpu9::PixelFormat pf{};
            if (!sm8550_dpu9::decodePixelFormat(L.format, 0u, st.defaultBgraFmt, st.defaultBgraPat, pf))
                return false;
            if (L.ubwc.active) {
                if (!sm8550_dpu9::ubwcCovers(L.ubwc.totalBytes, L.ubwc.pixelOffset, L.ubwc.pixelPitch,
                                             L.ubwc.flagPitch, uint64_t(L.geom.sx) + L.geom.sw,
                                             uint64_t(L.geom.sy) + L.geom.sh))
                    return false;
                if (st.topo.mixers > 1u && L.geom.dw > st.topo.sliceWidth()) {
                    const uint32_t sliceW = st.topo.sliceWidth();
                    const uint32_t s0 = L.geom.dx / sliceW;
                    const uint32_t s1 = (L.geom.dx + L.geom.dw - 1u) / sliceW;
                    for (uint32_t s = s0; s <= s1; ++s) {
                        const uint32_t lx0 = s * sliceW;
                        const uint32_t lx1 = lx0 + sliceW;
                        const uint32_t ox0 = (L.geom.dx > lx0) ? L.geom.dx : lx0;
                        const uint32_t ox1 = (L.geom.dx + L.geom.dw < lx1) ? (L.geom.dx + L.geom.dw) : lx1;
                        const uint32_t outW = ox1 - ox0;
                        const uint32_t srcRelX = L.geom.dw ? uint32_t((uint64_t(ox0 - L.geom.dx) * L.geom.sw) / L.geom.dw) : 0u;
                        const uint32_t srcW = L.geom.dw ? uint32_t((uint64_t(outW) * L.geom.sw) / L.geom.dw) : outW;
                        const uint32_t srcX = L.geom.sx + srcRelX;
                        if ((srcX & 15u) != 0u || (srcW & 15u) != 0u) {
                            return false;
                        }
                    }
                }
            } else if (!L.stride || L.stride < L.geom.sw * pf.bpp) {
                return false;
            }
            if (geom[i].scaled()) {
                sm8550_dpu9::Qseed4Config qcfg{};
                if (!sm8550_dpu9::computeQseed4Config(L.geom.sw, L.geom.sh, L.geom.dw, L.geom.dh, false, qcfg))
                    return false;
            }
        }
    }
    return sm8550_dpu9::rm::allocate(st.topo, active, geom, video, caps, true, true, plan);
}

static void programPipeAddresses(Dpu9State &st, const sm8550_dpu9::rm::Assign &a,
                                 const native_dpu::LayerDesc &L) {
    const uint32_t base = sm8550_dpu9::ssppBase(a.pipe);
    if (L.video.enabled()) {
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc0Addr, L.iova + L.video.yBase);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc1Addr, L.iova + L.video.uvBase);
    } else if (L.ubwc.active) {
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc0Addr, L.iova + L.ubwc.pixelOffset);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc1Addr, 0u);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc2Addr, L.iova);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc3Addr, 0u);
    } else {
        const uint32_t addrReg = (a.rect == 0u) ? sm8550_dpu9::kSsppSrc0Addr : sm8550_dpu9::kSsppSrc1Addr;
        st.io.wrMdp(st.io.cookie, base + addrReg, L.iova);
    }
}

static void programPipeFull(Dpu9State &st, const sm8550_dpu9::rm::Assign &a,
                            const native_dpu::LayerDesc &L) {
    const uint32_t base = sm8550_dpu9::ssppBase(a.pipe);
    const uint32_t sliceW = st.topo.sliceWidth();
    const uint32_t outW = uint32_t(a.ox1 - a.ox0);
    const uint32_t outH = uint32_t(a.oy1 - a.oy0);
    const uint32_t lmX = a.ox0 - uint32_t(a.slice) * sliceW;
    const uint32_t lmY = a.oy0;

    // Proportional source crop for multi-LM horizontal split.
    const uint32_t srcRelX = L.geom.dw ? uint32_t((uint64_t(a.ox0 - L.geom.dx) * L.geom.sw) / L.geom.dw) : 0u;
    const uint32_t srcW = L.geom.dw ? uint32_t((uint64_t(outW) * L.geom.sw) / L.geom.dw) : outW;
    const uint32_t srcH = L.geom.sh;
    const uint32_t srcX = L.geom.sx + srcRelX;
    const uint32_t srcY = L.geom.sy;

    if (a.rect == 0u) {
        const bool preserveBootGeom = st.liveSplit2Lm && !L.video.enabled() &&
                                      outW == sliceW && outH == st.topo.height;
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcSize,    (srcH << 16) | srcW);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcXy,      (srcY << 16) | srcX);
        if (!preserveBootGeom || L.ubwc.active) {
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcImgSize, (L.geom.sh << 16) | L.geom.sw);
        }
        if (!preserveBootGeom) {
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppOutSize,    (outH << 16) | outW);
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppOutXy,      (lmY << 16) | lmX);
        }

        uint32_t opMode = 0u;
        if (L.video.enabled()) {
            const sm8550_dpu9::Video v{L.video.yBase, L.video.uvBase, L.video.yPitch, L.video.uvPitch,
                                       L.video.bytes, L.video.matrix, L.video.tenBit, L.video.fullRange, L.video.transfer};
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride0, (v.uvPitch << 16) | v.yPitch);
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcFormat, sm8550_dpu9::encodeVideoSrcFormat(v));
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcUnpackPat, 0x03020001u);

            const auto csc = sm8550_dpu9::encodeCsc10Regs(v);
            st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppCsc10Offset, csc.opMode);
            for (unsigned j = 0; j < 5u; ++j)
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppCsc10CoeffBase + j * 4u, csc.coeff[j]);
        } else {
            sm8550_dpu9::PixelFormat pf{};
            (void)sm8550_dpu9::decodePixelFormat(L.format, 0u, st.defaultBgraFmt, st.defaultBgraPat, pf);
            const uint32_t pBit = 1u << a.pipe;
            if (L.ubwc.active) {
                // Mainline dpu_hw_sspp.c (UBWC 4.0 RGB + WZYX unpack).
                const uint32_t reqSize = (srcH << 16) | srcW;
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc0Addr, L.iova + L.ubwc.pixelOffset);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc1Addr, 0u);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc2Addr, L.iova);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc3Addr, 0u);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride0, L.ubwc.pixelPitch);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride1, L.ubwc.flagPitch);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcFormat, pf.srcFormat | kUbwcFetchMode);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcUnpackPat, kUbwcBgraUnpackWzyx);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppUbwcStaticCtrl, kUbwcStaticCtrlRgb40);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppFetchConfig,
                            encodeMainlineFetchConfig(st.ubwc.highestBankBit));
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Lr, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Tb, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Req, reqSize);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Lr, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Tb, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Req, reqSize);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Lr, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Tb, 0u);
                st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Req, reqSize);
                opMode |= kMdpOpBwcEn | kMdpOpPeOverride;
                st.ubwcPipeMask |= pBit;
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppUbwcErrorStatus, kUbwcErrClearBit);
            } else {
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcFormat, pf.srcFormat);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcUnpackPat, pf.unpackPattern);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride0, L.stride);
                if (srcW != outW || srcH != outH) {
                    // Match scalePipe(): QSEED4 scaling requires SW_PIX_EXT and MDSS_MDP_OP_PE_OVERRIDE.
                    const uint32_t reqSize = (srcH << 16) | srcW;
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Lr, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Tb, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC0Req, reqSize);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Lr, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Tb, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC1Req, reqSize);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Lr, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Tb, 0u);
                    st.io.wrMdp(st.io.cookie, base + kSsppSwPixExtC3Req, reqSize);
                    opMode |= kMdpOpPeOverride;
                }
                if (st.ubwcPipeMask & pBit) {
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc1Addr, 0u);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc2Addr, 0u);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc3Addr, 0u);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride1, 0u);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppUbwcStaticCtrl, 0u);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppFetchConfig, kDpuFetchCfgReset);
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppUbwcErrorStatus, kUbwcErrClearBit);
                    st.ubwcPipeMask &= ~pBit;
                }
            }
            if (pf.isFp16) {
                const auto srcTr = static_cast<sm8550_dpu9::Transfer>(L.transfer);
                const uint32_t fpOp = sm8550_dpu9::fp16OpMode(srcTr, sm8550_dpu9::Transfer::Sdr);
                st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppFp16Rec0Offset, fpOp);
            }
        }
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcOpMode, opMode);

        // QSEED4 v3.2 programming on VIG pipes (aligned with scalePipe / Linux scaler3).
        if (sm8550_dpu9::rm::isVig(a.pipe)) {
            sm8550_dpu9::Qseed4Config qcfg{};
            if (sm8550_dpu9::computeQseed4Config(srcW, srcH, outW, outH, L.video.enabled(), qcfg)) {
                const uint32_t sc = base + sm8550_dpu9::kSsppQseed4Offset;
                if (qcfg.enabled) {
                    const uint32_t sz = (srcH << 16) | srcW;
                    const uint32_t out = (outH << 16) | outW;
                    st.io.wrMdp(st.io.cookie, sc + 0x10u, qcfg.phaseStepX);
                    st.io.wrMdp(st.io.cookie, sc + 0x14u, qcfg.phaseStepY);
                    st.io.wrMdp(st.io.cookie, sc + 0x18u, qcfg.phaseStepX);
                    st.io.wrMdp(st.io.cookie, sc + 0x1cu, qcfg.phaseStepY);
                    // DPU 9.0 QSEED3Lite preload packing: X0=4, Y0=2, X1=4, Y1=2 (matches scalePipe).
                    st.io.wrMdp(st.io.cookie, sc + 0x20u, L.video.enabled() ? ((qcfg.preloadY << 16) | qcfg.preloadX) : 0x02040204u);
                    st.io.wrMdp(st.io.cookie, sc + 0x40u, sz);
                    st.io.wrMdp(st.io.cookie, sc + 0x44u, sz);
                    st.io.wrMdp(st.io.cookie, sc + 0x48u, out);
                    for (uint32_t ph = 0x90u; ph <= 0x9cu; ph += 4u)
                        st.io.wrMdp(st.io.cookie, sc + ph, 0u);
                }
                if (L.video.enabled()) {
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppQseed4OpMode, qcfg.opMode);
                } else {
                    const bool alpha = (st.io.rdMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcFormat) & (1u << 8)) != 0u;
                    const uint32_t scOp = qcfg.enabled
                        ? ((1u << 31) | (3u << 16) | (1u << 14) | 1u | (alpha ? ((1u << 29) | (1u << 10)) : 0u))
                        : 0u;
                    st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppQseed4OpMode, scOp);
                }
            }
        }
        // SmartDMA Multi-Rect mode control.
        const uint32_t mrCtl = (a.mrMode == sm8550_dpu9::rm::kParallel) ? 0x1u :
                               (a.mrMode == sm8550_dpu9::rm::kTimeMx)   ? 0x3u : 0x0u;
        st.io.wrMdp(st.io.cookie, base + kSsppMultirectOp, mrCtl);
    } else {
        // SmartDMA REC1 secondary rectangle.
        st.io.wrMdp(st.io.cookie, base + kSsppRec1SrcSize, (srcH << 16) | srcW);
        st.io.wrMdp(st.io.cookie, base + kSsppRec1SrcXy,   (srcY << 16) | srcX);
        st.io.wrMdp(st.io.cookie, base + kSsppRec1OutSize, (outH << 16) | outW);
        st.io.wrMdp(st.io.cookie, base + kSsppRec1OutXy,   (lmY << 16) | lmX);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride1, L.stride);
    }

    programPipeAddresses(st, a, L);
}

static void programCtl0Mixers(Dpu9State &st, const sm8550_dpu9::rm::Plan &plan, bool blank) {
    const uint32_t ctl = sm8550_dpu9::ctlBase(0u);
    uint32_t fetchActive = 0u;
    uint32_t flushMask = kCtlFlushLm0 | ((st.topo.mixers > 1u) ? kCtlFlushLm1 : 0u);

    for (unsigned s = 0; s < st.topo.mixers; ++s) {
        uint32_t ext[5] = {};
        if (!blank) {
            for (unsigned i = 0; i < plan.count; ++i) {
                const auto &a = plan.items[i];
                if (a.slice != s) continue;
                sm8550_dpu9::rm::encodeStage(a.pipe, a.rect, a.stage, ext);
                fetchActive |= sm8550_dpu9::rm::fetchActiveBit(a.pipe);
                flushMask |= sm8550_dpu9::rm::ctlFlushBit(a.pipe);
            }
        } else {
            uint32_t c0 = 0u, c1 = 0u;
            sm8550_dpu9::packBorderColor(0xff000000u, c0, c1);
            const uint32_t lm = sm8550_dpu9::lmBase(s);
            st.io.wrMdp(st.io.cookie, lm + sm8550_dpu9::kLmBorderColor0, c0);
            st.io.wrMdp(st.io.cookie, lm + sm8550_dpu9::kLmBorderColor1, c1);
        }
        st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlLayer0 + s * 4u,    ext[0]);
        st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlLayerExt0 + s * 4u, ext[1]);
        st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlLayerExt1 + s * 4u, ext[2]);
        st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlLayerExt2 + s * 4u, ext[3]);
        const uint32_t ext4Off = (s == 5u) ? kCtlLayerExt4Lm5 : (kCtlLayerExt4 + s * 4u);
        st.io.wrMdp(st.io.cookie, ctl + ext4Off, ext[4]);
    }

    st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlFetchPipeActive, fetchActive);
    st.io.barrier(st.io.cookie);
    st.io.wrMdp(st.io.cookie, ctl + sm8550_dpu9::kCtlFlush, flushMask);
    st.io.barrier(st.io.cookie);
    st.pendingFlushMask = flushMask;
}

static void programBoot2LmAddresses(Dpu9State &st, uint32_t iova, uint32_t stride) {
    static constexpr uint32_t kPipes[2] = {0u, 1u};
    for (uint32_t p : kPipes) {
        const uint32_t base = sm8550_dpu9::vigBase(p);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrc0Addr, iova);
        st.io.wrMdp(st.io.cookie, base + sm8550_dpu9::kSsppSrcYstride0, stride & 0xffffu);
    }
    st.io.barrier(st.io.cookie);
    st.io.wrMdp(st.io.cookie, sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush, 0x3u);
    st.io.barrier(st.io.cookie);
    st.pendingFlushMask = 0x3u;
}

static bool isFullscreenLinearBgra(const Dpu9State &st, const native_dpu::LayerDesc *layers, uint32_t count) {
    if (!layers || count != 1u || !layers[0].active) return false;
    const auto &L = layers[0];
    const uint32_t expectHalfSrc = st.liveSplit2Lm ? ((L.geom.sh << 16) | (L.geom.sw / 2u)) : ((L.geom.sh << 16) | L.geom.sw);
    return !L.video.enabled() && !L.ubwc.active && L.format == native_dpu::kFmtBgra8 &&
           L.iova != 0u && L.stride >= L.geom.sw * 4u &&
           L.geom.sx == 0u && L.geom.sy == 0u && L.geom.dx == 0u && L.geom.dy == 0u &&
           L.geom.sw == L.geom.dw && L.geom.sh == L.geom.dh &&
           L.geom.sw == st.fbWidth && L.geom.sh == st.fbHeight &&
           (!st.liveSplit2Lm || st.liveVig0SrcSize == expectHalfSrc);
}

static void mapLayersToPanel(const Dpu9State &st, const native_dpu::LayerDesc *in, uint32_t count,
                             native_dpu::LayerDesc out[native_dpu::kMaxLayers]) {
    const uint32_t n = count < native_dpu::kMaxLayers ? count : native_dpu::kMaxLayers;
    const bool scaleToPanel = (st.fbWidth != 0u && st.fbHeight != 0u &&
                               (st.fbWidth != st.topo.width || st.fbHeight != st.topo.height));
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = in[i];
        if (!scaleToPanel || !out[i].active) continue;
        auto &g = out[i].geom;
        if (g.dx == 0u && g.dy == 0u && g.dw == st.topo.width && g.dh == st.topo.height) {
            continue;
        }
        if (g.dx == 0u && g.dy == 0u && g.dw == st.fbWidth && g.dh == st.fbHeight) {
            g.dw = st.topo.width;
            g.dh = st.topo.height;
        } else if (g.dx + g.dw <= st.topo.width && g.dy + g.dh <= st.topo.height &&
                   (g.dw > st.fbWidth || g.dh > st.fbHeight)) {
            continue;
        } else {
            g.dx = uint32_t((uint64_t(g.dx) * st.topo.width) / st.fbWidth);
            g.dy = uint32_t((uint64_t(g.dy) * st.topo.height) / st.fbHeight);
            g.dw = uint32_t((uint64_t(g.dw) * st.topo.width) / st.fbWidth);
            g.dh = uint32_t((uint64_t(g.dh) * st.topo.height) / st.fbHeight);
        }
    }
}

static bool dpu9Start(void *ctx, uint32_t width, uint32_t height, uint32_t hz) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st) return false;
    if (!width) width = kNuwaPanelWidth;
    if (!height) height = kNuwaPanelHeight;

#ifndef NUWA_DPU9_HOST_TEST
    if (!st->io.rdMdp) {
        if (!gKernelMmio.mapAll()) return false;
        st->io = {&gKernelMmio, kRdMdss, kWrMdss, kRdMdp, kWrMdp, kNowAbs, kFdtHbb, kBarrier};
    }
#else
    if (!st->io.rdMdp) return false;
#endif

    // Probe bootloader's live 2-LM VIG0+VIG1 geometry (nuwa 1440x3200 uses 2 LMs of 720x3200).
    const uint32_t v0Src = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcSize);
    const uint32_t v0Out = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppOutSize);
    const uint32_t v1Src = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(1u) + sm8550_dpu9::kSsppSrcSize);
    const uint32_t v1Out = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(1u) + sm8550_dpu9::kSsppOutSize);
    const uint32_t v1Sxy = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(1u) + sm8550_dpu9::kSsppSrcXy);
    const uint32_t v0OutW = v0Out & 0xffffu, v0OutH = v0Out >> 16;
    const uint32_t v1OutW = v1Out & 0xffffu, v1OutH = v1Out >> 16;
    const bool hwSplit2Lm = (v0Src != 0u && v1Src != 0u && v0OutW != 0u && v0OutW == v1OutW &&
                             v0OutH != 0u && v0OutH == v1OutH);
    const uint32_t panelW = hwSplit2Lm ? (v0OutW + v1OutW) : width;
    const uint32_t panelH = hwSplit2Lm ? v0OutH : height;
    const uint8_t mixers = hwSplit2Lm ? 2u :
                           ((width >= 1320u && (width % 2u) == 0u) ? 2u : 1u);
    const sm8550_dpu9::PanelTopology topo{panelW, panelH, mixers};
    if (!topo.valid()) return false;

    st->topo = topo;
    st->fbWidth = width;
    st->fbHeight = height;
    st->liveSplit2Lm = hwSplit2Lm;
    st->preservedBoot2Lm = hwSplit2Lm;
    st->liveVig0SrcSize = v0Src;
    st->liveVig0OutSize = v0Out;
    st->liveVig1SrcSize = v1Src;
    st->liveVig1OutSize = v1Out;
    st->liveVig1SrcXy = v1Sxy;
    st->refreshHz = (hz == 60u || hz == 90u || hz == 120u || hz == 144u) ? hz : kNuwaDefaultHz;
    const uint32_t decVer = st->io.rdMdss(st->io.cookie, kMdssUbwcDecHwVer);
    const uint32_t fdtHbb = st->io.fdtHbb ? st->io.fdtHbb(st->io.cookie) : 0u;
    // Match ianchb/sm8550-mainline ubwc_config.c (sm8550 = ubwc_4_0_hbb16) and GpuPowerProbe.cpp (hbb=16).
    const uint32_t hbb = (fdtHbb >= 14u && fdtHbb <= 16u) ? fdtHbb : sm8550_dpu9::kUbwcDefaultHbb;
    st->ubwc = {sm8550_dpu9::kUbwcVersion, hbb, sm8550_dpu9::kUbwcDefaultSwizzle, 1u, 1u, sm8550_dpu9::kUbwcMinAccLength};
    st->ubwcErrors.reset();
    st->ubwcReady = false;
    st->ubwcPipeMask = 0u;
    st->ubwcDecVer = decVer;
    st->ubwcMdss144 = st->io.rdMdss(st->io.cookie, kMdssUbwcStaticReg);
    st->ubwcCtrl2 = st->io.rdMdss(st->io.cookie, kMdssUbwcCtrl2Reg);
    st->ubwcPred = st->io.rdMdss(st->io.cookie, kMdssUbwcPredModeReg);

    // Configure global MDSS UBWC 4.0 decoder registers per mainline msm_mdss_6x_setup_ubwc()
    // with readback verification and rollback on mismatch.
    if ((decVer >> 24) == 0x40u) {
        const uint32_t bootRegs[3] = {st->ubwcMdss144, st->ubwcCtrl2, st->ubwcPred};
        const uint32_t targetRegs[3] = {
            encodeMainlineMdssUbwcStatic(st->ubwc.swizzle, hbb, true, true),
            mainlineUbwcCtrl2Tag(decVer),
            1u,
        };
        const bool alreadyOk = (bootRegs[0] == targetRegs[0] &&
                                bootRegs[1] == targetRegs[1] &&
                                bootRegs[2] == targetRegs[2]);
        if (alreadyOk) {
            st->ubwcReady = true;
        } else {
            st->io.wrMdss(st->io.cookie, kMdssUbwcStaticReg, targetRegs[0]);
            st->io.wrMdss(st->io.cookie, kMdssUbwcCtrl2Reg, targetRegs[1]);
            st->io.wrMdss(st->io.cookie, kMdssUbwcPredModeReg, targetRegs[2]);
            st->io.barrier(st->io.cookie);
            const uint32_t rb0 = st->io.rdMdss(st->io.cookie, kMdssUbwcStaticReg);
            const uint32_t rb1 = st->io.rdMdss(st->io.cookie, kMdssUbwcCtrl2Reg);
            const uint32_t rb2 = st->io.rdMdss(st->io.cookie, kMdssUbwcPredModeReg);
            if (rb0 == targetRegs[0] && rb1 == targetRegs[1] && rb2 == targetRegs[2]) {
                st->ubwcMdss144 = rb0;
                st->ubwcCtrl2 = rb1;
                st->ubwcPred = rb2;
                st->ubwcReady = true;
            } else {
                st->io.wrMdss(st->io.cookie, kMdssUbwcStaticReg, bootRegs[0]);
                st->io.wrMdss(st->io.cookie, kMdssUbwcCtrl2Reg, bootRegs[1]);
                st->io.wrMdss(st->io.cookie, kMdssUbwcPredModeReg, bootRegs[2]);
                st->io.barrier(st->io.cookie);
            }
        }
    }

    // Capture bootloader's live VIG0 BGRA format/unpack pattern if valid.
    const uint32_t liveFmt = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcFormat);
    const uint32_t livePat = st->io.rdMdp(st->io.cookie, sm8550_dpu9::vigBase(0u) + sm8550_dpu9::kSsppSrcUnpackPat);
    if (liveFmt) st->defaultBgraFmt = liveFmt;
    if (livePat) st->defaultBgraPat = livePat;

    // Record counters on every start/present/latch so BootLog always reflects live state.
    st->started = true;
    st->blanked = false;
    st->hasLayout = false;
    st->pendingFlushMask = 0u;
    syncUbwcDiag();
    return true;
}

static void dpu9Stop(void *ctx) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st) return;
    st->started = false;
    st->hasLayout = false;
    st->ubwcReady = false;
    st->ubwcPipeMask = 0u;
    st->pendingFlushMask = 0u;
    st->liveSplit2Lm = false;
    st->preservedBoot2Lm = false;
    st->canScanoutCache.valid = false;
    ++st->topoGen;
    for (unsigned i = 0; i < native_dpu::kMaxLayers; ++i) st->waitCoord.setLiveSlot(i, 0u);
    st->liveKeyCount = 0u;
    st->stagedKeyCount = 0u;
#ifndef NUWA_DPU9_HOST_TEST
    if (st->io.cookie == &gKernelMmio) {
        gKernelMmio.unmapAll();
        st->io = {};
    }
#endif
}

static bool dpu9CanScanout(void *ctx, const native_dpu::LayerDesc *layers, uint32_t layerCount) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st || !st->started) return false;
    if (st->liveSplit2Lm && isFullscreenLinearBgra(*st, layers, layerCount)) {
        st->canScanoutCache.valid = false;
        return true;
    }
    native_dpu::LayerDesc mapped[native_dpu::kMaxLayers]{};
    const uint32_t n = layerCount < native_dpu::kMaxLayers ? layerCount : native_dpu::kMaxLayers;
    mapLayersToPanel(*st, layers, n, mapped);
    sm8550_dpu9::rm::Plan plan{};
    const bool ok = validateAndPlan(*st, mapped, n, plan);
    if (ok) {
        st->canScanoutCache.valid = true;
        st->canScanoutCache.topoGen = st->topoGen;
        st->canScanoutCache.layerCount = n;
        st->canScanoutCache.layout = native_dpu::FetchLayout::fromLayers(layers, n);
        for (uint32_t i = 0; i < native_dpu::kMaxLayers; ++i) {
            st->canScanoutCache.mrEligible[i] = (i < n) ? layers[i].mrEligible : false;
            st->canScanoutCache.mapped[i] = mapped[i];
        }
        st->canScanoutCache.plan = plan;
    } else {
        st->canScanoutCache.valid = false;
    }
    return ok;
}

static bool dpu9Present(void *ctx, const native_dpu::LayerDesc *layers, uint32_t layerCount,
                        bool fastFlip, uint64_t *outLatchHint) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st || !st->started) return false;

    const native_dpu::FetchLayout nextLayout = native_dpu::FetchLayout::fromLayers(layers, layerCount);
    const bool boot2LmLinear = st->liveSplit2Lm && isFullscreenLinearBgra(*st, layers, layerCount);
    const bool reusePlan = fastFlip && st->hasLayout && !st->blanked && st->lastLayout.matches(nextLayout);

    if (boot2LmLinear && (st->preservedBoot2Lm || reusePlan)) {
        // Keep the bootloader's calibrated 2-LM VIG0+VIG1 QSEED4 scaler intact for fullscreen linear BGRA;
        // update both mixer pipes' base address + stride and flush VIG0|VIG1 (0x3).
        programBoot2LmAddresses(*st, layers[0].iova, layers[0].stride);
        if (st->preservedBoot2Lm) {
            st->lastPlan = {};
            st->lastPlan.count = 2u;
            st->lastPlan.pipeMask = 0x3u;
            st->lastPlan.items[0] = {0u, 0u, 0u, 0u, 5u, 0u, 0u, uint16_t(st->topo.sliceWidth()), 0u, uint16_t(st->topo.height)};
            st->lastPlan.items[1] = {1u, 0u, 0u, 1u, 5u, 0u, uint16_t(st->topo.sliceWidth()), uint16_t(st->topo.width), 0u, uint16_t(st->topo.height)};
            st->preservedBoot2Lm = false;
        }
        st->lastLayout = nextLayout;
        st->hasLayout = true;
        st->blanked = false;
        ++st->fastFlips;
    } else if (reusePlan && !st->preservedBoot2Lm) {
        uint32_t flushMask = 0u;
        for (unsigned i = 0; i < st->lastPlan.count; ++i) {
            const auto &a = st->lastPlan.items[i];
            programPipeAddresses(*st, a, layers[a.layer]);
            flushMask |= sm8550_dpu9::rm::ctlFlushBit(a.pipe);
        }
        st->io.barrier(st->io.cookie);
        st->io.wrMdp(st->io.cookie, sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush, flushMask);
        st->io.barrier(st->io.cookie);
        st->pendingFlushMask = flushMask;
        ++st->fastFlips;
    } else {
        native_dpu::LayerDesc mapped[native_dpu::kMaxLayers]{};
        const uint32_t n = layerCount < native_dpu::kMaxLayers ? layerCount : native_dpu::kMaxLayers;
        sm8550_dpu9::rm::Plan plan{};
        bool cacheHit = !st->blanked && st->canScanoutCache.valid &&
                        st->canScanoutCache.topoGen == st->topoGen &&
                        st->canScanoutCache.layerCount == n &&
                        st->canScanoutCache.layout.matches(nextLayout);
        if (cacheHit) {
            for (uint32_t i = 0; i < n; ++i) {
                if (st->canScanoutCache.mrEligible[i] != layers[i].mrEligible) {
                    cacheHit = false;
                    break;
                }
            }
        }
        if (cacheHit) {
            for (uint32_t i = 0; i < n; ++i) {
                mapped[i] = st->canScanoutCache.mapped[i];
                mapped[i].iova = layers[i].iova;
                mapped[i].stride = layers[i].stride;
                mapped[i].surface = layers[i].surface;
            }
            plan = st->canScanoutCache.plan;
            ++st->planCacheHits;
        } else {
            mapLayersToPanel(*st, layers, n, mapped);
            if (!validateAndPlan(*st, mapped, n, plan)) return false;
        }
        for (unsigned i = 0; i < plan.count; ++i) {
            const auto &a = plan.items[i];
            programPipeFull(*st, a, mapped[a.layer]);
        }
        if (st->liveSplit2Lm && layerCount == 1u && plan.count == 2u && plan.pipeMask == 0x3u && !mapped[0].video.enabled()) {
            // Preserve bootloader's live 2-LM CTL0 layer routing & fetch_pipe_active; flush VIG0|VIG1 only.
            st->io.barrier(st->io.cookie);
            st->io.wrMdp(st->io.cookie, sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush, 0x3u);
            st->io.barrier(st->io.cookie);
            st->pendingFlushMask = 0x3u;
        } else {
            programCtl0Mixers(*st, plan, false);
        }
        st->lastPlan = plan;
        st->lastLayout = nextLayout;
        st->hasLayout = true;
        st->blanked = false;
        st->preservedBoot2Lm = false;
        ++st->fullPrograms;
    }

    // Track staged surface keys so pollLatched promotes them to live scanout keys.
    st->stagedKeyCount = 0u;
    for (uint32_t i = 0; i < layerCount && st->stagedKeyCount < native_dpu::kMaxLayers; ++i) {
        if (!layers[i].active) continue;
        st->stagedKeys[st->stagedKeyCount++] = layers[i].surface;
        const uint64_t key = layers[i].surface.first ? layers[i].surface.first : layers[i].iova;
        st->waitCoord.setLiveSlot(st->stagedKeyCount - 1u, key);
    }
    for (uint32_t i = st->stagedKeyCount; i < native_dpu::kMaxLayers; ++i)
        st->waitCoord.setLiveSlot(i, 0u);

    // Observe & W1C clear per-pipe UBWC error status on active pipes.
    for (unsigned i = 0; i < st->lastPlan.count; ++i) {
        const unsigned p = st->lastPlan.items[i].pipe;
        const uint32_t err = st->io.rdMdp(st->io.cookie, sm8550_dpu9::ssppBase(p) + sm8550_dpu9::kSsppUbwcErrorStatus);
        if (err) {
            st->ubwcErrors.observe(p, err);
            st->io.wrMdp(st->io.cookie, sm8550_dpu9::ssppBase(p) + sm8550_dpu9::kSsppUbwcErrorStatus, kUbwcErrClearBit);
        }
    }

    for (uint32_t i = 0; i < layerCount; ++i) {
        if (layers[i].active && layers[i].ubwc.active) {
            ++st->ubwcFlips;
            break;
        }
    }
    ++st->presents;
    if (outLatchHint && st->io.nowAbs) *outLatchHint = st->io.nowAbs(st->io.cookie);
    syncUbwcDiag();
    return true;
}

static bool dpu9Blank(void *ctx, bool blankOn) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st || !st->started) return false;
    if (blankOn) {
        programCtl0Mixers(*st, st->lastPlan, true);
        st->blanked = true;
        st->preservedBoot2Lm = false;
        st->canScanoutCache.valid = false;
        ++st->topoGen;
        for (unsigned i = 0; i < native_dpu::kMaxLayers; ++i) st->waitCoord.setLiveSlot(i, 0u);
        st->liveKeyCount = 0u;
        st->stagedKeyCount = 0u;
    } else {
        st->blanked = false;
        st->hasLayout = false; // force full re-program on next present
        st->canScanoutCache.valid = false;
        ++st->topoGen;
    }
    return true;
}

static bool dpu9PollLatched(void *ctx, uint64_t *outConfirmAbs) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st || !st->started) return false;
    const uint32_t pending = st->io.rdMdp(st->io.cookie, sm8550_dpu9::ctlBase(0u) + sm8550_dpu9::kCtlFlush);
    const uint32_t mask = st->pendingFlushMask ? st->pendingFlushMask : 0x3u;
    if ((pending & mask) != 0u) return false;

    st->pendingFlushMask = 0u;
    for (uint32_t i = 0; i < st->stagedKeyCount; ++i) st->liveKeys[i] = st->stagedKeys[i];
    st->liveKeyCount = st->stagedKeyCount;
    ++st->latches;
    if (outConfirmAbs && st->io.nowAbs) *outConfirmAbs = st->io.nowAbs(st->io.cookie);
    syncUbwcDiag();
    if (st->waitCoord.scanoutReleased()) {
#ifndef NUWA_DPU9_HOST_TEST
        if (&native_dpu_scanout_released) native_dpu_scanout_released();
#endif
    }
    return true;
}

static bool dpu9ScanoutBusy(void *ctx, uint64_t surfaceKey) {
    auto *st = static_cast<const Dpu9State *>(ctx);
    return st ? st->waitCoord.scanoutBusy(surfaceKey) : false;
}

static void dpu9ScanoutReleased(void *ctx) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (st) (void)st->waitCoord.scanoutReleased();
}

static uint32_t dpu9ActiveScanoutKeys(void *ctx, native_dpu::SurfaceKey *outKeys, uint32_t maxKeys) {
    auto *st = static_cast<const Dpu9State *>(ctx);
    if (!st || !outKeys || !maxKeys) return 0u;
    const uint32_t n = st->liveKeyCount < maxKeys ? st->liveKeyCount : maxKeys;
    for (uint32_t i = 0; i < n; ++i) outKeys[i] = st->liveKeys[i];
    return n;
}

static bool dpu9SetRefreshRate(void *ctx, uint32_t hz) {
    auto *st = static_cast<Dpu9State *>(ctx);
    if (!st || !st->started) return false;
    if (hz != 60u && hz != 90u && hz != 120u && hz != 144u) return false;
    st->refreshHz = hz;
    return true;
}

static uint32_t dpu9GetRefreshRate(void *ctx) {
    auto *st = static_cast<const Dpu9State *>(ctx);
    return st ? st->refreshHz : kNuwaDefaultHz;
}

const NativeDpuBackendOps gNuwaDpu9Ops = {
    native_dpu::kBackendAbiVersion,
    sizeof(NativeDpuBackendOps),
    native_dpu::kCapMultiLayer |
        native_dpu::kCapSmartDma |
        native_dpu::kCapQseed4 |
        native_dpu::kCapYuvNv12P010 |
        native_dpu::kCap10BitL10r |
        native_dpu::kCapFp16Rgha |
        native_dpu::kCapUbwcDirect |
        native_dpu::kCapFastFlip |
        native_dpu::kCapSmmuLeafAudit |
        native_dpu::kCapDynamicRefresh,
    "sm8550-dpu9-nuwa",
    &gDpu9,
    dpu9Start,
    dpu9Stop,
    dpu9CanScanout,
    dpu9Present,
    dpu9Blank,
    dpu9PollLatched,
    // Delegate per-surface producer fence waiting to NativeLegacyDisplay's OPT-E1
    // native_adreno_surface_fence() path (with lock-free ring-done fallback and IRQ wakes).
    nullptr,
    dpu9ScanoutBusy,
    dpu9ScanoutReleased,
    dpu9ActiveScanoutKeys,
    dpu9SetRefreshRate,
    dpu9GetRefreshRate,
    nullptr,
};

} // namespace

// Fixed-size UBWC surface/companion registry (mirrors PadDpuUbwc.h: never evicts
// an active entry mid-stream; direct entries are refcounted; companion descriptors
// are unique and retained while registered).
namespace {
constexpr unsigned kUbwcMaxEntries = 64u;
constexpr unsigned kScanoutMaxSlots = 8u;

struct UbwcRegistryEntry {
    uint64_t physical = 0u;
    void *compDesc = nullptr;
    uint32_t totalBytes = 0u;
    uint32_t pixelOffset = 0u;
    uint32_t pixelPitch = 0u;
    uint32_t flagPitch = 0u;
    uint32_t users = 0u;
};

UbwcRegistryEntry gUbwcEntries[kUbwcMaxEntries];
uint64_t gScanoutSlotPa[kScanoutMaxSlots];
uint32_t gUbwcEntryCount = 0u;
#ifndef NUWA_DPU9_HOST_TEST
IOLock *gUbwcLock = nullptr;

void ubwcLock() {
    if (!gUbwcLock) return;
    IOLockLock(gUbwcLock);
}
void ubwcUnlock() {
    if (!gUbwcLock) return;
    IOLockUnlock(gUbwcLock);
}
#else
void ubwcLock() {}
void ubwcUnlock() {}
#endif

bool ubwcStoreEntry(uint64_t physical, void *compDesc, uint32_t totalBytes,
                    uint32_t pixelOffset, uint32_t pixelPitch, uint32_t flagPitch) {
    if (!physical || (physical & 4095u) ||
        !sm8550_dpu9::ubwcCovers(totalBytes, pixelOffset, pixelPitch, flagPitch, pixelPitch / 4u, 1u))
        return false;
#ifndef NUWA_DPU9_HOST_TEST
    if (!gUbwcLock) return false;
#endif
    bool ok = false;
    bool addedComp = false;
    ubwcLock();
    int emptyIdx = -1;
    bool matched = false;
    for (unsigned i = 0; i < kUbwcMaxEntries; ++i) {
        auto &e = gUbwcEntries[i];
        if (!e.physical) {
            if (emptyIdx < 0) emptyIdx = int(i);
            continue;
        }
        if (e.physical != physical) {
            if (compDesc && e.compDesc == compDesc) { matched = true; break; }
            continue;
        }
        matched = true;
        if (e.compDesc == compDesc && e.totalBytes == totalBytes &&
            e.pixelOffset == pixelOffset && e.pixelPitch == pixelPitch &&
            e.flagPitch == flagPitch && e.users != UINT32_MAX) {
            if (!e.compDesc) ++e.users;
            ok = true;
        }
        break;
    }
    if (!matched && emptyIdx >= 0) {
        auto &e = gUbwcEntries[emptyIdx];
        e = {physical, compDesc, totalBytes, pixelOffset, pixelPitch, flagPitch, 1u};
        ++gUbwcEntryCount;
        addedComp = (compDesc != nullptr);
        ok = true;
    }
    ubwcUnlock();
#ifndef NUWA_DPU9_HOST_TEST
    if (addedComp && compDesc) static_cast<IOMemoryDescriptor *>(compDesc)->retain();
#endif
    (void)addedComp;
    return ok;
}

} // namespace

extern "C" {
// [0] registered (1=yes, 0=off, -1=failed), [1] presents, [2] fastFlips, [3] fullPrograms,
// [4] latches, [5] ubwcHbb, [6] ubwcErrorEvents, [7] reserved (0 on command-mode panel)
volatile int32_t native_dpu9_stats[8];
// [0] ready, [1] decVer, [2] mdss144, [3] ctrl2, [4] pred,
// [5] ubwcFlips, [6] uerrEvents, [7] lastErr, [8] regEntries, [9] hbb
volatile uint32_t native_dpu9_ubwc_diag[10];
volatile int32_t native_dpu9_ubwc_mode = 0;

void syncUbwcDiag(void) {
    native_dpu9_stats[1] = int32_t(gDpu9.presents);
    native_dpu9_stats[2] = int32_t(gDpu9.fastFlips);
    native_dpu9_stats[3] = int32_t(gDpu9.fullPrograms);
    native_dpu9_stats[4] = int32_t(gDpu9.latches);
    native_dpu9_stats[5] = int32_t(gDpu9.ubwc.highestBankBit);
    native_dpu9_stats[6] = int32_t(gDpu9.ubwcErrors.totalEvents);
    native_dpu9_stats[7] = int32_t(gDpu9.topo.mixers | (gDpu9.liveSplit2Lm ? 0x100u : 0u));
    native_dpu9_ubwc_diag[0] = gDpu9.ubwcReady ? 1u : 0u;
    native_dpu9_ubwc_diag[1] = gDpu9.ubwcDecVer;
    native_dpu9_ubwc_diag[2] = gDpu9.ubwcMdss144;
    native_dpu9_ubwc_diag[3] = gDpu9.ubwcCtrl2;
    native_dpu9_ubwc_diag[4] = gDpu9.ubwcPred;
    native_dpu9_ubwc_diag[5] = gDpu9.ubwcFlips;
    native_dpu9_ubwc_diag[6] = gDpu9.ubwcErrors.totalEvents;
    native_dpu9_ubwc_diag[7] = gDpu9.ubwcErrors.lastMask;
    native_dpu9_ubwc_diag[8] = __atomic_load_n(&gUbwcEntryCount, __ATOMIC_RELAXED);
    native_dpu9_ubwc_diag[9] = gDpu9.ubwc.highestBankBit;
}

bool native_dpu_ubwc_ready(void) {
    return __atomic_load_n(&gDpu9.ubwcReady, __ATOMIC_ACQUIRE);
}

bool native_adreno_dpu_ubwc_ready(void) {
    return native_dpu_ubwc_ready();
}

void native_dpu_set_scanout_slot(unsigned slot, uint64_t physical) {
    if (slot < kScanoutMaxSlots) __atomic_store_n(&gScanoutSlotPa[slot], physical, __ATOMIC_RELEASE);
}

bool native_adreno_is_dpu_scanout_surface(uint64_t first_pa) {
    if (!first_pa) return false;
    for (unsigned i = 0; i < kScanoutMaxSlots; ++i) {
        if (__atomic_load_n(&gScanoutSlotPa[i], __ATOMIC_ACQUIRE) == first_pa) return true;
    }
    return false;
}

bool native_adreno_note_ubwc_surface(uint64_t first_pa, uint32_t bytes,
                                     uint32_t m0, uint32_t m1, uint32_t m2) {
    const bool ok = ubwcStoreEntry(first_pa, nullptr, bytes, m0, m1, m2);
    syncUbwcDiag();
    return ok;
}

bool native_adreno_note_ubwc_companion(uint64_t anchor_pa, void *companion_desc,
                                       uint32_t bytes, uint32_t m0, uint32_t m1, uint32_t m2) {
    const bool ok = companion_desc && ubwcStoreEntry(anchor_pa, companion_desc, bytes, m0, m1, m2);
    syncUbwcDiag();
    return ok;
}

void native_adreno_clear_ubwc_surface(uint64_t first_pa) {
    if (!first_pa) return;
#ifndef NUWA_DPU9_HOST_TEST
    if (!gUbwcLock) return;
#endif
    ubwcLock();
    for (auto &e : gUbwcEntries) {
        if (e.physical == first_pa && !e.compDesc && e.users) {
            if (!--e.users) { e = {}; if (gUbwcEntryCount) --gUbwcEntryCount; }
            break;
        }
    }
    ubwcUnlock();
    syncUbwcDiag();
}

void native_adreno_clear_ubwc_by_companion(void *companion_desc) {
    if (!companion_desc) return;
#ifndef NUWA_DPU9_HOST_TEST
    if (!gUbwcLock) return;
#endif
    bool found = false;
    ubwcLock();
    for (auto &e : gUbwcEntries) {
        if (e.compDesc == companion_desc) {
            e = {};
            if (gUbwcEntryCount) --gUbwcEntryCount;
            found = true;
            break;
        }
    }
    ubwcUnlock();
#ifndef NUWA_DPU9_HOST_TEST
    if (found) static_cast<IOMemoryDescriptor *>(companion_desc)->release();
#endif
    (void)found;
    syncUbwcDiag();
}

#ifndef NUWA_DPU9_HOST_TEST
bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa, IOMemoryDescriptor **out_comp,
                                      uint32_t *out_total_bytes, uint32_t *out_pixel_offset,
                                      uint32_t *out_pixel_pitch, uint32_t *out_flag_pitch) {
    if (out_comp) *out_comp = nullptr;
#else
bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa, void **out_comp,
                                      uint32_t *out_total_bytes, uint32_t *out_pixel_offset,
                                      uint32_t *out_pixel_pitch, uint32_t *out_flag_pitch) {
    if (out_comp) *out_comp = nullptr;
#endif
    if (!anchor_pa) return false;
    if (gDpu9.topo.mixers > 1u && gDpu9.fbWidth > 0u &&
        ((gDpu9.fbWidth / gDpu9.topo.mixers) & 15u) != 0u) {
        return false;
    }
#ifndef NUWA_DPU9_HOST_TEST
    if (!gUbwcLock) return false;
#endif
    bool found = false;
    void *comp = nullptr;
    uint32_t total = 0u, off = 0u, pitch = 0u, flag = 0u;
    ubwcLock();
    for (const auto &e : gUbwcEntries) {
        if (e.physical == anchor_pa) {
            comp = e.compDesc;
            total = e.totalBytes;
            off = e.pixelOffset;
            pitch = e.pixelPitch;
            flag = e.flagPitch;
#ifndef NUWA_DPU9_HOST_TEST
            if (comp) static_cast<IOMemoryDescriptor *>(comp)->retain();
#endif
            found = true;
            break;
        }
    }
    ubwcUnlock();
    if (!found) return false;
#ifndef NUWA_DPU9_HOST_TEST
    if (comp) {
        auto *md = static_cast<IOMemoryDescriptor *>(comp);
        if (md->prepare() != kIOReturnSuccess) {
            md->release();
            return false;
        }
    }
#endif
#ifndef NUWA_DPU9_HOST_TEST
    if (out_comp) *out_comp = static_cast<IOMemoryDescriptor *>(comp);
#else
    if (out_comp) *out_comp = comp;
#endif
    if (out_total_bytes) *out_total_bytes = total;
    if (out_pixel_offset) *out_pixel_offset = off;
    if (out_pixel_pitch) *out_pixel_pitch = pitch;
    if (out_flag_pitch) *out_flag_pitch = flag;
    syncUbwcDiag();
    return true;
}

#ifndef NUWA_DPU9_HOST_TEST
bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa, const IOMemoryDescriptor *comp_desc, bool cur_active) {
#else
bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa, const void *comp_desc, bool cur_active) {
#endif
    if (!anchor_pa) return !cur_active;
#ifndef NUWA_DPU9_HOST_TEST
    if (!gUbwcLock) return !cur_active;
#endif
    bool found = false;
    const void *cur = nullptr;
    ubwcLock();
    for (const auto &e : gUbwcEntries) {
        if (e.physical == anchor_pa) {
            found = true;
            cur = e.compDesc;
            break;
        }
    }
    ubwcUnlock();
    return (found == cur_active) && (!found || cur == comp_desc);
}

void nuwa_dpu9_backend_probe(void) {
#ifndef NUWA_DPU9_HOST_TEST
    unsigned enabled = 1u;
    if (PE_parse_boot_argn("dpu9", &enabled, sizeof(enabled)) && enabled == 0u) return;
    unsigned scanout = 0u;
    if (!PE_parse_boot_argn("dpu-scanout", &scanout, sizeof(scanout)) || scanout < 2u) return;
    if (!gUbwcLock) gUbwcLock = IOLockAlloc();
    unsigned ubwcMode = 1u;
    if (PE_parse_boot_argn("dpu-ubwc", &ubwcMode, sizeof(ubwcMode))) {
        if (ubwcMode > 2u) ubwcMode = 2u;
    }
    __atomic_store_n(&native_dpu9_ubwc_mode, int32_t(ubwcMode), __ATOMIC_RELEASE);
    if (!native_dpu_register_backend) {
        native_dpu9_stats[0] = -1;
        return;
    }
    const int rc = native_dpu_register_backend(&gNuwaDpu9Ops);
    native_dpu9_stats[0] = (rc == 0) ? 1 : -2;
#endif
}

const NativeDpuBackendOps *nuwa_dpu9_backend_ops(void) {
    return &gNuwaDpu9Ops;
}
}
