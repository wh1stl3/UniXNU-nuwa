#!/usr/bin/env python3
"""Buildkit stage: board-display."""
import argparse
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stage_common import BOARD_ROOT, UPSTREAM_ROOT, assemble_tree, build_env, make_ctx, run_cmd, sync_private_copy  # noqa: E402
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
            'static void armTickCall();\nstatic IOBufferMemoryDescriptor *gNuwaSpeakerInRings[2] = {};',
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
    env = build_env(ctx, modules)
    env['NUWA_STOCK_AUDIO_DIR'] = str(BOARD_ROOT / '.cache/nuwa-stock-audio')
    env['NUWA_STOCK_SENSORS_DIR'] = str(BOARD_ROOT / '.cache/nuwa-stock-sensors/odm_extracted/config')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/GopFramebuffer', ctx.tree / 'drivers/GopFramebuffer')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/NativeIOA2Audio', ctx.tree / 'drivers/NativeIOA2Audio')
    patch_nuwa_ioa2_speaker_inputs(ctx.tree / 'drivers/NativeIOA2Audio/src/NativeIOA2Audio.cpp')
    sync_private_copy(UPSTREAM_ROOT / 'drivers/SoftwareAES', ctx.tree / 'drivers/SoftwareAES')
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
