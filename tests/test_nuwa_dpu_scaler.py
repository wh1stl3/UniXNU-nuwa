#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host unit tests for apply_nuwa_dpu_scaler.py + SM8550 DPU 9.0 QSEED3Lite scaling math."""

import importlib.util
from pathlib import Path
import sys

DEVICE = Path(__file__).resolve().parents[1]
BASE = DEVICE.parent.parent / "UniXNU"


def load_mod(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)
    return mod


def test_qseed3_math():
    # pipeSize(720, 3200) -> 0x0c8002d0 (matches SM8550 dual half-width VIG0/VIG1)
    pipe_size = lambda w, h: (h << 16) | w
    phase_step = lambda src, dst: (src << 21) // dst

    assert pipe_size(720, 3200) == 0x0C8002D0
    assert pipe_size(621, 2760) == (2760 << 16) | 621

    # 1242x2760 -> 1440x3200 (each half-pipe scales 621x2760 -> 720x3200, exact 9:20)
    step_x = phase_step(621, 720)
    step_y = phase_step(2760, 3200)
    # 0 < step < (1<<21) for upscaling
    assert 0 < step_x < (1 << 21)
    assert 0 < step_y < (1 << 21)
    # Ratio accuracy within 1e-6
    assert abs((step_x / (1 << 21)) - (1242 / 1440)) < 1e-6
    assert abs((step_y / (1 << 21)) - (2760 / 3200)) < 1e-6


def test_apply_dpu_scaler_on_staged_source():
    verify_abi = load_mod("verify_nuwa_display_host_abi", DEVICE / "scripts/verify-nuwa-display-host-abi.py")
    scaler = load_mod("apply_nuwa_dpu_scaler", DEVICE / "scripts/apply_nuwa_dpu_scaler.py")

    gfb_path = BASE / "drivers/GopFramebuffer/NativeLegacyDisplay.cpp"
    text = verify_abi.adapt_source(gfb_path.read_text(encoding="utf-8"), gfb_path)
    assert "kBootStride=0x2fa0;" in text
    text = text.replace("kBootStride=0x2fa0;", "kBootStride=0x1680;", 1)
    direct_anchor = "if(nativeFull && directOn && !half && !gpuBypass && !latchRequest) {"
    assert direct_anchor in text
    text = text.replace(
        direct_anchor,
        "if(!directOn && &native_ufs_dpu_state && (native_ufs_dpu_state>>31))startDirect();\n        " + direct_anchor,
        1,
    )
    out = scaler.apply_dpu_scaler(text)

    # Critical SM8550 DPU 9.0 QSEED3Lite registers must be present
    assert "mdp[(vig+0x38)/4]=bootOpVal|(1u<<31);" in out, "missing SW_PIX_EXT_OVERRIDE"
    assert "mdp[(sc+0x20)/4]=0x02040204;" in out, "missing QSEED3_PRELOAD 0x02040204"
    assert "mdp[(sc+0x04)/4]=(1u<<31)|(3u<<16)|(1u<<14)|1u|(alpha?((1u<<29)|(1u<<10)):0);" in out
    assert "if(gopHwVblank && &sheng_dpu_vblank_arm)sheng_dpu_vblank_arm(true);" in out
    assert "native_legacy_direct[32]" in out
    assert "uint32_t argW=(video.v_width==1440 && video.v_height==3200)?1242u:0u;" in out
    assert "uint32_t argH=(video.v_width==1440 && video.v_height==3200)?2760u:0u;" in out


def test_touch_probe_1based_id():
    probe = (DEVICE / "package/nuwa-touch/NuwaTouchProbe.cpp").read_text(encoding="utf-8")
    assert "s.lastId = static_cast<uint8_t>(pts[sel].id + 1u);" in probe


if __name__ == "__main__":
    test_qseed3_math()
    test_apply_dpu_scaler_on_staged_source()
    test_touch_probe_1based_id()
    print("test_nuwa_dpu_scaler: 3/3 PASS")
