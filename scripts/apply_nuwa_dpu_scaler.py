#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Apply SM8550 DPU 9.0 QSEED3Lite hardware scaling + logical 1242x2760 canvas to staged NativeLegacyDisplay.cpp.

Upstream reference:
- pubglite55/UniXNU-nuwa patches/gopframebuffer/0001-scaled-fullframe-swap.patch (BSD-2-Clause-Patent)
- pubglite55/UniXNU-nuwa patches/gopframebuffer/0005-dpu-scaler.patch (BSD-2-Clause-Patent)
Adapted cleanly for UniXNU/drivers/GopFramebuffer@85d0873 (preserving HW VBlank IRQ, standby hooks,
COM3 trace hooks, and scaled COM3 snap support) with zero extra default BOOT_ARGS.
"""


def _replace_exact(text: str, old: str, new: str, label: str, count: int = 1) -> str:
    actual = text.count(old)
    if actual != count:
        raise ValueError(f"apply_nuwa_dpu_scaler: anchor {label!r} count {actual} != {count}")
    return text.replace(old, new, count)


def apply_dpu_scaler(src: str) -> str:
    # 1. Expand native_legacy_direct[14] -> [32] and define kScaleWords[]
    src = _replace_exact(
        src,
        'extern "C" {volatile uint32_t native_legacy_direct[14]; volatile uint64_t native_legacy_last_display_wait;}',
        'extern "C" {volatile uint32_t native_legacy_direct[32]; volatile uint64_t native_legacy_last_display_wait; extern volatile uint32_t nuwa_dsp_rej_req[16] __attribute__((weak_import));}\n'
        '// DPU 9.0 QSEED3Lite words modified in scaled/letterbox mode and restored on return to boot GOP.\n'
        '// Letterbox reference: pubglite55-UniXNU-nuwa/patches/adrenometal/0004-scanout-letterbox.patch (BSD-2-Clause-Patent).\n'
        'static constexpr uint32_t kScaleWords[]={0x00,0x08,0x0c,0x10,0x38,0x100,0x104,0x108,0x110,0x114,0x118,0x120,0x124,0x128,\n'
        '    0xa10,0xa14,0xa18,0xa1c,0xa20,0xa40,0xa44,0xa48,0xa90,0xa94,0xa98,0xa9c,0xa04};',
        "native_legacy_direct[14]",
    )

    # 2. Add stagedScaled/stagedW/stagedH and pendingW/pendingH/shownW/shownH
    src = _replace_exact(
        src,
        "    bool stagedReady=false;\n",
        "    bool stagedReady=false,stagedScaled=false;\n"
        "    uint32_t stagedW=0,stagedH=0,pendingW=0,pendingH=0,shownW=0,shownH=0;\n",
        "stagedReady fields",
    )
    src = _replace_exact(
        src,
        "    void clearStaged() {\n"
        "        stagedRequest=nullptr;stagedSlot=-1;stagedStride=0;stagedReady=false;\n",
        "    void clearStaged() {\n"
        "        stagedRequest=nullptr;stagedSlot=-1;stagedStride=0;stagedReady=false;stagedScaled=false;\n"
        "        stagedW=0;stagedH=0;\n",
        "clearStaged",
    )

    # 3. Let hwVblankTick also advance bootFlushPending
    src = _replace_exact(
        src,
        "        if(latchRequest){if(latchTimer)latchTimer->cancelTimeout();latchTick();}\n",
        "        if(latchRequest || bootFlushPending){if(latchTimer)latchTimer->cancelTimeout();latchTick();}\n",
        "hwVblankTick bootFlushPending",
    )

    # 4. Scaler state & pure helper methods next to kVig
    src = _replace_exact(
        src,
        "    static constexpr uint32_t kVig[2]={0x4000,0x6000},kCtlFlush=0x15018,kBootIova=0xb8000000U,kBootStride=0x1680;\n",
        "    // SM8550 DPU 9.0 QSEED3Lite hardware scaling + centered 1:1 letterbox (default for 1284x2778 on 1440x3200).\n"
        "    // Letterbox disables QSEED3Lite (0xa04=0) and places 1284x2778 pixel-for-pixel at (78,211) with pure black borders.\n"
        "    bool dpuScale=false,dpuLetterbox=true,programmedScale=false,pendingScaled=false,shownScaled=false;\n"
        "    bool bootFlushPending=false,recoveringBoot=false,directFault=false;\n"
        "    uint32_t dpuPanelW=0,dpuPanelH=0,scaledW=0,scaledH=0;\n"
        "    uint32_t bootScaleWords[2][sizeof(kScaleWords)/sizeof(kScaleWords[0])]={};\n"
        "    uint32_t bootAddr[2]={},bootStride[2]={},bootOp[2]={};\n"
        "    static constexpr uint32_t pipeSize(uint32_t w,uint32_t h) {return (h<<16)|w;}\n"
        "    static constexpr uint32_t phaseStep(uint32_t src,uint32_t dst) {return uint32_t((uint64_t(src)<<21)/dst);}\n"
        "    static bool dpuReady(uint32_t state) {return (state&0xffffff00u)==0x80000000u;}\n"
        "    static bool linearRgb32(uint32_t format,uint32_t op,uint32_t decimation) {\n"
        "        constexpr uint32_t unsupported=(3u<<30)|(3u<<23)|(1u<<22)|(3u<<19)|(1u<<18)|(1u<<11);\n"
        "        return !(format&unsupported) && ((format>>9)&3u)==3u && (format&0x3fu)==0x3fu &&\n"
        "               !(op&((1u<<22)|(1u<<14)|(1u<<13)|1u)) && !decimation;\n"
        "    }\n"
        "    bool scaledSurface(uint32_t w,uint32_t h,uint64_t stride,uint32_t dstW,uint32_t dstH) const {\n"
        "        return dpuScale && w && h && !(w&1u) && w<=dpuPanelW && h<=dpuPanelH && dstW==dpuPanelW && dstH==dpuPanelH &&\n"
        "               stride>=uint64_t(w)*4 && stride<=0xffffu && !(stride&3u);\n"
        "    }\n"
        "    static constexpr uint32_t kVig[2]={0x4000,0x6000},kCtlFlush=0x15018,kBootIova=0xb8000000U,kBootStride=0x1680;\n",
        "kVig scaler fields",
    )

    # 5. startDirect(): capture firmware pipe/mixer topology & arm QSEED3Lite scaler
    src = _replace_exact(
        src,
        "        native_legacy_e1_stats[0]=gopSurfaceFence?1ull:0ull;\n"
        "        directOn=true;\n"
        "        __atomic_store_n(&gDirectDisplay,this,__ATOMIC_RELEASE);\n"
        "    }\n",
        "        native_legacy_e1_stats[0]=gopSurfaceFence?1ull:0ull;\n"
        "        for(unsigned k=0;k<2;++k) {\n"
        "            bootAddr[k]=mdp[(kVig[k]+0x14)/4];bootStride[k]=mdp[(kVig[k]+0x24)/4];bootOp[k]=mdp[(kVig[k]+0x38)/4];\n"
        "        }\n"
        "        native_legacy_direct[30]=bootAddr[0];native_legacy_direct[31]=bootStride[0];\n"
        "        const uint32_t src0=mdp[(kVig[0]+0x00)/4],out0=mdp[(kVig[0]+0x0c)/4];\n"
        "        const uint32_t src1=mdp[(kVig[1]+0x00)/4],out1=mdp[(kVig[1]+0x0c)/4];\n"
        "        native_legacy_direct[16]=src0;native_legacy_direct[17]=out0;\n"
        "        native_legacy_direct[18]=src1;native_legacy_direct[19]=out1;\n"
        "        native_legacy_direct[20]=mdp[(kVig[0]+0xa04)/4];native_legacy_direct[21]=mdp[(kVig[1]+0xa04)/4];\n"
        "        native_legacy_direct[22]=mdp[(0x44000+0x04)/4];native_legacy_direct[23]=mdp[(0x45000+0x04)/4];\n"
        "        unsigned scale=1;PE_parse_boot_argn(\"dpu-scale\",&scale,sizeof scale);\n"
        "        unsigned lbox=1;PE_parse_boot_argn(\"dpu-letterbox\",&lbox,sizeof lbox);\n"
        "        dpuLetterbox=(lbox!=0);\n"
        "        const uint32_t outX0=mdp[(kVig[0]+0x10)/4],outX1=mdp[(kVig[1]+0x10)/4];\n"
        "        native_legacy_direct[28]=outX0;native_legacy_direct[29]=outX1;\n"
        "        if(scale!=0) {\n"
        "            native_legacy_direct[24]=1;\n"
        "            uint32_t failBits=0;\n"
        "            PE_Video video={};\n"
        "            if(PE_current_console(&video) || !video.v_baseAddr || video.v_baseAddr>0xffffffffull ||\n"
        "               video.v_width!=1440 || video.v_height!=3200 || video.v_depth!=32 || video.v_rotate ||\n"
        "               video.v_rowBytes<uint64_t(video.v_width)*4 || video.v_rowBytes>0xffffu) {\n"
        "                failBits|=1u;\n"
        "            }\n"
        "            const uint32_t panelW=failBits?0u:uint32_t(video.v_width);\n"
        "            const uint32_t panelH=failBits?0u:uint32_t(video.v_height);\n"
        "            const uint32_t panelBase=failBits?0u:uint32_t(video.v_baseAddr);\n"
        "            const uint32_t panelStride=failBits?0u:uint32_t(video.v_rowBytes);\n"
        "            const uint32_t half=pipeSize(panelW/2,panelH);\n"
        "            if(!failBits && (src0!=half || src1!=half || out0!=half || out1!=half ||\n"
        "               (native_legacy_direct[22]&0x3fff3fffu)!=half || (native_legacy_direct[23]&0x3fff3fffu)!=half ||\n"
        "               outX0 || outX1>panelW/2)) {\n"
        "                failBits|=2u;\n"
        "            }\n"
        "            const uint32_t fmt0=mdp[(kVig[0]+0x30)/4],pattern0=mdp[(kVig[0]+0x34)/4];\n"
        "            for(unsigned k=0;k<2 && !(failBits&1u);++k) {\n"
        "                const uint32_t vig=kVig[k];\n"
        "                const bool addrOk=(bootAddr[k]==panelBase) ||\n"
        "                    (k==1 && bootAddr[1]==panelBase+(panelW/2)*4 && mdp[(vig+0x08)/4]==0);\n"
        "                if(!addrOk)failBits|=4u;\n"
        "                if((bootStride[k]&0xffffu)!=panelStride)failBits|=8u;\n"
        "                if((mdp[(vig+0xa04)/4]&1u) || mdp[(vig+0x170)/4])failBits|=16u;\n"
        "                if(mdp[(vig+0x30)/4]!=fmt0 || mdp[(vig+0x34)/4]!=pattern0)failBits|=32u;\n"
        "                if(!linearRgb32(fmt0,bootOp[k],mdp[(vig+0xb4)/4]))failBits|=64u;\n"
        "            }\n"
        "            if(!failBits) {\n"
        "                for(unsigned k=0;k<2;++k)for(unsigned j=0;j<sizeof(kScaleWords)/sizeof(kScaleWords[0]);++j)\n"
        "                    bootScaleWords[k][j]=mdp[(kVig[k]+kScaleWords[j])/4];\n"
        "                dpuScale=true;dpuPanelW=panelW;dpuPanelH=panelH;native_legacy_direct[24]=2;\n"
        "            } else {\n"
        "                native_legacy_direct[24]=0x100u|failBits;\n"
        "            }\n"
        "        }\n"
        "        directOn=true;\n"
        "        __atomic_store_n(&gDirectDisplay,this,__ATOMIC_RELEASE);\n"
        "    }\n",
        "startDirect scaler probe",
    )

    # 6. snapshotLocked(): support both 1:1 and scaled direct scanout surfaces so COM3 snap works in scaled mode
    src = _replace_exact(
        src,
        "        struct BeginArgs {\n"
        "            NativeLegacyDisplay *display;\n"
        "            IOMemoryDescriptor *source;\n"
        "            IOMemoryMap *bootMap;\n"
        "            uint32_t width,height,srcStride,dstRowBytes;\n"
        "            bool ok;\n"
        "        } args={this,nullptr,nullptr,0,0,0,0,false};\n"
        "        auto beginAction=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {\n"
        "            auto *a=static_cast<BeginArgs *>(a0);\n"
        "            NativeLegacyDisplay *d=a->display;\n"
        "            if(!d->directOn || d->directBoot || d->shownSlot<0 || !d->bootMapping || !d->shownStride)return kIOReturnSuccess;\n"
        "            IOMemoryDescriptor *source=d->directSlots[d->shownSlot].memory;\n"
        "            PE_Video video={};uint32_t width=0,height=0;d->getDisplayDimensions(&width,&height);\n"
        "            if(!source || PE_current_console(&video) || video.v_baseAddr!=d->bootMapping->getPhysicalAddress() ||\n"
        "               video.v_width!=width || video.v_height!=height || video.v_rowBytes<uint64_t(width)*4)return kIOReturnSuccess;\n"
        "            if(!d->snapshotPin.begin(d->shownSlot,source))return kIOReturnSuccess;\n"
        "            source->retain();\n"
        "            d->bootMapping->retain();\n"
        "            a->source=source;\n"
        "            a->bootMap=d->bootMapping;\n"
        "            a->width=width;\n"
        "            a->height=height;\n"
        "            a->srcStride=d->shownStride;\n"
        "            a->dstRowBytes=uint32_t(video.v_rowBytes);\n"
        "            a->ok=true;\n"
        "            return kIOReturnSuccess;\n"
        "        };\n"
        "        loop->runAction(beginAction,this,&args);\n"
        "        if(!args.ok)return;\n"
        "        uint8_t *out=reinterpret_cast<uint8_t *>(args.bootMap->getVirtualAddress());\n"
        "        const uint64_t outLen=args.bootMap->getLength();\n"
        "        const uint64_t rowBytes=uint64_t(args.width)*4;\n"
        "        for(uint32_t y=0;y<args.height && uint64_t(y+1)*args.dstRowBytes<=outLen;++y)\n"
        "            if(args.source->readBytes(uint64_t(y)*args.srcStride,out+uint64_t(y)*args.dstRowBytes,rowBytes)!=rowBytes)break;\n",
        "        struct BeginArgs {\n"
        "            NativeLegacyDisplay *display;\n"
        "            IOMemoryDescriptor *source;\n"
        "            IOMemoryMap *bootMap;\n"
        "            uint32_t srcW,srcH,dstW,dstH,srcStride,dstRowBytes;\n"
        "            bool ok;\n"
        "        } args={this,nullptr,nullptr,0,0,0,0,0,0,false};\n"
        "        auto beginAction=[](OSObject *,void *a0,void *,void *,void *)->IOReturn {\n"
        "            auto *a=static_cast<BeginArgs *>(a0);\n"
        "            NativeLegacyDisplay *d=a->display;\n"
        "            if(!d->directOn || d->directBoot || d->shownSlot<0 || !d->bootMapping || !d->shownStride)return kIOReturnSuccess;\n"
        "            IOMemoryDescriptor *source=d->directSlots[d->shownSlot].memory;\n"
        "            PE_Video video={};uint32_t width=0,height=0;d->getDisplayDimensions(&width,&height);\n"
        "            const uint32_t sw=d->shownW?d->shownW:width,sh=d->shownH?d->shownH:height;\n"
        "            if(!source || !sw || !sh || sw>16384 || sh>16384 || PE_current_console(&video) ||\n"
        "               video.v_baseAddr!=d->bootMapping->getPhysicalAddress() ||\n"
        "               !video.v_width || !video.v_height || video.v_width>16384 || video.v_height>16384 ||\n"
        "               video.v_depth!=32 || video.v_rotate || video.v_rowBytes<uint64_t(video.v_width)*4)return kIOReturnSuccess;\n"
        "            if(!d->snapshotPin.begin(d->shownSlot,source))return kIOReturnSuccess;\n"
        "            source->retain();\n"
        "            d->bootMapping->retain();\n"
        "            a->source=source;\n"
        "            a->bootMap=d->bootMapping;\n"
        "            a->srcW=sw;a->srcH=sh;\n"
        "            a->dstW=uint32_t(video.v_width);a->dstH=uint32_t(video.v_height);\n"
        "            a->srcStride=d->shownStride;\n"
        "            a->dstRowBytes=uint32_t(video.v_rowBytes);\n"
        "            a->ok=true;\n"
        "            return kIOReturnSuccess;\n"
        "        };\n"
        "        loop->runAction(beginAction,this,&args);\n"
        "        if(!args.ok)return;\n"
        "        uint8_t *out=reinterpret_cast<uint8_t *>(args.bootMap->getVirtualAddress());\n"
        "        const uint64_t outLen=args.bootMap->getLength();\n"
        "        if(args.srcW==args.dstW && args.srcH==args.dstH) {\n"
        "            const uint64_t rowBytes=uint64_t(args.dstW)*4;\n"
        "            for(uint32_t y=0;y<args.dstH && uint64_t(y+1)*args.dstRowBytes<=outLen;++y)\n"
        "                if(args.source->readBytes(uint64_t(y)*args.srcStride,out+uint64_t(y)*args.dstRowBytes,rowBytes)!=rowBytes)break;\n"
        "        } else {\n"
        "            const size_t srcRowBytes=size_t(args.srcW)*4;\n"
        "            uint32_t *rowBuf=static_cast<uint32_t *>(IOMallocData(srcRowBytes));\n"
        "            if(rowBuf) {\n"
        "                uint32_t lastSy=0xffffffffu;\n"
        "                const uint64_t stepX=(uint64_t(args.srcW)<<16)/args.dstW;\n"
        "                for(uint32_t dy=0;dy<args.dstH && uint64_t(dy+1)*args.dstRowBytes<=outLen;++dy) {\n"
        "                    const uint32_t sy=uint32_t((uint64_t(dy)*args.srcH)/args.dstH);\n"
        "                    if(sy!=lastSy) {\n"
        "                        if(args.source->readBytes(uint64_t(sy)*args.srcStride,rowBuf,srcRowBytes)!=srcRowBytes)break;\n"
        "                        lastSy=sy;\n"
        "                    }\n"
        "                    volatile uint32_t *dst=reinterpret_cast<volatile uint32_t *>(out+uint64_t(dy)*args.dstRowBytes);\n"
        "                    uint64_t acc=0;\n"
        "                    for(uint32_t dx=0;dx<args.dstW;++dx){dst[dx]=rowBuf[uint32_t(acc>>16)]|0xff000000u;acc+=stepX;}\n"
        "                }\n"
        "                IOFreeData(rowBuf,srcRowBytes);\n"
        "            }\n"
        "        }\n",
        "snapshotLocked scaled",
    )

    # 7. flip() -> flushPipes() + restoreScale() + scalePipe() + flipScaled() (preserving gopHwVblank!)
    src = _replace_exact(
        src,
        "    void flip(uint32_t iova,uint32_t stride) {\n"
        "        shownStride=stride;\n"
        "        for(uint32_t vig:kVig){mdp[(vig+0x14)/4]=iova;mdp[(vig+0x24)/4]=stride&0xffff;}\n"
        "        __asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
        "        mdp[kCtlFlush/4]=0x3;\n"
        "        __asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
        "        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);\n"
        "    }\n",
        "    void flushPipes() {\n"
        "        __asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
        "        mdp[kCtlFlush/4]=0x3;\n"
        "        __asm__ volatile(\"dsb sy\" ::: \"memory\");\n"
        "        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);\n"
        "    }\n"
        "    void restoreScale() {\n"
        "        if(!programmedScale)return;\n"
        "        for(unsigned k=0;k<2;++k)for(unsigned j=0;j<sizeof(kScaleWords)/sizeof(kScaleWords[0]);++j)\n"
        "            mdp[(kVig[k]+kScaleWords[j])/4]=bootScaleWords[k][j];\n"
        "        programmedScale=false;\n"
        "    }\n"
        "    void flip(uint32_t iova,uint32_t stride) {\n"
        "        shownStride=stride;\n"
        "        restoreScale();\n"
        "        for(unsigned k=0;k<2;++k) {\n"
        "            mdp[(kVig[k]+0x14)/4]=iova+(bootAddr[k]-bootAddr[0]);\n"
        "            mdp[(kVig[k]+0x24)/4]=(bootStride[k]&0xffff0000u)|(stride&0xffffu);\n"
        "        }\n"
        "        flushPipes();\n"
        "    }\n"
        "    // Geometry changes only on entry to scaled mode, never on every frame.\n"
        "    void scalePipe(uint32_t vig,uint32_t bootOpVal,uint32_t srcX,uint32_t srcW,uint32_t srcH,uint32_t dstW,uint32_t dstH) {\n"
        "        const uint32_t size=pipeSize(srcW,srcH),out=pipeSize(dstW,dstH);\n"
        "        mdp[(vig+0x08)/4]=srcX;\n"
        "        mdp[(vig+0x00)/4]=size;\n"
        "        // Enable SW pixel extension override (MDSS_MDP_OP_PE_OVERRIDE) so SW_PIX_EXT registers take effect.\n"
        "        mdp[(vig+0x38)/4]=bootOpVal|(1u<<31);\n"
        "        // OUT_XY / OUT_SIZE are the firmware's destination and remain untouched.\n"
        "        for(uint32_t pe=0x100;pe<=0x120;pe+=0x10) {\n"
        "            mdp[(vig+pe)/4]=0;mdp[(vig+pe+4)/4]=0;mdp[(vig+pe+8)/4]=size;\n"
        "        }\n"
        "        const uint32_t sc=vig+0xa00;\n"
        "        const uint32_t stepX=phaseStep(srcW,dstW),stepY=phaseStep(srcH,dstH);\n"
        "        mdp[(sc+0x10)/4]=stepX;mdp[(sc+0x14)/4]=stepY;\n"
        "        mdp[(sc+0x18)/4]=stepX;mdp[(sc+0x1c)/4]=stepY;\n"
        "        mdp[(sc+0x20)/4]=0x02040204; // QSEED >= 3: X0=4, Y0=2, X1=4, Y1=2.\n"
        "        mdp[(sc+0x40)/4]=size;mdp[(sc+0x44)/4]=size;mdp[(sc+0x48)/4]=out;\n"
        "        for(uint32_t phase=0x90;phase<=0x9c;phase+=4)mdp[(sc+phase)/4]=0;\n"
        "        // Linux scaler3: 8-bit RGB, bilinear RGB (3), blend (1), enabled.\n"
        "        const bool alpha=(mdp[(vig+0x30)/4]&(1u<<8))!=0;\n"
        "        mdp[(sc+0x04)/4]=(1u<<31)|(3u<<16)|(1u<<14)|1u|(alpha?((1u<<29)|(1u<<10)):0);\n"
        "    }\n"
        "    void letterboxPipe(uint32_t vig,uint32_t bootOpVal,uint32_t srcX,uint32_t srcW,uint32_t srcH,uint32_t outX,uint32_t outY) {\n"
        "        const uint32_t size=pipeSize(srcW,srcH);\n"
        "        mdp[(vig+0x08)/4]=srcX;\n"
        "        mdp[(vig+0x00)/4]=size;\n"
        "        mdp[(vig+0x0c)/4]=size;\n"
        "        mdp[(vig+0x10)/4]=(outY<<16)|outX;\n"
        "        mdp[(vig+0x38)/4]=bootOpVal&~(1u<<31);\n"
        "        mdp[(vig+0xa04)/4]=0u; // QSEED3Lite OFF: 1:1 physical pixel sharpness\n"
        "    }\n"
        "    void flipScaled(uint32_t iova,uint32_t stride,uint32_t canvasW,uint32_t canvasH) {\n"
        "        const bool reprogram=!programmedScale || canvasW!=scaledW || canvasH!=scaledH;\n"
        "        shownStride=stride;scaledW=canvasW;scaledH=canvasH;\n"
        "        const bool useBox=dpuLetterbox && canvasW<=dpuPanelW && canvasH<=dpuPanelH && !(canvasW&1u);\n"
        "        const uint32_t dx=useBox?(dpuPanelW-canvasW)/2u:0u;\n"
        "        const uint32_t dy=useBox?(dpuPanelH-canvasH)/2u:0u;\n"
        "        for(unsigned k=0;k<2;++k) {\n"
        "            const uint32_t vig=kVig[k];\n"
        "            mdp[(vig+0x14)/4]=iova;mdp[(vig+0x24)/4]=(bootStride[k]&0xffff0000u)|(stride&0xffffu);\n"
        "            if(reprogram) {\n"
        "                if(useBox)letterboxPipe(vig,bootOp[k],k?canvasW/2:0,canvasW/2,canvasH,k?0u:dx,dy);\n"
        "                else scalePipe(vig,bootOp[k],k?canvasW/2:0,canvasW/2,canvasH,dpuPanelW/2,dpuPanelH);\n"
        "            }\n"
        "        }\n"
        "        programmedScale=true;flushPipes();\n"
        "    }\n",
        "flip/scalePipe/flipScaled",
    )

    # 8. directSlot(): guard 8192-page array bounds cleanly
    src = _replace_exact(
        src,
        "            for(IOByteCount at=0;at<length && offset+at<memory->getLength();at+=4096)directPages[count++]=pa+at;\n"
        "            offset+=length;\n",
        "            const IOByteCount remaining=memory->getLength()-offset;\n"
        "            if(length<remaining && (length&0xfff)){ok=false;break;}\n"
        "            const IOByteCount run=length<remaining?length:remaining;\n"
        "            for(IOByteCount at=0;at<run;at+=4096) {\n"
        "                if(count==8192){ok=false;break;}\n"
        "                directPages[count++]=pa+at;\n"
        "            }\n"
        "            offset+=run;\n",
        "directSlot bounds",
    )

    # 9. flipStagedNow(): dispatch flipScaled when stagedScaled
    src = _replace_exact(
        src,
        "        const uint32_t stride=stagedStride;\n"
        "        if(phase1) {",
        "        const uint32_t stride=stagedStride;\n"
        "        const bool dpuScaled=stagedScaled;\n"
        "        const uint32_t sw=stagedW,sh=stagedH;\n"
        "        if(phase1) {",
        "flipStagedNow locals",
    )
    src = _replace_exact(
        src,
        "        flip(directSlots[slot].iova,stride);directBoot=false;\n",
        "        if(&sheng_display_standby_wait_awake)sheng_display_standby_wait_awake();\n"
        "        if(dpuScaled) {\n"
        "            flipScaled(directSlots[slot].iova,stride,sw,sh);\n"
        "            native_legacy_direct[25]=native_legacy_direct[25]+1;\n"
        "        } else {\n"
        "            flip(directSlots[slot].iova,stride);\n"
        "        }\n"
        "        directBoot=false;\n",
        "flipStagedNow flipScaled",
    )
    src = _replace_exact(
        src,
        "        shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;\n"
        "        latchStart=mach_absolute_time();armLatchTimer(true);\n"
        "        if(gopDirectPipeline)tryStageNext();\n"
        "    }\n",
        "        shadowValid=false;pendingSlot=slot;pendingScaled=dpuScaled;pendingW=sw;pendingH=sh;latchRequest=request;transferred=true;\n"
        "        latchStart=mach_absolute_time();armLatchTimer(true);\n"
        "        if(gopDirectPipeline)tryStageNext();\n"
        "    }\n",
        "flipStagedNow pendingScaled",
    )

    # 10. tryStageNext(): accept scaled logical-full surfaces when dpuScaled
    src = _replace_exact(
        src,
        "    void tryStageNext() {\n"
        "        if(!gopDirectPipeline || !directOn || !latchRequest || stagedRequest || gpuBypass)return;\n",
        "    void tryStageNext() {\n"
        "        if(!gopDirectPipeline || !directOn || directFault || bootFlushPending || !latchRequest || stagedRequest || gpuBypass)return;\n",
        "tryStageNext guard",
    )
    src = _replace_exact(
        src,
        "        if(!memory || !memory->metaCast(\"IOMemoryDescriptor\") ||\n"
        "           !native_legacy_surface_bounds(width,height,sourceStride,allocation,memory->getLength()) ||\n"
        "           native_legacy_surface_width(surface)<width || native_legacy_surface_height(surface)<height ||\n"
        "           !nativeBgra(format,planes))return;\n"
        "        const int slot=directSlot(surface,memory);\n"
        "        if(slot<0 || slot==shownSlot || slot==pendingSlot)return;\n"
        "        noteSurface(surface,memory);\n"
        "        stagedRequest=next;\n"
        "        stagedSlot=slot;\n"
        "        stagedStride=uint32_t(sourceStride);\n"
        "        stagedReady=false;\n",
        "        PE_Video video={};\n"
        "        if(!memory || !memory->metaCast(\"IOMemoryDescriptor\") ||\n"
        "           !native_legacy_surface_bounds(width,height,sourceStride,allocation,memory->getLength()) ||\n"
        "           native_legacy_surface_width(surface)<width || native_legacy_surface_height(surface)<height ||\n"
        "           !nativeBgra(format,planes) || PE_current_console(&video) || !video.v_width || !video.v_height)return;\n"
        "        const uint32_t dstW=uint32_t(video.v_width),dstH=uint32_t(video.v_height);\n"
        "        const bool scaled=(width!=dstW || height!=dstH);\n"
        "        const bool dpuScaled=scaled && scaledSurface(width,height,sourceStride,dstW,dstH);\n"
        "        if((scaled && !dpuScaled) || sourceStride>0xffffu)return;\n"
        "        const int slot=directSlot(surface,memory);\n"
        "        if(slot<0 || slot==shownSlot || slot==pendingSlot)return;\n"
        "        noteSurface(surface,memory);\n"
        "        stagedRequest=next;\n"
        "        stagedSlot=slot;\n"
        "        stagedStride=uint32_t(sourceStride);\n"
        "        stagedScaled=dpuScaled;\n"
        "        stagedW=width;stagedH=height;\n"
        "        stagedReady=false;\n",
        "tryStageNext scaled",
    )

    # 11. latchTick(): handle bootFlushPending, scaled timeout recovery, and scaled latch counter
    src = _replace_exact(
        src,
        "    void latchTick() {\n"
        "        if(!latchRequest)return;\n",
        "    void latchTick() {\n"
        "        if(bootFlushPending) {\n"
        "            if(mdp[kCtlFlush/4]&0x3) {\n"
        "                uint64_t wait=0;absolutetime_to_nanoseconds(mach_absolute_time()-latchStart,&wait);\n"
        "                if(wait<50000000ull){latchTimer->setTimeoutUS(2000);return;}\n"
        "            }\n"
        "            bootFlushPending=false;shownSlot=-1;shownScaled=false;shownW=0;shownH=0;\n"
        "            if(recoveringBoot) {\n"
        "                recoveringBoot=false;pendingSlot=-1;pendingScaled=false;pendingW=0;pendingH=0;latchRequest=nullptr;\n"
        "                transferred=false;timedKickDeferred=false;\n"
        "            }\n"
        "            kickSwapQueue();return;\n"
        "        }\n"
        "        if(!latchRequest)return;\n",
        "latchTick bootFlushPending",
    )
    src = _replace_exact(
        src,
        "        const bool pending=(flush&0x3)!=0, late=ns>=50000000ull;\n"
        "        if(pending && !late){armLatchTimer(false);return;}\n",
        "        const bool pending=(flush&0x3)!=0, late=ns>=50000000ull;\n"
        "        if(pending && !late){armLatchTimer(false);return;}\n"
        "        if(pending && late) {\n"
        "            native_legacy_direct[3]=native_legacy_direct[3]+1;\n"
        "            if(pendingScaled)native_legacy_direct[27]=native_legacy_direct[27]+1;\n"
        "            directFault=true;recoveringBoot=true;clearStaged();directToBoot();return;\n"
        "        }\n",
        "latchTick timeout recovery",
    )
    src = _replace_exact(
        src,
        "        if(late)native_legacy_direct[3]=native_legacy_direct[3]+1;\n",
        "        if(late)native_legacy_direct[3]=native_legacy_direct[3]+1;\n"
        "        if(pendingScaled)native_legacy_direct[26]=native_legacy_direct[26]+1;\n",
        "latchTick scaled count",
    )
    src = _replace_exact(
        src,
        "        shownSlot=pendingSlot;pendingSlot=-1;\n",
        "        shownSlot=pendingSlot;pendingSlot=-1;shownScaled=pendingScaled;pendingScaled=false;shownW=pendingW;shownH=pendingH;pendingW=0;pendingH=0;\n",
        "latchTick shownScaled",
    )

    # 12. directToBoot(): restoreScale + bootAddr/bootStride + bounded bootFlushPending
    src = _replace_exact(
        src,
        "        flip(kBootIova,kBootStride);directBoot=true;shownSlot=-1;\n"
        "        native_legacy_direct[8]=native_legacy_direct[8]+1;\n",
        "        restoreScale();\n"
        "        for(unsigned k=0;k<2;++k) {\n"
        "            mdp[(kVig[k]+0x14)/4]=bootAddr[k];mdp[(kVig[k]+0x24)/4]=bootStride[k];\n"
        "        }\n"
        "        flushPipes();directBoot=true;bootFlushPending=true;\n"
        "        latchStart=mach_absolute_time();\n"
        "        if(latchTimer)latchTimer->setTimeoutUS(500);\n"
        "        native_legacy_direct[8]=native_legacy_direct[8]+1;\n",
        "directToBoot restore",
    )

    # 13. stop(): reset scaler flags
    src = _replace_exact(
        src,
        "            d->latchRequest=nullptr;d->pendingSlot=-1;d->pendingE1={};\n",
        "            d->latchRequest=nullptr;d->pendingSlot=-1;d->pendingScaled=false;d->shownScaled=false;\n"
        "            d->pendingW=0;d->pendingH=0;d->shownW=0;d->shownH=0;\n"
        "            d->bootFlushPending=false;d->recoveringBoot=false;d->pendingE1={};\n",
        "stop reset",
    )

    # 14. kickOnce(): bootFlushPending guard, physical GOP blank swap, scaled validation, flipScaled, and physical-panel CPU fallback
    src = _replace_exact(
        src,
        "        if(enabled!=1 || !logicalPM || !bootMapping || !primary){stat(3);return;}\n"
        "        if(transferred) {\n",
        "        if(enabled!=1 || !logicalPM || !bootMapping || !primary){stat(3);return;}\n"
        "        if(bootFlushPending){stat(2);return;}\n"
        "        if(transferred) {\n",
        "kickOnce bootFlushPending",
    )
    src = _replace_exact(
        src,
        "            // Validated blank swap (all layers disabled over black): solid-fill the actual GOP.\n"
        "            PE_Video blank={};\n"
        "            uint32_t bw=0,bh=0;getDisplayDimensions(&bw,&bh);\n"
        "            uint64_t blankLength=(uint64_t)bw*bh*4;\n"
        "            if(PE_current_console(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n"
        "               blank.v_width!=bw || blank.v_height!=bh || blank.v_depth!=32 || blank.v_rotate ||\n"
        "               !native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n"
        "                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n"
        "            }\n"
        "            if(snapshotPin.deferFallbackKickIfActive())return;\n"
        "            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}\n"
        "            directToBoot();\n",
        "            // Validated blank swap (all layers disabled over black): solid-fill the actual physical GOP.\n"
        "            PE_Video blank={};\n"
        "            if(PE_current_console(&blank) || blank.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n"
        "               !blank.v_width || !blank.v_height || blank.v_width>16384 || blank.v_height>16384 ||\n"
        "               blank.v_depth!=32 || blank.v_rotate) {\n"
        "                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n"
        "            }\n"
        "            const uint32_t bw=uint32_t(blank.v_width),bh=uint32_t(blank.v_height);\n"
        "            const uint64_t blankLength=uint64_t(bw)*bh*4;\n"
        "            if(!native_legacy_surface_bounds(bw,bh,blank.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n"
        "                native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n"
        "            }\n"
        "            if(snapshotPin.deferFallbackKickIfActive())return;\n"
        "            if(!native_legacy_prepare_scanout()) {native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;}\n"
        "            directToBoot();\n"
        "            if(bootFlushPending)return;\n",
        "kickOnce blank physical GOP",
    )
    src = _replace_exact(
        src,
        "        if(!memory || !memory->metaCast(\"IOMemoryDescriptor\") ||\n"
        "           !nativeScanoutFormat(format,planes) ||\n"
        "           !native_legacy_rect_in_bounds(srcRect,surfW,surfH) ||\n"
        "           !native_legacy_rect_in_bounds(dstRect,width,height) ||\n"
        "           !native_legacy_surface_bounds_bpp(srcRect[0]+srcRect[2],srcRect[1]+srcRect[3],bpp,sourceStride,allocation,memory->getLength()) ||\n"
        "           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n"
        "           video.v_width!=width || video.v_height!=height || video.v_depth!=32 || video.v_rotate ||\n"
        "           !native_legacy_surface_bounds(width,height,video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n"
        "            native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n"
        "        }\n"
        "        const bool nativeFull=native_legacy_is_full_rect(srcRect,width,height) &&\n"
        "            native_legacy_is_full_rect(dstRect,width,height) && surfW>=width && surfH>=height;\n",
        "        if(!memory || !memory->metaCast(\"IOMemoryDescriptor\") ||\n"
        "           !nativeScanoutFormat(format,planes) ||\n"
        "           !native_legacy_rect_in_bounds(srcRect,surfW,surfH) ||\n"
        "           !native_legacy_rect_in_bounds(dstRect,width,height) ||\n"
        "           !native_legacy_surface_bounds_bpp(srcRect[0]+srcRect[2],srcRect[1]+srcRect[3],bpp,sourceStride,allocation,memory->getLength()) ||\n"
        "           PE_current_console(&video) || video.v_baseAddr!=bootMapping->getPhysicalAddress() ||\n"
        "           !video.v_width || !video.v_height || video.v_width>16384 || video.v_height>16384 ||\n"
        "           video.v_depth!=32 || video.v_rotate ||\n"
        "           !native_legacy_surface_bounds(uint32_t(video.v_width),uint32_t(video.v_height),video.v_rowBytes,bootMapping->getLength(),bootMapping->getLength())) {\n"
        "            native_legacy_transfer_observed(kIOReturnNotReady,request,0);return;\n"
        "        }\n"
        "        const uint32_t dstW=uint32_t(video.v_width),dstH=uint32_t(video.v_height);\n"
        "        length=uint64_t(dstW)*dstH*4;\n"
        "        const bool logicalFull=native_legacy_is_full_rect(srcRect,width,height) &&\n"
        "            native_legacy_is_full_rect(dstRect,width,height) && surfW>=width && surfH>=height;\n"
        "        const bool scaled=(width!=dstW || height!=dstH);\n"
        "        const bool nativeFull=logicalFull && !scaled;\n"
        "        const bool dpuScaled=logicalFull && scaled && scaledSurface(width,height,sourceStride,dstW,dstH);\n",
        "kickOnce scaled bounds",
    )
    src = _replace_exact(
        src,
        "        if(nativeFull && directOn && !half && !gpuBypass && latchRequest)stat(5);\n",
        "        if((nativeFull || dpuScaled) && directOn && !directFault && !half && !gpuBypass && sourceStride<=0xffffu && latchRequest)stat(5);\n",
        "kickOnce stat5",
    )
    src = _replace_exact(
        src,
        "        if(!directOn && &native_ufs_dpu_state && (native_ufs_dpu_state>>31))startDirect();\n"
        "        if(nativeFull && directOn && !half && !gpuBypass && !latchRequest) {\n",
        "        if(!directOn && &native_ufs_dpu_state && dpuReady(native_ufs_dpu_state))startDirect();\n"
        "        const bool dpuScaledLive=logicalFull && scaled && scaledSurface(width,height,sourceStride,dstW,dstH);\n"
        "        if((nativeFull || dpuScaledLive) && directOn && !directFault && !half && !gpuBypass && sourceStride<=0xffffu && !latchRequest) {\n",
        "kickOnce direct branch",
    )
    src = _replace_exact(
        src,
        "                flip(directSlots[slot].iova,uint32_t(sourceStride));directBoot=false;\n",
        "                if(dpuScaledLive) {\n"
        "                    flipScaled(directSlots[slot].iova,uint32_t(sourceStride),width,height);\n"
        "                    native_legacy_direct[25]=native_legacy_direct[25]+1;\n"
        "                } else {\n"
        "                    flip(directSlots[slot].iova,uint32_t(sourceStride));\n"
        "                }\n"
        "                directBoot=false;\n",
        "kickOnce flipScaled",
    )
    src = _replace_exact(
        src,
        "                shadowValid=false;pendingSlot=slot;latchRequest=request;transferred=true;\n"
        "                latchStart=mach_absolute_time();armLatchTimer(true);\n"
        "                if(gopDirectPipeline)tryStageNext();\n"
        "                return;\n",
        "                shadowValid=false;pendingSlot=slot;pendingScaled=dpuScaledLive;pendingW=width;pendingH=height;latchRequest=request;transferred=true;\n"
        "                latchStart=mach_absolute_time();armLatchTimer(true);\n"
        "                if(gopDirectPipeline)tryStageNext();\n"
        "                return;\n",
        "kickOnce pendingScaled",
    )
    src = _replace_exact(
        src,
        "        directToBoot();\n"
        "        noteScanTaken(request,&scanBlank);\n",
        "        directToBoot();\n"
        "        if(bootFlushPending)return;\n"
        "        noteScanTaken(request,&scanBlank);\n",
        "kickOnce fallback bootFlushPending",
    )
    src = _replace_exact(
        src,
        "            const int blitted=native_legacy_blit_scaled(\n"
        "                reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),\n"
        "                bootMapping->getLength(),video.v_rowBytes,width,height,\n"
        "                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,\n"
        "                srcRect,dstRect,half?1:0,half?halfTable():nullptr,0xff000000U);\n",
        "            uint32_t physDstRect[4]={\n"
        "                uint32_t((uint64_t(dstRect[0])*dstW)/width),\n"
        "                uint32_t((uint64_t(dstRect[1])*dstH)/height),\n"
        "                uint32_t((uint64_t(dstRect[2])*dstW)/width),\n"
        "                uint32_t((uint64_t(dstRect[3])*dstH)/height),\n"
        "            };\n"
        "            if(physDstRect[2]==0)physDstRect[2]=dstW;\n"
        "            if(physDstRect[3]==0)physDstRect[3]=dstH;\n"
        "            const int blitted=native_legacy_blit_scaled(\n"
        "                reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),\n"
        "                bootMapping->getLength(),video.v_rowBytes,dstW,dstH,\n"
        "                reinterpret_cast<const void *>(source->getVirtualAddress()),source->getLength(),sourceStride,\n"
        "                srcRect,physDstRect,half?1:0,half?halfTable():nullptr,0xff000000U);\n",
        "kickOnce cpu scaled fallback",
    )

    # 15. startHardware(): default 1242x2760 logical canvas for 1440x3200 panel (zero extra BOOT_ARGS, overridable via fb-logical-w/h)
    src = _replace_exact(
        src,
        "            installBootDimensions((uint32_t)video.v_width,(uint32_t)video.v_height);\n"
        "            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n"
        "            valid=width==video.v_width && height==video.v_height;\n"
        "            if(valid) {\n"
        "                OSSafeReleaseNULL(bootMapping);bootMapping=mapping;mapping=nullptr;primary=video.v_display==1;\n"
        "                valid=native_legacy_gop_mapping_observed(this,bootMapping,width,height);\n",
        "            uint32_t logicalW=uint32_t(video.v_width),logicalH=uint32_t(video.v_height);\n"
        "            uint32_t argW=(video.v_width==1440 && video.v_height==3200)?1242u:0u;\n"
        "            uint32_t argH=(video.v_width==1440 && video.v_height==3200)?2760u:0u;\n"
        "            PE_parse_boot_argn(\"fb-logical-w\",&argW,sizeof(argW));\n"
        "            PE_parse_boot_argn(\"fb-logical-h\",&argH,sizeof(argH));\n"
        "            if(argW>0 && argW<=16384 && argH>0 && argH<=16384){logicalW=argW;logicalH=argH;}\n"
        "            installBootDimensions(logicalW,logicalH);\n"
        "            uint32_t width=0,height=0;getDisplayDimensions(&width,&height);\n"
        "            valid=width==logicalW && height==logicalH;\n"
        "            if(valid) {\n"
        "                OSSafeReleaseNULL(bootMapping);bootMapping=mapping;mapping=nullptr;primary=video.v_display==1;\n"
        "                valid=native_legacy_gop_mapping_observed(this,bootMapping,uint32_t(video.v_width),uint32_t(video.v_height));\n",
        "startHardware logical 1242x2760",
    )

    # 16. validateSwap(): capture rejected swap request fields for COM3 dpu diagnostics
    src = _replace_exact(
        src,
        "        native_legacy_swap_validation_observed(accepted,reason,request,surface);return accepted;\n",
        "        if(!accepted && request && &nuwa_dsp_rej_req[0]!=nullptr) {\n"
        "            OSObject *rs[4]={};memcpy(rs,bytes+kRequestSurfaces,sizeof(rs));\n"
        "            uint32_t sm=0;for(unsigned i=0;i<4;++i)if(rs[i])sm|=(1u<<i);\n"
        "            uint32_t rr0[4]={},rr1[4]={};memcpy(rr0,bytes+kRequestRect0,sizeof(rr0));memcpy(rr1,bytes+kRequestRect1,sizeof(rr1));\n"
        "            nuwa_dsp_rej_req[0]=reason;nuwa_dsp_rej_req[1]=sm;\n"
        "            nuwa_dsp_rej_req[2]=word(kRequestMasks);nuwa_dsp_rej_req[3]=word(kRequestMasks+4);nuwa_dsp_rej_req[4]=word(kRequestMasks+8);\n"
        "            for(unsigned i=0;i<4;++i){nuwa_dsp_rej_req[5+i]=rr0[i];nuwa_dsp_rej_req[9+i]=rr1[i];}\n"
        "            nuwa_dsp_rej_req[13]=word(kRequestOptions);nuwa_dsp_rej_req[14]=word(kRequestOptions+4);nuwa_dsp_rej_req[15]=word(kRequestOptions+8);\n"
        "        }\n"
        "        native_legacy_swap_validation_observed(accepted,reason,request,surface);return accepted;\n",
        "validateSwap reject diag",
    )

    return src
