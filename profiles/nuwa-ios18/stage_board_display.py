#!/usr/bin/env python3
"""Buildkit stage: board-display."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import (  # noqa: E402
    BOARD_ROOT, UPSTREAM_ROOT, assemble_tree, build_env, make_ctx,
    patch_apple_key_store_state, run_cmd, sync_private_copy,
)
from stage_hid_patch import prepare_sheng_hid_input  # noqa: E402


def patch_nuwa_ioa2_speaker_inputs(src: Path) -> None:
    """Add D64AP 22G100 (AID8004) VirtualAudio required 4ch Telemetry + 2ch Tap silence input streams to Speaker,
    and omit hardware 'vlme' IOAudio2 control on Speaker (let VirtualAudio own volume without first-startIO clobber)."""
    text = src.read_text()
    ctrl_old = (
        '        if (!isActuator) {\n'
        '            if (OSArray *controls = isInput ? makeMicControlsArray(selectorValue)\n'
        '                                            : makeVolumeControlsArray(volumeValue)) {'
    )
    ctrl_new = (
        '        if (isInput) {\n'
        '            if (OSArray *controls = makeMicControlsArray(selectorValue)) {'
    )
    if ctrl_old in text:
        text = text.replace(ctrl_old, ctrl_new, 1)
    if 'kTelemetryStreamID' in text:
        src.write_text(text)
        return
    replacements = [
        (
            'constexpr uint32_t kStreamID = 1u;',
            'constexpr uint32_t kStreamID = 1u;\n'
            'constexpr uint32_t kTelemetryStreamID = 2u;\n'
            'constexpr uint32_t kTapStreamID = 3u;',
        ),
        (
            'constexpr uint32_t kPropPortType = fourcc(\'p\', \'t\', \'y\', \'p\');',
            'constexpr uint32_t kPropPortType = fourcc(\'p\', \'t\', \'y\', \'p\');\n'
            'constexpr uint32_t kPropTaps = fourcc(\'t\', \'a\', \'p\', \'s\');',
        ),
        (
            'OSArray *makeStreamsArray(uint32_t channels, uint32_t terminalType) {',
            'OSDictionary *makeStreamDict(uint32_t streamID, uint32_t startCh, uint32_t channels, uint32_t terminalType, bool isTap) {\n'
            '    OSDictionary *stream = OSDictionary::withCapacity(8);\n'
            '    OSDictionary *curFmt = makeFormatDict(channels, false);\n'
            '    OSDictionary *availFmt = makeFormatDict(channels, true);\n'
            '    OSArray *availList = OSArray::withCapacity(1);\n'
            '    if (!stream || !curFmt || !availFmt || !availList) {\n'
            '        OSSafeReleaseNULL(stream); OSSafeReleaseNULL(curFmt); OSSafeReleaseNULL(availFmt); OSSafeReleaseNULL(availList);\n'
            '        return nullptr;\n'
            '    }\n'
            '    bool ok = availList->setObject(availFmt);\n'
            '    ok &= setU32(stream, "stream ID", streamID);\n'
            '    ok &= setU32(stream, "starting channel", startCh);\n'
            '    ok &= setU32(stream, "terminal type", terminalType);\n'
            '    ok &= setU32(stream, "buffer mapping options", 1u);\n'
            '    ok &= stream->setObject("current format", curFmt);\n'
            '    ok &= stream->setObject("available formats", availList);\n'
            '    if (isTap) {\n'
            '        uint32_t one = 1u;\n'
            '        if (OSData *tapsData = OSData::withBytes(&one, sizeof(one))) {\n'
            '            ok &= stream->setObject("taps", tapsData);\n'
            '            tapsData->release();\n'
            '        }\n'
            '        if (OSArray *customList = OSArray::withCapacity(1)) {\n'
            '            if (OSDictionary *entry = OSDictionary::withCapacity(7)) {\n'
            '                bool cok = setU32(entry, "property selector", kPropTaps);\n'
            '                cok &= setStr(entry, "registry key", "taps");\n'
            '                cok &= setU32(entry, "property scope", kScopeGlobal);\n'
            '                cok &= entry->setObject("property is invariant", kOSBooleanTrue);\n'
            '                cok &= entry->setObject("property is settable", kOSBooleanFalse);\n'
            '                cok &= setU32(entry, "property data type", kCustomDataRaw);\n'
            '                cok &= setU32(entry, "property qualifier data type", 0u);\n'
            '                if (cok) customList->setObject(entry);\n'
            '                entry->release();\n'
            '            }\n'
            '            ok &= stream->setObject("custom property info", customList);\n'
            '            customList->release();\n'
            '        }\n'
            '    }\n'
            '    curFmt->release(); availFmt->release(); availList->release();\n'
            '    if (!ok) { stream->release(); return nullptr; }\n'
            '    return stream;\n'
            '}\n\n'
            'OSArray *makeSpeakerInputStreamsArray() {\n'
            '    OSArray *streams = OSArray::withCapacity(2);\n'
            '    if (!streams) return nullptr;\n'
            '    OSDictionary *telem = makeStreamDict(kTelemetryStreamID, 1u, 4u, 0u, false);\n'
            '    OSDictionary *tap = makeStreamDict(kTapStreamID, 5u, 2u, 0u, true);\n'
            '    bool ok = telem && tap && streams->setObject(telem) && streams->setObject(tap);\n'
            '    OSSafeReleaseNULL(telem); OSSafeReleaseNULL(tap);\n'
            '    if (!ok) { streams->release(); return nullptr; }\n'
            '    return streams;\n'
            '}\n\n'
            'OSArray *makeStreamsArray(uint32_t channels, uint32_t terminalType) {',
        ),
        (
            '        } else {\n'
            '            setProperty("output latency", gConfig.out_latency_frames, 32);\n'
            '            setProperty("output safety offset", gConfig.out_safety_frames, 32);\n'
            '        }',
            '        } else {\n'
            '            setProperty("output latency", gConfig.out_latency_frames, 32);\n'
            '            setProperty("output safety offset", gConfig.out_safety_frames, 32);\n'
            '            if (kind == EndpointKind::Speaker) {\n'
            '                setProperty("input latency", gConfig.in_latency_frames, 32);\n'
            '                setProperty("input safety offset", gConfig.in_safety_frames, 32);\n'
            '            }\n'
            '        }',
        ),
        (
            '        if (OSArray *streams = makeStreamsArray(channels, terminal)) {\n'
            '            setProperty(isInput ? "input streams" : "output streams", streams);\n'
            '            streams->release();\n'
            '        }',
            '        if (OSArray *streams = makeStreamsArray(channels, terminal)) {\n'
            '            setProperty(isInput ? "input streams" : "output streams", streams);\n'
            '            streams->release();\n'
            '        }\n'
            '        if (kind == EndpointKind::Speaker) {\n'
            '            if (OSArray *inStreams = makeSpeakerInputStreamsArray()) {\n'
            '                setProperty("input streams", inStreams);\n'
            '                inStreams->release();\n'
            '            }\n'
            '        }',
        ),
        (
            'static void armTickCall();',
            'extern "C" void nuwa_audio_ioa2_wake(void) __attribute__((weak_import));\n'
            'static void armTickCall();\nstatic IOBufferMemoryDescriptor *gNuwaSpeakerInRings[2] = {};',
        ),
        (
            '        incServiceCounter(1u);\n'
            '        armTickCall();\n'
            '        return kIOReturnSuccess;',
            '        if (nuwa_audio_ioa2_wake) nuwa_audio_ioa2_wake();\n'
            '        incServiceCounter(1u);\n'
            '        armTickCall();\n'
            '        return kIOReturnSuccess;',
        ),
        (
            '            printf("NativeIOA2: stopIO Speaker\\n");',
            '            if (nuwa_audio_ioa2_wake) nuwa_audio_ioa2_wake();\n'
            '            printf("NativeIOA2: stopIO Speaker\\n");',
        ),
        (
            '            printf("NativeIOA2: stopIO Receiver\\n");',
            '            if (nuwa_audio_ioa2_wake) nuwa_audio_ioa2_wake();\n'
            '            printf("NativeIOA2: stopIO Receiver\\n");',
        ),
        (
            '            printf("NativeIOA2: stopIO HPMic\\n");',
            '            if (nuwa_audio_ioa2_wake) nuwa_audio_ioa2_wake();\n'
            '            printf("NativeIOA2: stopIO HPMic\\n");',
        ),
        (
            '    IOReturn getIOBufferForStream(uint32_t streamID, IOOptionBits *options,\n'
            '                                  IOMemoryDescriptor **memory) override {\n'
            '        if (streamID != kStreamID || !ringMem || !memory) {\n'
            '            return kIOReturnBadArgument;\n'
            '        }\n'
            '        if (options) *options = 0;\n'
            '        ringMem->retain();\n'
            '        *memory = ringMem;\n'
            '        incServiceCounter(5u);\n'
            '        return kIOReturnSuccess;\n'
            '    }',
            '    IOReturn getIOBufferForStream(uint32_t streamID, IOOptionBits *options,\n'
            '                                  IOMemoryDescriptor **memory) override {\n'
            '        if (!memory) return kIOReturnBadArgument;\n'
            '        IOBufferMemoryDescriptor *chosen = nullptr;\n'
            '        if (streamID == kStreamID) chosen = ringMem;\n'
            '        else if (kind == EndpointKind::Speaker && streamID == kTelemetryStreamID) chosen = gNuwaSpeakerInRings[0];\n'
            '        else if (kind == EndpointKind::Speaker && streamID == kTapStreamID) chosen = gNuwaSpeakerInRings[1];\n'
            '        if (!chosen) return kIOReturnBadArgument;\n'
            '        if (options) *options = 0;\n'
            '        chosen->retain();\n'
            '        *memory = chosen;\n'
            '        incServiceCounter(5u);\n'
            '        return kIOReturnSuccess;\n'
            '    }',
        ),
        (
            '    IOReturn setStreamActive(uint32_t streamID, uint32_t active) override {\n'
            '        (void)active;\n'
            '        return streamID == kStreamID ? kIOReturnSuccess : kIOReturnBadArgument;\n'
            '    }',
            '    IOReturn setStreamActive(uint32_t streamID, uint32_t active) override {\n'
            '        (void)active;\n'
            '        if (streamID == kStreamID) return kIOReturnSuccess;\n'
            '        if (kind == EndpointKind::Speaker && (streamID == kTelemetryStreamID || streamID == kTapStreamID)) return kIOReturnSuccess;\n'
            '        return kIOReturnBadArgument;\n'
            '    }',
        ),
        (
            'IOBufferMemoryDescriptor *gRingMems[4] = {};',
            'IOBufferMemoryDescriptor *gRingMems[6] = {};',
        ),
        (
            '    int16_t *spkBuf = wantSpk ? allocRing(0, resolved.speaker_channels) : nullptr;',
            '    int16_t *spkBuf = wantSpk ? allocRing(0, resolved.speaker_channels) : nullptr;\n'
            '    if (wantSpk) {\n'
            '        (void)allocRing(4, 4u); /* 4ch Telemetry silence ring (32 KiB) */\n'
            '        (void)allocRing(5, 2u); /* 2ch Tap silence ring (16 KiB) */\n'
            '        gNuwaSpeakerInRings[0] = gRingMems[4];\n'
            '        gNuwaSpeakerInRings[1] = gRingMems[5];\n'
            '    }',
        ),
    ]
    for old, new in replacements:
        if old not in text:
            raise RuntimeError(f'NativeIOA2Audio anchor not found: {old[:60]!r}')
        text = text.replace(old, new, 1)
    src.write_text(text)


def patch_nuwa_gop_m6_pacing(src: Path) -> None:
    """Apply #60 M6 120 Hz VBlank latch pacing + gop-fence-missed-global to the private
    GopFramebuffer/NativeLegacyDisplay.cpp copy (zero edits to read-only UniXNU-upstream)."""
    text = src.read_text()
    if 'gopFenceMissedGlobal' in text:
        return
    replacements = [
        (
            '    bool gopSurfaceFence=false,gopDirectPipeline=false,gopFenceIrq=false,gopTimedPresent=false,timedKickDeferred=false;',
            '    bool gopSurfaceFence=false,gopDirectPipeline=false,gopFenceIrq=false,gopTimedPresent=false,timedKickDeferred=false;\n'
            '    bool gopFenceMissedGlobal=false;\n'
            '    const void *hurryFenceReq=nullptr;\n'
            '    uint64_t hurryFenceDoneAbs=0,hurryLastRetireAbs=0,hurryFrameSeq=0;',
        ),
        (
            '            fenceFor=nullptr;return true;',
            '            if(lastFenceWaitUs>0){hurryFenceReq=request;hurryFenceDoneAbs=mach_absolute_time();}\n'
            '            else{hurryFenceReq=nullptr;hurryFenceDoneAbs=0;}\n'
            '            fenceFor=nullptr;return true;',
        ),
        (
            '        native_legacy_retirement_observed(this);',
            '        if(&nuwa_gpu_hurry_publish_frame){\n'
            '            const uint64_t rAbs=confirmedTime?confirmedTime:mach_absolute_time();\n'
            '            uint64_t rNs=0,pNs=0,fNs=0;\n'
            '            absolutetime_to_nanoseconds(rAbs,&rNs);\n'
            '            if(hurryLastRetireAbs)absolutetime_to_nanoseconds(hurryLastRetireAbs,&pNs);\n'
            '            const uint64_t tVbNs=pNs?(pNs+8264462ull):rNs;\n'
            '            if(hurryFenceReq==request && hurryFenceDoneAbs)absolutetime_to_nanoseconds(hurryFenceDoneAbs,&fNs);\n'
            '            nuwa_gpu_hurry_publish_frame(++hurryFrameSeq,tVbNs,fNs,rNs);\n'
            '            hurryFenceReq=nullptr;hurryFenceDoneAbs=0;hurryLastRetireAbs=rAbs;\n'
            '        }\n'
            '        native_legacy_retirement_observed(this);',
        ),
        (
            'extern "C" void nuwa_trace_event_export(uint16_t,uint16_t,uint32_t,uint64_t) __attribute__((weak_import));',
            'extern "C" void nuwa_trace_event_export(uint16_t,uint16_t,uint32_t,uint64_t) __attribute__((weak_import));\n'
            'extern "C" void nuwa_gpu_hurry_publish_frame(uint64_t,uint64_t,uint64_t,uint64_t) __attribute__((weak_import));',
        ),
        (
            '        if(gopVsyncPll)vsyncPllAnchor=now;\n'
            '        if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,4u,mdp?(mdp[kCtlFlush/4]&0x3u):0u,mach_absolute_time());\n'
            '        if(latchRequest || bootFlushPending){if(latchTimer)latchTimer->cancelTimeout();latchCoarseWake=false;latchTick();}',
            '        if(gopVsyncPll)vsyncPllAnchor=now;\n'
            '        /* #60 M6: HW VBlank is an exact latch reference; clear stale coarse-wake flag. */\n'
            '        latchCoarseWake=false;\n'
            '        if(&nuwa_trace_event_export)nuwa_trace_event_export(4u,4u,mdp?(mdp[kCtlFlush/4]&0x3u):0u,mach_absolute_time());\n'
            '        if(latchRequest || bootFlushPending){if(latchTimer)latchTimer->cancelTimeout();latchCoarseWake=false;latchTick();}',
        ),
        (
            '        unsigned sfMode=1;PE_parse_boot_argn("gop-surface-fence",&sfMode,sizeof(sfMode));\n'
            '        gopSurfaceFence=(sfMode!=0);',
            '        unsigned sfMode=1;PE_parse_boot_argn("gop-surface-fence",&sfMode,sizeof(sfMode));\n'
            '        gopSurfaceFence=(sfMode!=0);\n'
            '        unsigned missedGlobal=0;PE_parse_boot_argn("gop-fence-missed-global",&missedGlobal,sizeof(missedGlobal));\n'
            '        gopFenceMissedGlobal=(missedGlobal!=0);',
        ),
        (
            '                const bool r0=(e1SurfTarget[0]==0) || (int32_t(sfi.ring_done[0]-e1SurfTarget[0])>=0);\n'
            '                const bool r1=(e1SurfTarget[1]==0) || (int32_t(sfi.ring_done[1]-e1SurfTarget[1])>=0);\n'
            '                surfDone=r0 && r1;',
            '                const bool r0=(e1SurfTarget[0]==0) || (int32_t(sfi.ring_done[0]-e1SurfTarget[0])>=0);\n'
            '                const bool r1=(e1SurfTarget[1]==0) || (int32_t(sfi.ring_done[1]-e1SurfTarget[1])>=0);\n'
            '                surfDone=r0 && r1;\n'
            '                if(gopFenceMissedGlobal && (e1Flags&7u)==0 && e1SurfTarget[0]==0 && e1SurfTarget[1]==0 &&\n'
            '                   int32_t(sfi.global_submitted-sfi.global_retired)>0)\n'
            '                    surfDone=globalDone;',
        ),
        (
            '            fenceTimer->setTimeoutUS(12000);',
            '            fenceTimer->setTimeoutUS(8000);',
        ),
        (
            '        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(false);\n'
            '        if(latchTimer)latchTimer->cancelTimeout();',
            '        if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(false);\n'
            '        if(gopHwVblank && &sheng_dpu_vblank_register)sheng_dpu_vblank_register(nullptr,nullptr);\n'
            '        if(vblankWakeSource){vblankWakeSource->disable();if(IOWorkLoop *loop=getWorkLoop())loop->removeEventSource(vblankWakeSource);OSSafeReleaseNULL(vblankWakeSource);}\n'
            '        gopHwVblank=false;\n'
            '        if(latchTimer)latchTimer->cancelTimeout();',
        ),
        (
            '            d->vsyncPllAnchor=0;d->latchCoarseWake=false;',
            '            d->vsyncPllAnchor=0;d->latchCoarseWake=false;d->periodEst.reset();d->measuredPeriod=0;d->lastConfirmedLatchAbs=0;',
        ),
    ]
    for old, new in replacements:
        if old not in text:
            raise RuntimeError(f'NativeLegacyDisplay M6 anchor not found: {old[:70]!r}')
        text = text.replace(old, new, 1)
    src.write_text(text)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu-headers', nargs='+', required=False)
    parser.add_argument('--xnu-objects', nargs='+', required=False)
    parser.add_argument('--output-archive', required=True)
    parser.add_argument('--output-report', required=True)
    args = parser.parse_args()
    if not args.xnu_headers and not args.xnu_objects:
        parser.error('one of --xnu-headers or --xnu-objects is required')

    ctx = make_ctx()
    for drv in ('AppleKeyStoreState', 'ArmCpu'):
        drv_dir = ctx.tree / 'drivers' / drv
        if drv_dir.exists() and not drv_dir.is_symlink() and drv_dir.is_dir():
            shutil.rmtree(drv_dir)
    modules = assemble_tree(ctx)
    patch_apple_key_store_state(ctx)
    env = build_env(ctx, modules)
    env['NUWA_STOCK_AUDIO_DIR'] = str(BOARD_ROOT / '.cache/nuwa-stock-audio')
    env['NUWA_STOCK_SENSORS_DIR'] = str(BOARD_ROOT / '.cache/nuwa-stock-sensors/odm_extracted/config')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    run_cmd(['python3', ctx.tree / 'scripts/apply_nuwa_dpu_fp16.py',
             ctx.tree / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-display-fp16.log')
    patch_nuwa_gop_m6_pacing(ctx.tree / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/NativeIOA2Audio', ctx.tree / 'drivers/NativeIOA2Audio')
    patch_nuwa_ioa2_speaker_inputs(ctx.tree / 'drivers/NativeIOA2Audio/src/NativeIOA2Audio.cpp')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/SoftwareAES', ctx.tree / 'drivers/SoftwareAES')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/QcomGeniSpi', ctx.tree / 'drivers/QcomGeniSpi')
    sync_private_copy(BOARD_ROOT / 'drivers/QcaBluetooth', ctx.tree / 'drivers/QcaBluetooth')
    prepare_sheng_hid_input(ctx)
    run_cmd(['python3', ctx.tree / 'scripts/build-nuwa-legacy-display-27.py'],
            cwd=ctx.tree, env=env, log_file=ctx.logs / 'bk-board-display.log')
    src_a = ctx.tree / 'build/native-legacy-display/libNativeLegacyDisplay.late.a'
    src_r = ctx.tree / 'build/native-legacy-display/build-report.json'
    for src, dst in ((src_a, Path(args.output_archive)), (src_r, Path(args.output_report))):
        if not src.is_file():
            raise RuntimeError(f'Expected board-display output missing: {src}')
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
