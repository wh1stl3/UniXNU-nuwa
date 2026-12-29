#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Idempotently patch staged NativeLegacyDisplay.cpp for nuwa DPU 9.0 bk19:
- kDirectSlots 4 -> 8 (eliminates per-frame SMMU thrashing on 16-slot SMMU)
- FP16 ('RGhA') direct scanout (1:1 and scaled)
- SM8550 DPU 9.0 QSEED3Lite 1320x2934 -> 1440x3200 hardware scaling (BGRA + FP16)
"""
from pathlib import Path
import shutil
import sys

MARKER = 'NativeLegacyDisplay: direct bk19 slots=%u fp16=%d gc=%d dpuScale=%d failBits=%x bootFmt=%08x bootPat=%08x bootFp16=%08x bootIova=%08x bootStride=%04x\\n'


def _isolate_if_symlink(target: Path) -> None:
    """Never penetrate symlinks back into UniXNU-upstream."""
    parent = target.parent
    if parent.is_symlink():
        origin = parent.resolve()
        staging = parent.with_name(f'.{parent.name}.private-copy')
        if staging.exists() or staging.is_symlink():
            shutil.rmtree(staging) if staging.is_dir() and not staging.is_symlink() else staging.unlink()
        shutil.copytree(origin, staging, symlinks=True, ignore=shutil.ignore_patterns('.git', '__pycache__'))
        parent.unlink()
        staging.rename(parent)
    if target.is_symlink():
        data = target.read_bytes()
        target.unlink()
        target.write_bytes(data)


def _replace_exact(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise SystemExit(f'apply_nuwa_dpu_fp16: anchor {label!r} matched {count} times (expected 1)')
    return text.replace(old, new, 1)


def _patch_latch_backend_guard(text: str) -> tuple[str, bool]:
    old = '        if(backendActive) {\n            if(const NativeDpuBackendOps *ops=__atomic_load_n(&gDpuBackendOps,__ATOMIC_ACQUIRE)) {\n                if(ops->pollLatched) {'
    new = '        if(backendActive && hasBackendLayout) {\n            if(const NativeDpuBackendOps *ops=__atomic_load_n(&gDpuBackendOps,__ATOMIC_ACQUIRE)) {\n                if(ops->pollLatched) {'
    if new in text:
        return text, False
    return _replace_exact(text, old, new, 'latchTick_hasBackendLayout'), True


def _patch_latch_vblank_disarm(text: str) -> tuple[str, bool]:
    changed = False
    disarm = 'if(!vsyncWanted() && !latchRequest && !bootFlushPending && &sheng_dpu_vblank_arm){sheng_dpu_vblank_arm(false);}'
    pairs = [
        (
            '            kickSwapQueue();return;\n'
            '        }\n'
            '        if(!latchRequest)return;\n',
            f'            kickSwapQueue();\n'
            f'            {disarm}\n'
            f'            return;\n'
            '        }\n'
            '        if(!latchRequest)return;\n',
            'latchTick_bootFlushPending_disarm',
        ),
        (
            '            if(head && head!=request)kickSwapQueue();\n'
            '            return;\n'
            '        }\n'
            '        if(stagedRequest) {\n',
            '            if(head && head!=request)kickSwapQueue();\n'
            f'            {disarm}\n'
            '            return;\n'
            '        }\n'
            '        if(stagedRequest) {\n',
            'latchTick_retireFail_disarm',
        ),
        (
            '        transferred=false;\n'
            '        timedKickDeferred=false;\n'
            '        kickSwapQueue();\n'
            '    }\n',
            '        transferred=false;\n'
            '        timedKickDeferred=false;\n'
            '        kickSwapQueue();\n'
            f'        {disarm}\n'
            '    }\n',
            'latchTick_drain_disarm',
        ),
    ]
    for old, new, label in pairs:
        if new in text:
            continue
        text = _replace_exact(text, old, new, label)
        changed = True
    return text, changed


def _patch_boot_handoff_nonblack(text: str) -> tuple[str, bool]:
    """Skip initial all-black frames while leaving UEFI Apple logo (directBoot) until first lit frame."""
    marker = 'bool bootHandoffDone=false;'
    if marker in text:
        return text, False
    old_field = '    bool dpuScale=false,programmedScale=false,pendingScaled=false,shownScaled=false;\n'
    new_field = (
        '    bool dpuScale=false,programmedScale=false,pendingScaled=false,shownScaled=false;\n'
        '    bool bootHandoffDone=false; uint64_t bootHandoffStartNs=0;\n'
        '    bool slotHasLitPixel(IOMemoryDescriptor *mem,uint32_t stride,uint32_t w,uint32_t h) {\n'
        '        if(bootHandoffDone)return true;\n'
        '        uint64_t nowNs=0;absolutetime_to_nanoseconds(mach_absolute_time(),&nowNs);\n'
        '        if(!bootHandoffStartNs)bootHandoffStartNs=nowNs;\n'
        '        if(nowNs>=bootHandoffStartNs+90000000000ull){return true;}\n'
        '        if(!mem || !stride || !w || !h)return false;\n'
        '        IOMemoryMap *m=mem->map(kIOMapReadOnly);if(!m)return true;\n'
        '        const uint8_t *base=reinterpret_cast<const uint8_t *>(m->getVirtualAddress());\n'
        '        const size_t len=m->getLength();bool lit=false;\n'
        '        if(base && len>4u) {\n'
        '            const uint32_t cx=w/2u, cy=h/2u;\n'
        '            const uint32_t pts[5][2]={{cx,cy},{w*4u/10u,cy},{w*6u/10u,cy},{cx,h*4u/10u},{cx,h*6u/10u}};\n'
        '            for(uint32_t i=0;i<5u && !lit;++i) {\n'
        '                const size_t off=size_t(pts[i][1])*stride+size_t(pts[i][0])*4u;\n'
        '                if(off+3u<len && (base[off]|base[off+1u]|base[off+2u]))lit=true;\n'
        '            }\n'
        '            for(uint32_t sy=1;sy<=4 && !lit;++sy) {\n'
        '                const uint32_t y=(h*sy)/5u;\n'
        '                for(uint32_t sx=1;sx<=4 && !lit;++sx) {\n'
        '                    const uint32_t x=(w*sx)/5u;\n'
        '                    const size_t off=size_t(y)*stride+size_t(x)*4u;\n'
        '                    if(off+3u<len && (base[off]|base[off+1u]|base[off+2u]))lit=true;\n'
        '                }\n'
        '            }\n'
        '        } else {lit=true;}\n'
        '        m->release();return lit;\n'
        '    }\n'
    )
    text = _replace_exact(text, old_field, new_field, 'bootHandoff_field')
    old_flip = (
        '                if(dpuScaledLive) {\n'
        '                    flipScaled(directSlots[slot].iova,uint32_t(sourceStride),width,height,&directSlots[slot],half);\n'
        '                    native_legacy_direct[25]=native_legacy_direct[25]+1;\n'
        '                } else {\n'
        '                    flip(directSlots[slot].iova,uint32_t(sourceStride),&directSlots[slot],half);\n'
        '                }\n'
        '                directBoot=false;\n'
    )
    new_flip = (
        '                if(!bootHandoffDone && directBoot && !directSlots[slot].ubwc.active &&\n'
        '                   !slotHasLitPixel(directSlots[slot].memory,uint32_t(sourceStride),width,height)) {\n'
        '                    retireSwap(request,true,nowUs());transferred=false;return;\n'
        '                }\n'
        '                if(!bootHandoffDone){if(&boot_progress_handoff_complete)boot_progress_handoff_complete();bootHandoffDone=true;}\n'
        '                if(native_legacy_panel_off || (&nuwa_panel_is_sleeping && nuwa_panel_is_sleeping())){retireSwap(request,true,nowUs());transferred=false;return;}\n'
        + old_flip
    )
    text = _replace_exact(text, old_flip, new_flip, 'bootHandoff_flip_gate')
    decl = 'extern "C" void boot_progress_handoff_complete(void) __attribute__((weak_import));\n'
    if decl not in text:
        anchor_decl = 'extern "C" bool native_legacy_prepare_scanout(void);'
        if anchor_decl in text:
            text = text.replace(anchor_decl, decl + anchor_decl, 1)
    return text, True


def _patch_vsync_suspend_guard(text: str) -> tuple[str, bool]:
    """Prevent 25ms watchdog from degenerating into an 8.2ms (122Hz) SW timer loop while panel is off."""
    marker = 'nuwa_vblank_is_suspended()'
    if marker in text:
        return text, False
    old = (
        '    void vsyncTick() {\n'
        '        vsyncArmed=false;\n'
        '        if(!vsyncTimer)return;\n'
        '        if(!vsyncWanted()){native_legacy_vsync_observed(2,vsyncHz);return;}\n'
    )
    new = (
        '    void vsyncTick() {\n'
        '        vsyncArmed=false;\n'
        '        if(!vsyncTimer)return;\n'
        '        if((&nuwa_vblank_is_suspended && nuwa_vblank_is_suspended()) || native_legacy_panel_off){return;}\n'
        '        if(!vsyncWanted()){native_legacy_vsync_observed(2,vsyncHz);return;}\n'
    )
    if old not in text:
        return text, False
    text = _replace_exact(text, old, new, 'vsyncTick_suspend_guard')
    decl = (
        'extern "C" bool nuwa_vblank_is_suspended(void) __attribute__((weak_import));\n'
        'extern "C" bool nuwa_panel_is_sleeping(void) __attribute__((weak_import));\n'
        'extern "C" {extern volatile uint32_t native_legacy_panel_off __attribute__((weak_import));}\n'
    )
    if 'nuwa_vblank_is_suspended(void)' not in text:
        anchor = 'extern "C" bool native_legacy_prepare_scanout(void);'
        if anchor in text:
            text = text.replace(anchor, decl + anchor, 1)
    return text, True


def patch_text(text: str) -> tuple[str, bool]:
    if MARKER in text:
        text, c1 = _patch_latch_backend_guard(text)
        text, c2 = _patch_latch_vblank_disarm(text)
        text, c3 = _patch_boot_handoff_nonblack(text)
        text, c4 = _patch_vsync_suspend_guard(text)
        return text, (c1 or c2 or c3 or c4)

    # 1. Expand native_legacy_direct[14] -> [32] and define kScaleWords[]
    text = _replace_exact(
        text,
        'extern "C" {volatile uint32_t native_legacy_direct[14]; volatile uint64_t native_legacy_last_display_wait;}',
        'extern "C" {volatile uint32_t native_legacy_direct[32]; volatile uint64_t native_legacy_last_display_wait;}\n'
        '// DPU 9.0 QSEED3Lite words modified in scaled mode and restored on return to boot GOP.\n'
        'static constexpr uint32_t kScaleWords[]={0x00,0x08,0x0c,0x10,0x38,0x100,0x104,0x108,0x110,0x114,0x118,0x120,0x124,0x128,\n'
        '    0xa10,0xa14,0xa18,0xa1c,0xa20,0xa40,0xa44,0xa48,0xa90,0xa94,0xa98,0xa9c,0xa04};',
        'native_legacy_direct_32',
    )

    # 2. Raise kDirectSlots 4 -> 8 (SmmuTakeover gives 16x 64 MiB slots, slot 12 reserved for WB)
    text = _replace_exact(
        text,
        '    static constexpr unsigned kDirectSlots=4;\n',
        '    static constexpr unsigned kDirectSlots=8;\n',
        'kDirectSlots_8',
    )

    # 3. Staged/pending/shown dimension + scale fields & clearStaged()
    text = _replace_exact(
        text,
        '    bool stagedReady=false;\n',
        '    bool stagedReady=false,stagedScaled=false;\n'
        '    uint32_t stagedW=0,stagedH=0,pendingW=0,pendingH=0,shownW=0,shownH=0;\n',
        'stagedReady_fields',
    )
    text = _replace_exact(
        text,
        '    void clearStaged() {\n'
        '        stagedRequest=nullptr;stagedSlot=-1;stagedStride=0;stagedReady=false;\n',
        '    void clearStaged() {\n'
        '        stagedRequest=nullptr;stagedSlot=-1;stagedStride=0;stagedReady=false;stagedFp16=false;stagedScaled=false;\n'
        '        stagedW=0;stagedH=0;\n',
        'clearStaged',
    )

    # 4. hwVblankTick(): calibrate real HW TE period (1/8 EMA) & advance bootFlushPending
    text = _replace_exact(
        text,
        '    bool gopHwVblank;                         // no initializer: zero-allocated by IOKit\n',
        '    bool gopHwVblank;                         // no initializer: zero-allocated by IOKit\n'
        '    uint64_t lastHwVblankTs;                  // no initializer: zero-allocated by IOKit\n',
        'hwVblankTick_lastTs_field',
    )
    text = _replace_exact(
        text,
        '        if(gopVsyncPll)vsyncPllAnchor=now;\n'
        '        if(latchRequest){if(latchTimer)latchTimer->cancelTimeout();latchTick();}\n'
        '        if(vsyncArmed && vsyncWanted() && vsyncTimer) {\n'
        '            native_legacy_vsync_notify(this,now,mach_continuous_time(),vsyncInterval);\n'
        '            native_legacy_vsync_observed(1,vsyncHz);\n'
        '            vsyncNext=now+vsyncInterval;\n',
        '        if(hwTs && lastHwVblankTs && hwTs>lastHwVblankTs && vsyncInterval) {\n'
        '            const uint64_t dt=hwTs-lastHwVblankTs;\n'
        '            if(dt>=(vsyncInterval*9ULL)/10ULL && dt<=(vsyncInterval*11ULL)/10ULL) {\n'
        '                measuredPeriod=measuredPeriod?((measuredPeriod*7ULL+dt+4ULL)>>3):dt;\n'
        '            }\n'
        '        }\n'
        '        if(hwTs)lastHwVblankTs=hwTs;\n'
        '        const uint64_t effInt=measuredPeriod?measuredPeriod:vsyncInterval;\n'
        '        if(gopVsyncPll)vsyncPllAnchor=now;\n'
        '        if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,4u,mdp?(mdp[kCtlFlush/4]&0x3u):0u,mach_absolute_time());\n'
        '        if(latchRequest || bootFlushPending){if(latchTimer)latchTimer->cancelTimeout();latchCoarseWake=false;latchTick();}\n'
        '        if(vsyncArmed && vsyncWanted() && vsyncTimer) {\n'
        '            const uint64_t curAbs=mach_absolute_time();\n'
        '            const uint64_t contNow=mach_continuous_time();\n'
        '            const uint64_t delta=(curAbs>now)?(curAbs-now):0ULL;\n'
        '            const uint64_t contTs=(contNow>delta)?(contNow-delta):contNow;\n'
        '            native_legacy_vsync_notify(this,now,contTs,effInt);\n'
        '            native_legacy_vsync_observed(1,vsyncHz);\n'
        '            vsyncNext=now+effInt;\n',
        'hwVblankTick_bootFlushPending',
    )
    text = _replace_exact(
        text,
        '        if(!vsyncWanted() && !latchRequest && &sheng_dpu_vblank_arm) {\n',
        '        if(!vsyncWanted() && !latchRequest && !bootFlushPending && &sheng_dpu_vblank_arm) {\n',
        'hwVblankTick_disarm_guard',
    )

    # 5. DPU 9.0 FP16 + QSEED3Lite scaler state fields & helpers next to kVig
    text = _replace_exact(
        text,
        '    static constexpr uint32_t kVig[2]={0x4000,0x6000},kCtlFlush=0x15018,kBootIova=0xb8000000U,kBootStride=0x2fa0;\n',
        '    static constexpr uint32_t kVig[2]={0x4000,0x6000},kCtlFlush=0x15018,kBootIova=0xb8000000U,kBootStride=0x2fa0;\n'
        '    bool dpuFp16=true,dpuFp16Gc=true,curFp16=false,pendingFp16=false,stagedFp16=false,shownFp16=false,prevScaledFp16=false;\n'
        '    uint32_t bootFmt[2]={},bootPat[2]={},bootFp16[2]={},bootIova=kBootIova,bootStride=kBootStride;\n'
        '    // SM8550 DPU 9.0 QSEED3Lite hardware scaling (VIG0/VIG1 +0xa00): upscales 1320x2934 logical canvas to 1440x3200 panel (BGRA + FP16).\n'
        '    bool dpuScale=false,programmedScale=false,pendingScaled=false,shownScaled=false;\n'
        '    bool bootFlushPending=false,recoveringBoot=false,directFault=false;\n'
        '    uint32_t dpuPanelW=0,dpuPanelH=0,scaledW=0,scaledH=0;\n'
        '    uint32_t bootScaleWords[2][sizeof(kScaleWords)/sizeof(kScaleWords[0])];\n'
        '    uint32_t bootAddr[2]={},bootStrideArr[2]={},bootOp[2]={};\n'
        '    static constexpr uint32_t pipeSize(uint32_t w,uint32_t h) {return (h<<16)|w;}\n'
        '    static constexpr uint32_t phaseStep(uint32_t src,uint32_t dst) {return uint32_t((uint64_t(src)<<21)/dst);}\n'
        '    static bool dpuReady(uint32_t state) {return (state&0xffffff00u)==0x80000000u;}\n'
        '    static bool linearRgb32(uint32_t format,uint32_t op,uint32_t decimation) {\n'
        '        constexpr uint32_t unsupported=(3u<<30)|(3u<<23)|(1u<<22)|(3u<<19)|(1u<<18)|(1u<<11);\n'
        '        return !(format&unsupported) && ((format>>9)&3u)==3u && (format&0x3fu)==0x3fu &&\n'
        '               !(op&((1u<<22)|(1u<<14)|(1u<<13)|1u)) && !decimation;\n'
        '    }\n'
        '    bool scaledSurface(uint32_t w,uint32_t h,uint64_t stride,uint32_t dstW,uint32_t dstH,bool isFp16) const {\n'
        '        const uint32_t bpp=isFp16?8u:4u;\n'
        '        return dpuScale && w && h && !(w&1u) && w<=dpuPanelW && h<=dpuPanelH && dstW==dpuPanelW && dstH==dpuPanelH &&\n'
        '               stride>=uint64_t(w)*bpp && stride<=0xffffu && !(stride&3u);\n'
        '    }\n',
        'kVig_fields',
    )

    # 6. Raise directPages cap 8192 -> 16384 (64 MiB, matching SmmuTakeover kDpuSmmuSlotPages)
    text = _replace_exact(
        text,
        '        directPages=static_cast<uint64_t *>(IOMallocData(8192*sizeof(uint64_t)));\n',
        '        directPages=static_cast<uint64_t *>(IOMallocData(16384*sizeof(uint64_t)));\n',
        'directPages_alloc',
    )
    text = _replace_exact(
        text,
        '            if(directPages){IOFreeData(directPages,8192*sizeof(uint64_t));directPages=nullptr;}\n',
        '            if(directPages){IOFreeData(directPages,16384*sizeof(uint64_t));directPages=nullptr;}\n',
        'directPages_free',
    )
    text = _replace_exact(
        text,
        '        if(memory->getLength()>8192ull*4096 || memory->prepare()!=kIOReturnSuccess){native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}\n',
        '        if(memory->getLength()>16384ull*4096 || memory->prepare()!=kIOReturnSuccess){native_legacy_direct[2]=native_legacy_direct[2]+1;return -1;}\n',
        'directSlot_len_check',
    )
    text = _replace_exact(
        text,
        '                if(validUbwcCoverage(cand,dw,dh) && checkMem->getLength()>=uTotal && checkMem->getLength()<=8192ull*4096) {\n',
        '                if(validUbwcCoverage(cand,dw,dh) && checkMem->getLength()>=uTotal && checkMem->getLength()<=16384ull*4096) {\n',
        'directSlot_ubwc_len_check',
    )
    text = _replace_exact(
        text,
        '            for(IOByteCount at=0;at<length && offset+at<mapMem->getLength();at+=4096)directPages[count++]=pa+at;\n'
        '            offset+=length;\n',
        '            const IOByteCount remaining=mapMem->getLength()-offset;\n'
        '            if(length<remaining && (length&0xfff)){ok=false;break;}\n'
        '            const IOByteCount run=length<remaining?length:remaining;\n'
        '            for(IOByteCount at=0;at<run;at+=4096) {\n'
        '                if(count>=16384u){ok=false;break;}\n'
        '                directPages[count++]=pa+at;\n'
        '            }\n'
        '            offset+=run;\n',
        'directSlot_page_bound',
    )

    # 7. startDirect(): save VIG0/VIG1 boot format/unpack/fp16/addr/stride/op/scaler regs, probe 1440x3200 2-LM topology
    text = _replace_exact(
        text,
        '        mdp=reinterpret_cast<volatile uint32_t *>(mdpMap->getVirtualAddress());\n'
        '        if(const NativeDpuBackendOps *ops=__atomic_load_n(&gDpuBackendOps,__ATOMIC_ACQUIRE)) {\n',
        '        mdp=reinterpret_cast<volatile uint32_t *>(mdpMap->getVirtualAddress());\n'
        '        for(unsigned k=0;k<2;++k) {\n'
        '            bootFmt[k]=mdp[(kVig[k]+0x30)/4];bootPat[k]=mdp[(kVig[k]+0x34)/4];bootFp16[k]=mdp[(kVig[k]+0x200)/4];\n'
        '            bootAddr[k]=mdp[(kVig[k]+0x14)/4];bootStrideArr[k]=mdp[(kVig[k]+0x24)/4];bootOp[k]=mdp[(kVig[k]+0x38)/4];\n'
        '        }\n'
        '        if(bootAddr[0])bootIova=bootAddr[0];\n'
        '        if(bootStrideArr[0]&0xffffu)bootStride=bootStrideArr[0]&0xffffu;\n'
        '        native_legacy_direct[30]=bootAddr[0];native_legacy_direct[31]=bootStrideArr[0];\n'
        '        const uint32_t src0=mdp[(kVig[0]+0x00)/4],out0=mdp[(kVig[0]+0x0c)/4];\n'
        '        const uint32_t src1=mdp[(kVig[1]+0x00)/4],out1=mdp[(kVig[1]+0x0c)/4];\n'
        '        native_legacy_direct[16]=src0;native_legacy_direct[17]=out0;\n'
        '        native_legacy_direct[18]=src1;native_legacy_direct[19]=out1;\n'
        '        native_legacy_direct[20]=mdp[(kVig[0]+0xa04)/4];native_legacy_direct[21]=mdp[(kVig[1]+0xa04)/4];\n'
        '        native_legacy_direct[22]=mdp[(0x44000+0x04)/4];native_legacy_direct[23]=mdp[(0x45000+0x04)/4];\n'
        '        const uint32_t outX0=mdp[(kVig[0]+0x10)/4],outX1=mdp[(kVig[1]+0x10)/4];\n'
        '        native_legacy_direct[28]=outX0;native_legacy_direct[29]=outX1;\n'
        '        unsigned fp16=1;PE_parse_boot_argn("dpu-fp16",&fp16,sizeof(fp16));dpuFp16=(fp16!=0);\n'
        '        unsigned gc=0;PE_parse_boot_argn("dpu-fp16-gc",&gc,sizeof(gc));dpuFp16Gc=(gc!=0);\n'
        '        unsigned scale=1;PE_parse_boot_argn("dpu-scale",&scale,sizeof(scale));\n'
        '        curFp16=false;pendingFp16=false;stagedFp16=false;shownFp16=false;prevScaledFp16=false;\n'
        '        dpuScale=false;programmedScale=false;pendingScaled=false;shownScaled=false;\n'
        '        bootFlushPending=false;recoveringBoot=false;directFault=false;dpuPanelW=0;dpuPanelH=0;scaledW=0;scaledH=0;\n'
        '        uint32_t failBits=0;\n'
        '        if(scale!=0) {\n'
        '            native_legacy_direct[24]=1;\n'
        '            PE_Video video={};\n'
        '            if(PE_current_console(&video) || !video.v_baseAddr || video.v_baseAddr>0xffffffffull ||\n'
        '               video.v_width!=1440 || video.v_height!=3200 || video.v_depth!=32 || video.v_rotate ||\n'
        '               video.v_rowBytes<uint64_t(video.v_width)*4 || video.v_rowBytes>0xffffu) {\n'
        '                failBits|=1u;\n'
        '            }\n'
        '            const uint32_t panelW=failBits?0u:uint32_t(video.v_width);\n'
        '            const uint32_t panelH=failBits?0u:uint32_t(video.v_height);\n'
        '            const uint32_t panelBase=failBits?0u:uint32_t(video.v_baseAddr);\n'
        '            const uint32_t panelStride=failBits?0u:uint32_t(video.v_rowBytes);\n'
        '            const uint32_t half=pipeSize(panelW/2,panelH);\n'
        '            if(!failBits && (src0!=half || src1!=half || out0!=half || out1!=half ||\n'
        '               (native_legacy_direct[22]&0x3fff3fffu)!=half || (native_legacy_direct[23]&0x3fff3fffu)!=half ||\n'
        '               outX0 || outX1>panelW/2)) {\n'
        '                failBits|=2u;\n'
        '            }\n'
        '            const uint32_t fmt0=bootFmt[0],pattern0=bootPat[0];\n'
        '            for(unsigned k=0;k<2 && !(failBits&1u);++k) {\n'
        '                const uint32_t vig=kVig[k];\n'
        '                const bool addrOk=(bootAddr[k]==panelBase) ||\n'
        '                    (k==1 && bootAddr[1]==panelBase+(panelW/2)*4 && mdp[(vig+0x08)/4]==0);\n'
        '                if(!addrOk)failBits|=4u;\n'
        '                if((bootStrideArr[k]&0xffffu)!=panelStride)failBits|=8u;\n'
        '                if((mdp[(vig+0xa04)/4]&1u) || mdp[(vig+0x170)/4])failBits|=16u;\n'
        '                if(bootFmt[k]!=fmt0 || bootPat[k]!=pattern0)failBits|=32u;\n'
        '                if(!linearRgb32(fmt0,bootOp[k],mdp[(vig+0xb4)/4]))failBits|=64u;\n'
        '            }\n'
        '            if(!failBits) {\n'
        '                for(unsigned k=0;k<2;++k)for(size_t j=0;j<sizeof(kScaleWords)/sizeof(kScaleWords[0]);++j)\n'
        '                    bootScaleWords[k][j]=mdp[(kVig[k]+kScaleWords[j])/4];\n'
        '                dpuScale=true;dpuPanelW=panelW;dpuPanelH=panelH;native_legacy_direct[24]=2;\n'
        '            } else {\n'
        '                native_legacy_direct[24]=0x100u|failBits;\n'
        '            }\n'
        '        }\n'
        '        IOLog("NativeLegacyDisplay: direct bk19 slots=%u fp16=%d gc=%d dpuScale=%d failBits=%x bootFmt=%08x bootPat=%08x bootFp16=%08x bootIova=%08x bootStride=%04x\\n",\n'
        '              kDirectSlots,dpuFp16,dpuFp16Gc,dpuScale,failBits,bootFmt[0],bootPat[0],bootFp16[0],bootIova,bootStride);\n'
        '        if(const NativeDpuBackendOps *ops=__atomic_load_n(&gDpuBackendOps,__ATOMIC_ACQUIRE)) {\n',
        'startDirect_fp16_scale_init',
    )

    # 8. snapshotLocked(): guard shownFp16 and support scaled BGRA surfaces
    text = _replace_exact(
        text,
        '        struct BeginArgs {\n'
        '            NativeLegacyDisplay *display;\n'
        '            IOMemoryDescriptor *source;\n'
        '            IOMemoryMap *bootMap;\n'
        '            uint32_t width,height,srcStride,dstRowBytes;\n'
        '            bool ok;\n'
        '        } args={this,nullptr,nullptr,0,0,0,0,false};\n'
        '        auto beginAction=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {\n'
        '            auto *a=static_cast<BeginArgs *>(a0);\n'
        '            NativeLegacyDisplay *d=a->display;\n'
        '            if(!d->directOn || d->directBoot || d->shownSlot<0 || !d->bootMapping || !d->shownStride)return kIOReturnSuccess;\n'
        '            IOMemoryDescriptor *source=d->directSlots[d->shownSlot].memory;\n'
        '            PE_Video video={};uint32_t width=0,height=0;d->getDisplayDimensions(&width,&height);\n'
        '            if(!source || PE_current_console(&video) || video.v_baseAddr!=d->bootMapping->getPhysicalAddress() ||\n'
        '               video.v_width!=width || video.v_height!=height || video.v_rowBytes<uint64_t(width)*4)return kIOReturnSuccess;\n'
        '            if(!d->snapshotPin.begin(d->shownSlot,source))return kIOReturnSuccess;\n'
        '            source->retain();\n'
        '            d->bootMapping->retain();\n'
        '            a->source=source;\n'
        '            a->bootMap=d->bootMapping;\n'
        '            a->width=width;\n'
        '            a->height=height;\n'
        '            a->srcStride=d->shownStride;\n'
        '            a->dstRowBytes=uint32_t(video.v_rowBytes);\n'
        '            a->ok=true;\n'
        '            return kIOReturnSuccess;\n'
        '        };\n'
        '        loop->runAction(beginAction,this,&args);\n'
        '        if(!args.ok)return;\n'
        '        uint8_t *out=reinterpret_cast<uint8_t *>(args.bootMap->getVirtualAddress());\n'
        '        const uint64_t outLen=args.bootMap->getLength();\n'
        '        const uint64_t rowBytes=uint64_t(args.width)*4;\n'
        '        for(uint32_t y=0;y<args.height && uint64_t(y+1)*args.dstRowBytes<=outLen;++y)\n'
        '            if(args.source->readBytes(uint64_t(y)*args.srcStride,out+uint64_t(y)*args.dstRowBytes,rowBytes)!=rowBytes)break;\n',
        '        struct BeginArgs {\n'
        '            NativeLegacyDisplay *display;\n'
        '            IOMemoryDescriptor *source;\n'
        '            IOMemoryMap *bootMap;\n'
        '            uint32_t srcW,srcH,dstW,dstH,srcStride,dstRowBytes;\n'
        '            bool fp16,ok;\n'
        '        } args={this,nullptr,nullptr,0,0,0,0,0,0,false,false};\n'
        '        auto beginAction=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {\n'
        '            auto *a=static_cast<BeginArgs *>(a0);\n'
        '            NativeLegacyDisplay *d=a->display;\n'
        '            if(!d->directOn || d->directBoot || d->shownSlot<0 || !d->bootMapping || !d->shownStride)return kIOReturnSuccess;\n'
        '            IOMemoryDescriptor *source=d->directSlots[d->shownSlot].memory;\n'
        '            PE_Video video={};uint32_t width=0,height=0;d->getDisplayDimensions(&width,&height);\n'
        '            const uint32_t sw=d->shownW?d->shownW:width,sh=d->shownH?d->shownH:height;\n'
        '            if(!source || !sw || !sh || sw>16384 || sh>16384 || PE_current_console(&video) ||\n'
        '               video.v_baseAddr!=d->bootMapping->getPhysicalAddress() ||\n'
        '               !video.v_width || !video.v_height || video.v_width>16384 || video.v_height>16384 ||\n'
        '               video.v_depth!=32 || video.v_rotate || video.v_rowBytes<uint64_t(video.v_width)*4)return kIOReturnSuccess;\n'
        '            if(!d->snapshotPin.begin(d->shownSlot,source))return kIOReturnSuccess;\n'
        '            source->retain();\n'
        '            d->bootMapping->retain();\n'
        '            a->source=source;\n'
        '            a->bootMap=d->bootMapping;\n'
        '            a->srcW=sw;a->srcH=sh;\n'
        '            a->dstW=uint32_t(video.v_width);a->dstH=uint32_t(video.v_height);\n'
        '            a->srcStride=d->shownStride;\n'
        '            a->dstRowBytes=uint32_t(video.v_rowBytes);\n'
        '            a->fp16=d->shownFp16;\n'
        '            a->ok=true;\n'
        '            return kIOReturnSuccess;\n'
        '        };\n'
        '        loop->runAction(beginAction,this,&args);\n'
        '        if(!args.ok)return;\n'
        '        uint8_t *out=reinterpret_cast<uint8_t *>(args.bootMap->getVirtualAddress());\n'
        '        const uint64_t outLen=args.bootMap->getLength();\n'
        '        const uint8_t *lut=args.fp16?halfTable():nullptr;\n'
        '        if(args.fp16 && !lut) {\n'
        '        } else if(!args.fp16 && args.srcW==args.dstW && args.srcH==args.dstH) {\n'
        '            const uint64_t rowBytes=uint64_t(args.dstW)*4;\n'
        '            for(uint32_t y=0;y<args.dstH && uint64_t(y+1)*args.dstRowBytes<=outLen;++y)\n'
        '                if(args.source->readBytes(uint64_t(y)*args.srcStride,out+uint64_t(y)*args.dstRowBytes,rowBytes)!=rowBytes)break;\n'
        '        } else {\n'
        '            const size_t bpp=args.fp16?8u:4u;\n'
        '            const size_t srcRowBytes=size_t(args.srcW)*bpp;\n'
        '            uint8_t *rowBuf=static_cast<uint8_t *>(IOMallocData(srcRowBytes));\n'
        '            if(rowBuf) {\n'
        '                uint32_t lastSy=0xffffffffu;\n'
        '                const uint64_t stepX=(uint64_t(args.srcW)<<16)/args.dstW;\n'
        '                for(uint32_t dy=0;dy<args.dstH && uint64_t(dy+1)*args.dstRowBytes<=outLen;++dy) {\n'
        '                    const uint32_t sy=uint32_t((uint64_t(dy)*args.srcH)/args.dstH);\n'
        '                    if(sy!=lastSy) {\n'
        '                        if(args.source->readBytes(uint64_t(sy)*args.srcStride,rowBuf,srcRowBytes)!=srcRowBytes)break;\n'
        '                        lastSy=sy;\n'
        '                    }\n'
        '                    volatile uint32_t *dst=reinterpret_cast<volatile uint32_t *>(out+uint64_t(dy)*args.dstRowBytes);\n'
        '                    uint64_t acc=0;\n'
        '                    if(args.fp16) {\n'
        '                        const uint64_t *in64=reinterpret_cast<const uint64_t *>(rowBuf);\n'
        '                        for(uint32_t dx=0;dx<args.dstW;++dx){\n'
        '                            const uint64_t p=in64[uint32_t(acc>>16)];\n'
        '                            const uint32_t r=uint32_t(p)&0xffffu,g=uint32_t(p>>16)&0xffffu,b=uint32_t(p>>32)&0xffffu;\n'
        '                            const uint32_t rv=(r&0x8000u)?0u:lut[r],gv=(g&0x8000u)?0u:lut[g],bv=(b&0x8000u)?0u:lut[b];\n'
        '                            dst[dx]=0xff000000u|(rv<<16)|(gv<<8)|bv;acc+=stepX;\n'
        '                        }\n'
        '                    } else {\n'
        '                        const uint32_t *in32=reinterpret_cast<const uint32_t *>(rowBuf);\n'
        '                        for(uint32_t dx=0;dx<args.dstW;++dx){dst[dx]=in32[uint32_t(acc>>16)]|0xff000000u;acc+=stepX;}\n'
        '                    }\n'
        '                }\n'
        '                __asm__ volatile("dsb sy" ::: "memory");\n'
        '                IOFreeData(rowBuf,srcRowBytes);\n'
        '            }\n'
        '        }\n',
        'snapshotLocked_fp16_scaled',
    )

    # 9. flip() + flushPipes() + restoreScale() + applyFp16Regs() + scalePipe() + flipScaled()
    text = _replace_exact(
        text,
        '    void flip(uint32_t iova,uint32_t stride,const DirectSlot *slot=nullptr) {\n'
        '        const native_dpu::UbwcInfo ubwc=(slot && slot->ubwc.active)?slot->ubwc:native_dpu::UbwcInfo{};\n'
        '        const uint32_t effStride=ubwc.active?ubwc.pixelPitch:stride;\n'
        '        shownStride=effStride;\n'
        '        if(backendActive) {\n',
        '    void flushPipes() {\n'
        '        __asm__ volatile("dsb sy" ::: "memory");\n'
        '        mdp[kCtlFlush/4]=0x3;\n'
        '        __asm__ volatile("dsb sy" ::: "memory");\n'
        '        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);\n'
        '    }\n'
        '    void restoreScale() {\n'
        '        if(!programmedScale)return;\n'
        '        for(unsigned k=0;k<2;++k)for(size_t j=0;j<sizeof(kScaleWords)/sizeof(kScaleWords[0]);++j)\n'
        '            mdp[(kVig[k]+kScaleWords[j])/4]=bootScaleWords[k][j];\n'
        '        programmedScale=false;prevScaledFp16=false;\n'
        '    }\n'
        '    void applyFp16Regs(bool isFp16) {\n'
        '        if(isFp16) {\n'
        '            hasBackendLayout=false;\n'
        '            for(unsigned k=0;k<2;++k) {\n'
        '                mdp[(kVig[k]+0x30)/4]=0x337ffu;\n'
        '                mdp[(kVig[k]+0x34)/4]=0x03010002u;\n'
        '                mdp[(kVig[k]+0x200)/4]=dpuFp16Gc?(1u<<4):0u;\n'
        '            }\n'
        '            curFp16=true;\n'
        '        } else if(curFp16) {\n'
        '            for(unsigned k=0;k<2;++k) {\n'
        '                mdp[(kVig[k]+0x30)/4]=bootFmt[k];\n'
        '                mdp[(kVig[k]+0x34)/4]=bootPat[k];\n'
        '                mdp[(kVig[k]+0x200)/4]=bootFp16[k];\n'
        '            }\n'
        '            curFp16=false;\n'
        '        }\n'
        '    }\n'
        '    void flip(uint32_t iova,uint32_t stride,const DirectSlot *slot=nullptr,bool isFp16=false) {\n'
        '        const native_dpu::UbwcInfo ubwc=(slot && slot->ubwc.active)?slot->ubwc:native_dpu::UbwcInfo{};\n'
        '        const uint32_t effStride=ubwc.active?ubwc.pixelPitch:stride;\n'
        '        shownStride=effStride;\n'
        '        if(backendActive && !isFp16 && ubwc.active) {\n'
        '            restoreScale();\n'
        '            applyFp16Regs(false);\n',
        'flip_signature',
    )
    text = _replace_exact(
        text,
        '        if(ubwc.active) {\n'
        '            // Never scan out compressed UBWC pixels on the linear fallback register path.\n'
        '            return;\n'
        '        }\n'
        '        for(uint32_t vig:kVig){mdp[(vig+0x14)/4]=iova;mdp[(vig+0x24)/4]=effStride&0xffff;}\n'
        '        __asm__ volatile("dsb sy" ::: "memory");\n'
        '        mdp[kCtlFlush/4]=0x3;\n'
        '        __asm__ volatile("dsb sy" ::: "memory");\n'
        '        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);\n'
        '    }\n',
        '        if(ubwc.active) {\n'
        '            // Never scan out compressed UBWC pixels on the linear fallback register path.\n'
        '            return;\n'
        '        }\n'
        '        restoreScale();\n'
        '        applyFp16Regs(isFp16);\n'
        '        for(unsigned k=0;k<2;++k) {\n'
        '            const uint32_t addrOff=bootAddr[k]-bootAddr[0];\n'
        '            mdp[(kVig[k]+0x14)/4]=iova+(isFp16?addrOff*2u:addrOff);\n'
        '            mdp[(kVig[k]+0x24)/4]=(bootStrideArr[k]&0xffff0000u)|(effStride&0xffffu);\n'
        '        }\n'
        '        flushPipes();\n'
        '    }\n'
        '    // Geometry changes only on entry to scaled mode or format switch, never on every frame.\n'
        '    void scalePipe(uint32_t vig,uint32_t bootOpVal,uint32_t srcX,uint32_t srcW,uint32_t srcH,uint32_t dstW,uint32_t dstH,uint32_t outX,uint32_t outY) {\n'
        '        const uint32_t size=pipeSize(srcW,srcH),out=pipeSize(dstW,dstH);\n'
        '        mdp[(vig+0x08)/4]=srcX;\n'
        '        mdp[(vig+0x00)/4]=size;\n'
        '        mdp[(vig+0x0c)/4]=out;\n'
        '        mdp[(vig+0x10)/4]=(outY<<16)|outX;\n'
        '        // Enable SW pixel extension override (MDSS_MDP_OP_PE_OVERRIDE) so SW_PIX_EXT registers take effect.\n'
        '        mdp[(vig+0x38)/4]=bootOpVal|(1u<<31);\n'
        '        for(uint32_t pe=0x100;pe<=0x120;pe+=0x10) {\n'
        '            mdp[(vig+pe)/4]=0;mdp[(vig+pe+4)/4]=0;mdp[(vig+pe+8)/4]=size;\n'
        '        }\n'
        '        const uint32_t sc=vig+0xa00;\n'
        '        const uint32_t stepX=phaseStep(srcW,dstW),stepY=phaseStep(srcH,dstH);\n'
        '        mdp[(sc+0x10)/4]=stepX;mdp[(sc+0x14)/4]=stepY;\n'
        '        mdp[(sc+0x18)/4]=stepX;mdp[(sc+0x1c)/4]=stepY;\n'
        '        mdp[(sc+0x20)/4]=0x02040204; // QSEED >= 3: X0=4, Y0=2, X1=4, Y1=2.\n'
        '        mdp[(sc+0x40)/4]=size;mdp[(sc+0x44)/4]=size;mdp[(sc+0x48)/4]=out;\n'
        '        for(uint32_t phase=0x90;phase<=0x9c;phase+=4)mdp[(sc+phase)/4]=0;\n'
        '        // Linux scaler3: RGB, bilinear RGB (3), blend (1), enabled; alpha bit read from active format reg.\n'
        '        const bool alpha=(mdp[(vig+0x30)/4]&(1u<<8))!=0;\n'
        '        mdp[(sc+0x04)/4]=(1u<<31)|(3u<<16)|(1u<<14)|1u|(alpha?((1u<<29)|(1u<<10)):0);\n'
        '    }\n'
        '    void letterboxPipe(uint32_t vig,uint32_t bootOpVal,uint32_t srcX,uint32_t srcW,uint32_t srcH,uint32_t outX,uint32_t outY) {\n'
        '        const uint32_t size=pipeSize(srcW,srcH);\n'
        '        mdp[(vig+0x08)/4]=srcX;\n'
        '        mdp[(vig+0x00)/4]=size;\n'
        '        mdp[(vig+0x0c)/4]=size;\n'
        '        mdp[(vig+0x10)/4]=(outY<<16)|outX;\n'
        '        mdp[(vig+0x38)/4]=bootOpVal&~(1u<<31);\n'
        '        mdp[(vig+0xa04)/4]=0u;\n'
        '    }\n'
        '    void flipScaled(uint32_t iova,uint32_t stride,uint32_t canvasW,uint32_t canvasH,const DirectSlot *slot=nullptr,bool isFp16=false) {\n'
        '        const native_dpu::UbwcInfo ubwc=(slot && slot->ubwc.active)?slot->ubwc:native_dpu::UbwcInfo{};\n'
        '        const uint32_t effStride=ubwc.active?ubwc.pixelPitch:stride;\n'
        '        const uint32_t outW=dpuPanelW,outH=dpuPanelH,padX=0u,padY=0u;\n'
        '        if(backendActive && !isFp16 && ubwc.active) {\n'
        '            if(const NativeDpuBackendOps *ops=__atomic_load_n(&gDpuBackendOps,__ATOMIC_ACQUIRE)) {\n'
        '                if(ops->present) {\n'
        '                    native_dpu::LayerDesc layer={};\n'
        '                    layer.active=true;\n'
        '                    layer.mrEligible=!ubwc.active;\n'
        '                    layer.format=native_dpu::kFmtBgra8;\n'
        '                    layer.stride=effStride;\n'
        '                    layer.iova=iova;\n'
        '                    layer.geom={0,0,canvasW,canvasH,padX,padY,outW,outH};\n'
        '                    layer.ubwc=ubwc;\n'
        '                    if(slot)layer.surface={slot->physical,slot->midPhysical,slot->lastPhysical,slot->iova,slot->pages,0u};\n'
        '                    const auto fl=native_dpu::FetchLayout::fromLayers(&layer,1u);\n'
        '                    const bool fastFlip=hasBackendLayout && fl.matches(lastBackendLayout);\n'
        '                    if((!ops->canScanout || ops->canScanout(ops->context,&layer,1u)) &&\n'
        '                       ops->present(ops->context,&layer,1u,fastFlip,nullptr)) {\n'
        '                        shownStride=effStride;scaledW=canvasW;scaledH=canvasH;\n'
        '                        lastBackendLayout=fl;hasBackendLayout=true;\n'
        '                        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);\n'
        '                        return;\n'
        '                    }\n'
        '                    hasBackendLayout=false;\n'
        '                }\n'
        '            }\n'
        '        }\n'
        '        if(ubwc.active) {\n'
        '            // Never scan out compressed UBWC pixels on the linear scaled register path.\n'
        '            return;\n'
        '        }\n'
        '        hasBackendLayout=false;\n'
        '        // Program FP16/BGRA format regs BEFORE scalePipe() so scalePipe() reads active alpha bit.\n'
        '        applyFp16Regs(isFp16);\n'
        '        const bool reprogram=!programmedScale || canvasW!=scaledW || canvasH!=scaledH || (isFp16!=prevScaledFp16);\n'
        '        shownStride=stride;scaledW=canvasW;scaledH=canvasH;\n'
        '        for(unsigned k=0;k<2;++k) {\n'
        '            const uint32_t vig=kVig[k];\n'
        '            mdp[(vig+0x14)/4]=iova;mdp[(vig+0x24)/4]=(bootStrideArr[k]&0xffff0000u)|(stride&0xffffu);\n'
        '            if(reprogram)scalePipe(vig,bootOp[k],k?canvasW/2u:0u,canvasW/2u,canvasH,outW/2u,outH,k?0u:padX,padY);\n'
        '        }\n'
        '        programmedScale=true;prevScaledFp16=isFp16;flushPipes();\n'
        '    }\n',
        'flip_fp16_scalePipe_flipScaled',
    )

    # 10. flipStagedNow(): dispatch flipScaled or flip with isFp16 and propagate pending*
    text = _replace_exact(
        text,
        '        const OriginalLegacySwapRequest *request=stagedRequest;\n'
        '        const int slot=stagedSlot;\n'
        '        const uint32_t stride=stagedStride;\n',
        '        const OriginalLegacySwapRequest *request=stagedRequest;\n'
        '        const int slot=stagedSlot;\n'
        '        const uint32_t stride=stagedStride;\n'
        '        const bool isFp16=stagedFp16;\n'
        '        const bool dpuScaled=stagedScaled;\n'
        '        const uint32_t sw=stagedW,sh=stagedH;\n',
        'flipStagedNow_capture',
    )
    text = _replace_exact(
        text,
        '        flip(directSlots[slot].iova,stride,&directSlots[slot]);directBoot=false;\n',
        '        if(&sheng_display_standby_wait_awake)sheng_display_standby_wait_awake();\n'
        '        if(dpuScaled) {\n'
        '            flipScaled(directSlots[slot].iova,stride,sw,sh,&directSlots[slot],isFp16);\n'
        '            native_legacy_direct[25]=native_legacy_direct[25]+1;\n'
        '        } else {\n'
        '            flip(directSlots[slot].iova,stride,&directSlots[slot],isFp16);\n'
        '        }\n'
        '        directBoot=false;\n',
        'flipStagedNow_flip',
    )
    text = _replace_exact(
        text,
        '        stat(9);note(4,slot,request);noteFlipDelay(request);\n'
        '        shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;\n'
        '        latchStart=mach_absolute_time();armLatchTimer(true);\n'
        '        if(gopDirectPipeline)tryStageNext();\n'
        '    }\n',
        '        stat(9);note(4,slot,request);noteFlipDelay(request);\n'
        '        if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,3u,native_legacy_direct[18],(uint64_t)(uint32_t)slot);\n'
        '        { static uint32_t sFirstSwap=0u; if(!__atomic_exchange_n(&sFirstSwap,1u,__ATOMIC_RELAXED) && &nuwa_boot_timing_mark)nuwa_boot_timing_mark(2u,0u,"first_swap"); }\n'
        '        shadowValid=false;pendingSlot=slot;pendingFp16=isFp16;pendingScaled=dpuScaled;pendingW=sw;pendingH=sh;latchRequest=request;transferred=true;\n'
        '        latchStart=mach_absolute_time();armLatchTimer(true);\n'
        '        if(gopDirectPipeline)tryStageNext();\n'
        '    }\n',
        'flipStagedNow_pending',
    )

    # 11. tryStageNext(): guard directFault/bootFlushPending, accept FP16 and scaled surfaces (non-UBWC)
    text = _replace_exact(
        text,
        '    void tryStageNext() {\n'
        '        if(!gopDirectPipeline || !directOn || !latchRequest || stagedRequest || gpuBypass)return;\n',
        '    void tryStageNext() {\n'
        '        if(!gopDirectPipeline || !directOn || directFault || bootFlushPending || !latchRequest || stagedRequest || gpuBypass)return;\n',
        'tryStageNext_guard',
    )
    text = _replace_exact(
        text,
        '        const uint32_t format=native_legacy_surface_format(surface),planes=native_legacy_surface_planes(surface);\n'
        '        if(!memory || !memory->metaCast("IOMemoryDescriptor") ||\n'
        '           !native_legacy_surface_bounds(width,height,sourceStride,allocation,memory->getLength()) ||\n'
        '           native_legacy_surface_width(surface)<width || native_legacy_surface_height(surface)<height ||\n'
        '           !nativeBgra(format,planes))return;\n'
        '        const int slot=directSlot(surface,memory);\n'
        '        if(slot<0 || slot==shownSlot || slot==pendingSlot)return;\n'
        '        noteSurface(surface,memory);\n'
        '        stagedRequest=next;\n'
        '        stagedSlot=slot;\n'
        '        stagedStride=uint32_t(sourceStride);\n'
        '        stagedReady=false;\n',
        '        const uint32_t format=native_legacy_surface_format(surface),planes=native_legacy_surface_planes(surface);\n'
        '        const bool half=nativeHalf(format,planes);\n'
        '        const uint32_t bpp=half?8u:4u;\n'
        '        PE_Video video={};\n'
        '        if(!memory || !memory->metaCast("IOMemoryDescriptor") ||\n'
        '           !nativeScanoutFormat(format,planes) ||\n'
        '           !native_legacy_surface_bounds_bpp(width,height,bpp,sourceStride,allocation,memory->getLength()) ||\n'
        '           native_legacy_surface_width(surface)<width || native_legacy_surface_height(surface)<height ||\n'
        '           (half && !(dpuFp16 && !(sourceStride&3u) && sourceStride<=0xffffu && !planes)) ||\n'
        '           PE_current_console(&video) || !video.v_width || !video.v_height)return;\n'
        '        const uint32_t dstW=uint32_t(video.v_width),dstH=uint32_t(video.v_height);\n'
        '        const bool scaled=(width!=dstW || height!=dstH);\n'
        '        const bool dpuScaled=scaled && scaledSurface(width,height,sourceStride,dstW,dstH,half);\n'
        '        if((scaled && !dpuScaled) || sourceStride>0xffffu)return;\n'
        '        const int slot=directSlot(surface,memory);\n'
        '        if(slot<0 || slot==shownSlot || slot==pendingSlot)return;\n'
        '        if(half && directSlots[slot].ubwc.active)return;\n'
        '        noteSurface(surface,memory);\n'
        '        stagedRequest=next;\n'
        '        stagedSlot=slot;\n'
        '        stagedStride=uint32_t(sourceStride);\n'
        '        stagedFp16=half;\n'
        '        stagedScaled=dpuScaled;\n'
        '        stagedW=width;stagedH=height;\n'
        '        stagedReady=false;\n',
        'tryStageNext_fp16_scaled',
    )

    # 12. latchTick(): handle bootFlushPending, timeout recovery, scaled counters, promote pending* -> shown*
    text = _replace_exact(
        text,
        '    void latchTick() {\n'
        '        if(!latchRequest)return;\n',
        '    void latchTick() {\n'
        '        if(bootFlushPending) {\n'
        '            if(mdp[kCtlFlush/4]&0x3) {\n'
        '                uint64_t wait=0;absolutetime_to_nanoseconds(mach_absolute_time()-latchStart,&wait);\n'
        '                if(wait<50000000ull){if(latchTimer)latchTimer->setTimeoutUS(2000);return;}\n'
        '            }\n'
        '            bootFlushPending=false;shownSlot=-1;shownFp16=false;shownScaled=false;shownW=0;shownH=0;\n'
        '            if(recoveringBoot) {\n'
        '                recoveringBoot=false;pendingSlot=-1;pendingFp16=false;pendingScaled=false;pendingW=0;pendingH=0;latchRequest=nullptr;\n'
        '                transferred=false;timedKickDeferred=false;\n'
        '            }\n'
        '            kickSwapQueue();return;\n'
        '        }\n'
        '        if(!latchRequest)return;\n',
        'latchTick_bootFlushPending',
    )
    text = _replace_exact(
        text,
        '        const bool late=ns>=50000000ull;\n'
        '        if(pending && !late){armLatchTimer(false);return;}\n',
        '        const bool late=ns>=50000000ull;\n'
        '        if(pending && !late){armLatchTimer(false);return;}\n'
        '        if(pending && late) {\n'
        '            native_legacy_direct[3]=native_legacy_direct[3]+1;\n'
        '            if(pendingScaled)native_legacy_direct[27]=native_legacy_direct[27]+1;\n'
        '            if(stagedRequest)untake(stagedRequest);\n'
        '            disarmFenceWatch();if(fenceTimer)fenceTimer->cancelTimeout();fenceFor=nullptr;\n'
        '            const bool panelOff=(native_legacy_panel_off!=0u) || (&nuwa_panel_is_sleeping && nuwa_panel_is_sleeping());\n'
        '            if(!panelOff)directFault=true;\n'
        '            recoveringBoot=true;clearStaged();directToBoot();return;\n'
        '        }\n',
        'latchTick_timeout_recovery',
    )
    text = _replace_exact(
        text,
        '        if(late)native_legacy_direct[3]=native_legacy_direct[3]+1;\n',
        '        if(late)native_legacy_direct[3]=native_legacy_direct[3]+1;\n'
        '        if(pendingScaled)native_legacy_direct[26]=native_legacy_direct[26]+1;\n',
        'latchTick_scaled_count',
    )
    text = _replace_exact(
        text,
        '        const int prevShown=shownSlot;\n'
        '        shownSlot=pendingSlot;pendingSlot=-1;\n',
        '        const int prevShown=shownSlot;\n'
        '        shownSlot=pendingSlot;shownFp16=pendingFp16;shownScaled=pendingScaled;shownW=pendingW;shownH=pendingH;\n'
        '        pendingSlot=-1;pendingFp16=false;pendingScaled=false;pendingW=0;pendingH=0;\n',
        'latchTick_promote',
    )

    # 13. directToBoot(): restoreScale + restore boot FP16 regs + bootAddr/bootStrideArr + bootFlushPending
    text = _replace_exact(
        text,
        '        flip(kBootIova,kBootStride);directBoot=true;shownSlot=-1;\n'
        '        native_legacy_direct[8]=native_legacy_direct[8]+1;\n',
        '        restoreScale();\n'
        '        applyFp16Regs(false);\n'
        '        for(unsigned k=0;k<2;++k) {\n'
        '            mdp[(kVig[k]+0x14)/4]=bootAddr[k];mdp[(kVig[k]+0x24)/4]=bootStrideArr[k];\n'
        '        }\n'
        '        flushPipes();directBoot=true;bootFlushPending=true;hasBackendLayout=false;\n'
        '        shownSlot=-1;shownFp16=false;pendingFp16=false;shownScaled=false;pendingScaled=false;pendingW=0;pendingH=0;shownW=0;shownH=0;\n'
        '        latchStart=mach_absolute_time();\n'
        '        if(latchTimer)latchTimer->setTimeoutUS(500);\n'
        '        native_legacy_direct[8]=native_legacy_direct[8]+1;\n',
        'directToBoot_restore',
    )

    # 14. Predictive wakeup tuning (300us lead / 100us poll) + direct NUWA_TR_DPU (cat=4) trace hook
    text = _replace_exact(
        text,
        'extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);\n',
        'extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);\n'
        'extern "C" void nuwa_trace_event_export(uint16_t,uint16_t,uint32_t,uint64_t) __attribute__((weak_import));\n'
        'extern "C" void nuwa_boot_timing_mark(uint16_t,uint16_t,const char *) __attribute__((weak_import));\n',
        'declare_nuwa_trace_event',
    )
    text = _replace_exact(
        text,
        '        nanoseconds_to_absolutetime(300000ull,&latchLeadAbs);\n'
        '        nanoseconds_to_absolutetime(150000ull,&latchPollAbs);\n',
        '        nanoseconds_to_absolutetime(300000ull,&latchLeadAbs);\n'
        '        nanoseconds_to_absolutetime(100000ull,&latchPollAbs);\n',
        'latch_predictive_wakeup_300_100',
    )
    text = _replace_exact(
        text,
        '    void armLatchTimer(bool initial) {\n'
        '        if(!latchTimer)return;\n'
        '        if(!gopVsyncPll) {\n',
        '    void armLatchTimer(bool initial) {\n'
        '        if(!latchTimer)return;\n'
        '        if(initial && gopHwVblank) {\n'
        '            latchCoarseWake=true;\n'
        '            latchTimer->setTimeoutUS(9000);\n'
        '            return;\n'
        '        }\n'
        '        if(!gopVsyncPll) {\n',
        'armLatchTimer_hwvblank_defer',
    )
    text = _replace_exact(
        text,
        '        if(!retireSwap(request,true,confirmedTime)) {\n',
        '        if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,1u,native_legacy_swapstat[11],confirmedTime);\n'
        '        if(!retireSwap(request,true,confirmedTime)) {\n',
        'latchTick_direct_trace_cat4',
    )

    # 14. stop() & cancelSwapsAfterTimeout(): clear FP16 & scaler state cleanly
    text = _replace_exact(
        text,
        '            d->latchRequest=nullptr;d->pendingSlot=-1;d->pendingE1={};\n',
        '            d->latchRequest=nullptr;d->pendingSlot=-1;d->pendingFp16=false;d->shownFp16=false;\n'
        '            d->pendingScaled=false;d->shownScaled=false;d->pendingW=0;d->pendingH=0;d->shownW=0;d->shownH=0;\n'
        '            d->bootFlushPending=false;d->recoveringBoot=false;d->pendingE1={};\n',
        'stop_clear_state',
    )
    text = _replace_exact(
        text,
        '        latchRequest=nullptr;pendingSlot=-1;pendingE1={};\n',
        '        latchRequest=nullptr;pendingSlot=-1;pendingFp16=false;pendingScaled=false;pendingW=0;pendingH=0;\n'
        '        bootFlushPending=false;recoveringBoot=false;pendingE1={};\n',
        'cancelSwaps_clear_state',
    )

    # 15. kickOnce(): bootFlushPending guard, physical GOP blank swap, scaled bounds, FP16 + QSEED3Lite direct scanout, physical CPU fallback
    text = _replace_exact(
        text,
        '        if(enabled!=1 || !logicalPM || !bootMapping || !primary){stat(3);return;}\n'
        '        if(transferred) {\n',
        '        if(enabled!=1 || !logicalPM || !bootMapping || !primary){stat(3);return;}\n'
        '        if(bootFlushPending){stat(2);return;}\n'
        '        if(transferred) {\n',
        'kickOnce_bootFlushPending',
    )
    text = _replace_exact(
        text,
        '            // Validated blank swap (all layers disabled over black): solid-fill the actual GOP.\n'
        '            PE_Video blank={};\n'
        '            uint32_t bw=0,bh=0;getDisplayDimensions(&bw,&bh);\n'
        '            uint64_t blankLength=(uint64_t)bw*bh*4;\n'
        '            if(PE_current_console(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n'
        '               blank.v_width!=bw || blank.v_height!=bh || blank.v_depth!=32 || blank.v_rotate ||\n'
        '               !native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n'
        '                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n'
        '            }\n'
        '            if(snapshotPin.deferFallbackKickIfActive())return;\n'
        '            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}\n'
        '            directToBoot();\n',
        '            // Validated blank swap (all layers disabled over black): solid-fill the actual physical GOP.\n'
        '            PE_Video blank={};\n'
        '            if(PE_current_console(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n'
        '               !blank.v_width || !blank.v_height || blank.v_width>16384 || blank.v_height>16384 ||\n'
        '               blank.v_depth!=32 || blank.v_rotate) {\n'
        '                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n'
        '            }\n'
        '            const uint32_t bw=uint32_t(blank.v_width),bh=uint32_t(blank.v_height);\n'
        '            const uint64_t blankLength=uint64_t(bw)*bh*4;\n'
        '            if(!native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n'
        '                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n'
        '            }\n'
        '            if(snapshotPin.deferFallbackKickIfActive())return;\n'
        '            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}\n'
        '            if(!bootHandoffDone && directBoot){retireSwap(request,true,nowUs());transferred=false;return;}\n'
        '            if(!directBoot){native_legacy_fill_pixels(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),bootMapping->getLength(),blank.v_rowBytes,bw,bh,0xff000000U);__asm__ volatile("dsb sy" ::: "memory");}\n'
        '            directToBoot();\n'
        '            if(bootFlushPending)return;\n',
        'kickOnce_blank_physical_gop',
    )
    text = _replace_exact(
        text,
        '        if(!memory || !memory->metaCast("IOMemoryDescriptor") ||\n'
        '           !nativeScanoutFormat(format,planes) ||\n'
        '           !native_legacy_rect_in_bounds(srcRect,surfW,surfH) ||\n'
        '           !native_legacy_rect_in_bounds(dstRect,width,height) ||\n'
        '           !native_legacy_surface_bounds_bpp(srcRect[0]+srcRect[2],srcRect[1]+srcRect[3],bpp,sourceStride,allocation,memory->getLength()) ||\n'
        '           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n'
        '           video.v_width!=width || video.v_height!=height || video.v_depth!=32 || video.v_rotate ||\n'
        '           !native_legacy_surface_bounds(width,height,video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n'
        '            native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n'
        '        }\n'
        '        const bool nativeFull=native_legacy_is_full_rect(srcRect,width,height) &&\n'
        '            native_legacy_is_full_rect(dstRect,width,height) && surfW>=width && surfH>=height;\n',
        '        if(!memory || !memory->metaCast("IOMemoryDescriptor") ||\n'
        '           !nativeScanoutFormat(format,planes) ||\n'
        '           !native_legacy_rect_in_bounds(srcRect,surfW,surfH) ||\n'
        '           !native_legacy_rect_in_bounds(dstRect,width,height) ||\n'
        '           !native_legacy_surface_bounds_bpp(srcRect[0]+srcRect[2],srcRect[1]+srcRect[3],bpp,sourceStride,allocation,memory->getLength()) ||\n'
        '           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n'
        '           !video.v_width || !video.v_height || video.v_width>16384 || video.v_height>16384 ||\n'
        '           video.v_depth!=32 || video.v_rotate ||\n'
        '           !native_legacy_surface_bounds(uint32_t(video.v_width),uint32_t(video.v_height),video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n'
        '            native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n'
        '        }\n'
        '        const uint32_t dstW=uint32_t(video.v_width),dstH=uint32_t(video.v_height);\n'
        '        length=uint64_t(dstW)*dstH*4;\n'
        '        const bool logicalFull=native_legacy_is_full_rect(srcRect,width,height) &&\n'
        '            native_legacy_is_full_rect(dstRect,width,height) && surfW>=width && surfH>=height;\n'
        '        const bool scaled=(width!=dstW || height!=dstH);\n'
        '        const bool nativeFull=logicalFull && !scaled;\n'
        '        const bool dpuScaled=logicalFull && scaled && scaledSurface(width,height,sourceStride,dstW,dstH,half);\n',
        'kickOnce_scaled_bounds',
    )
    text = _replace_exact(
        text,
        '        if(nativeFull && directOn && !half && !gpuBypass && latchRequest)stat(5);\n'
        '        if(phase1) {\n'
        '            Phase1Write update;\n'
        '            if(obsGet(5)!=sourceStride) {\n'
        '                if(obsGet(5))obsInc(9);\n'
        '                obsSet(5,sourceStride);\n'
        '            }\n'
        '            obsSet(6,format);obsSet(7,planes);\n'
        '        }\n'
        '        if(nativeFull && directOn && !half && !gpuBypass && !latchRequest) {\n'
        '            const int slot=directSlot(surface,memory);\n'
        '            if(!gpuWrote(request,slot>=0?&directSlots[slot]:nullptr,&pendingE1)) {transferred=true;return;}\n'
        '            if(slot>=0) {\n',
        '        const bool directFmtOk=!half || (dpuFp16 && !(sourceStride&3u) && sourceStride<=0xffffu && !planes);\n'
        '        if((nativeFull || dpuScaled) && directOn && !directFault && directFmtOk && !gpuBypass && sourceStride<=0xffffu && latchRequest)stat(5);\n'
        '        if(phase1) {\n'
        '            Phase1Write update;\n'
        '            if(obsGet(5)!=sourceStride) {\n'
        '                if(obsGet(5))obsInc(9);\n'
        '                obsSet(5,sourceStride);\n'
        '            }\n'
        '            obsSet(6,format);obsSet(7,planes);\n'
        '        }\n'
        '        if(!directOn && &native_ufs_dpu_state && dpuReady(native_ufs_dpu_state))startDirect();\n'
        '        const bool dpuScaledLive=logicalFull && scaled && scaledSurface(width,height,sourceStride,dstW,dstH,half);\n'
        '        if((nativeFull || dpuScaledLive) && directOn && !directFault && directFmtOk && !gpuBypass && sourceStride<=0xffffu && !latchRequest) {\n'
        '            const int slot=directSlot(surface,memory);\n'
        '            if(!gpuWrote(request,slot>=0?&directSlots[slot]:nullptr,&pendingE1)) {transferred=true;return;}\n'
        '            if(slot>=0 && !(half && directSlots[slot].ubwc.active)) {\n',
        'kickOnce_direct_branch',
    )
    text = _replace_exact(
        text,
        '                flip(directSlots[slot].iova,uint32_t(sourceStride),&directSlots[slot]);directBoot=false;\n',
        '                if(dpuScaledLive) {\n'
        '                    flipScaled(directSlots[slot].iova,uint32_t(sourceStride),width,height,&directSlots[slot],half);\n'
        '                    native_legacy_direct[25]=native_legacy_direct[25]+1;\n'
        '                } else {\n'
        '                    flip(directSlots[slot].iova,uint32_t(sourceStride),&directSlots[slot],half);\n'
        '                }\n'
        '                directBoot=false;\n',
        'kickOnce_flip',
    )
    text = _replace_exact(
        text,
        '                stat(9);note(4,slot,request);noteFlipDelay(request);\n'
        '                shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;\n'
        '                latchStart=mach_absolute_time();armLatchTimer(true);\n'
        '                if(gopDirectPipeline)tryStageNext();\n'
        '                return;\n',
        '                stat(9);note(4,slot,request);noteFlipDelay(request);\n'
        '                if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,3u,native_legacy_direct[18],(uint64_t)(uint32_t)slot);\n'
        '                shadowValid=false;pendingSlot=slot;pendingFp16=half;pendingScaled=dpuScaledLive;pendingW=width;pendingH=height;latchRequest=request;transferred=true;\n'
        '                latchStart=mach_absolute_time();armLatchTimer(true);\n'
        '                if(gopDirectPipeline)tryStageNext();\n'
        '                return;\n',
        'kickOnce_pending',
    )
    text = _replace_exact(
        text,
        '        if(!nativeFull && directOn && fenceTimer && !latchRequest) {\n',
        '        if(!(nativeFull || dpuScaledLive) && directOn && fenceTimer && !latchRequest) {\n',
        'kickOnce_fallback_fence',
    )
    text = _replace_exact(
        text,
        '        directToBoot();\n'
        '        noteScanTaken(request,&scanBlank);\n',
        '        directToBoot();\n'
        '        if(bootFlushPending)return;\n'
        '        noteScanTaken(request,&scanBlank);\n',
        'kickOnce_fallback_bootFlushPending',
    )
    text = _replace_exact(
        text,
        '            const int blitted=native_legacy_blit_scaled(\n'
        '                reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),\n'
        '                bootMapping->getLength(),video.v_rowBytes,width,height,\n'
        '                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,\n'
        '                srcRect,dstRect,half?1:0,half?halfTable():nullptr,0xff000000U);\n',
        '            uint32_t physDstRect[4]={\n'
        '                uint32_t((uint64_t(dstRect[0])*dstW)/width),\n'
        '                uint32_t((uint64_t(dstRect[1])*dstH)/height),\n'
        '                uint32_t((uint64_t(dstRect[2])*dstW)/width),\n'
        '                uint32_t((uint64_t(dstRect[3])*dstH)/height),\n'
        '            };\n'
        '            if(physDstRect[2]==0)physDstRect[2]=1;\n'
        '            if(physDstRect[3]==0)physDstRect[3]=1;\n'
        '            if(physDstRect[0]+physDstRect[2]>dstW)physDstRect[2]=dstW>physDstRect[0]?dstW-physDstRect[0]:1;\n'
        '            if(physDstRect[1]+physDstRect[3]>dstH)physDstRect[3]=dstH>physDstRect[1]?dstH-physDstRect[1]:1;\n'
        '            const int blitted=native_legacy_blit_scaled(\n'
        '                reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),\n'
        '                bootMapping->getLength(),video.v_rowBytes,dstW,dstH,\n'
        '                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,\n'
        '                srcRect,physDstRect,half?1:0,half?halfTable():nullptr,0xff000000U);\n',
        'kickOnce_cpu_scaled_fallback',
    )

    # 16. validateSwap(): emit NUWABIN1 cat=4 op=2 on accepted swaps to enable per-frame attribution
    text = _replace_exact(
        text,
        '            addValidated(request);stat(0);note(1,-1,request);const unsigned depth=validatedCount();if(depth>native_legacy_swapstat[15])native_legacy_swapstat[15]=depth;}\n',
        '            addValidated(request);stat(0);note(1,-1,request);const unsigned depth=validatedCount();if(depth>native_legacy_swapstat[15])native_legacy_swapstat[15]=depth;\n'
        '            if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,2u,reason,(uint64_t)(uintptr_t)request);}\n',
        'validateSwap_dpu_op2',
    )

    # 17. startHardware(): default 1320x2934 logical canvas on 1440x3200 panel (overridable via fb-logical-w/h)
    text = _replace_exact(
        text,
        '            installBootDimensions((uint32_t)video.v_width,(uint32_t)video.v_height);\n'
        '            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n'
        '            valid=width==video.v_width && height==video.v_height;\n'
        '            if(valid) {\n'
        '                OSSafeReleaseNULL(bootMapping);bootMapping=mapping;mapping=nullptr;primary=video.v_display==1;\n'
        '                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);\n',
        '            uint32_t logicalW=uint32_t(video.v_width),logicalH=uint32_t(video.v_height);\n'
        '            uint32_t argW=(video.v_width==1440 && video.v_height==3200)?1320u:0u;\n'
        '            uint32_t argH=(video.v_width==1440 && video.v_height==3200)?2934u:0u;\n'
        '            PE_parse_boot_argn("fb-logical-w",&argW,sizeof(argW));\n'
        '            PE_parse_boot_argn("fb-logical-h",&argH,sizeof(argH));\n'
        '            if(argW>0 && argW<=16384 && argH>0 && argH<=16384){logicalW=argW;logicalH=argH;}\n'
        '            installBootDimensions(logicalW,logicalH);\n'
        '            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n'
        '            valid=width==logicalW && height==logicalH;\n'
        '            if(valid) {\n'
        '                OSSafeReleaseNULL(bootMapping);bootMapping=mapping;mapping=nullptr;primary=video.v_display==1;\n'
        '                valid=native_legacy_gop_mapping_observed(this,bootMapping,uint32_t(video.v_width),uint32_t(video.v_height));\n',
        'startHardware_logical_1320x2934',
    )

    text, _ = _patch_latch_backend_guard(text)
    text, _ = _patch_latch_vblank_disarm(text)
    text, _ = _patch_boot_handoff_nonblack(text)
    text, _ = _patch_vsync_suspend_guard(text)
    return text, True


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    target = Path(sys.argv[1]) if len(sys.argv) > 1 else root / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp'
    if not target.is_file():
        raise SystemExit(f'apply_nuwa_dpu_fp16: missing target {target}')
    _isolate_if_symlink(target)
    for anc in (target.parent, *target.parents):
        if (anc / '.git').exists():
            raise SystemExit(f'apply_nuwa_dpu_fp16: refusing to patch git checkout in-place: {anc}')
        if anc.name == 'tree':
            break
    original = target.read_text(encoding='utf-8')
    patched, changed = patch_text(original)
    if changed:
        target.write_text(patched, encoding='utf-8')
        print(f'apply_nuwa_dpu_fp16: patched {target}')
    else:
        print(f'apply_nuwa_dpu_fp16: already patched {target}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
