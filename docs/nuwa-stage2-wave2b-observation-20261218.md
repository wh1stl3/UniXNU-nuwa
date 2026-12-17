# Nuwa Stage 2 Wave 2.2b Observation — USB Hot-Plug Force Override & ADSP ICL/MTBF Charging (2026-12-18)

## Summary
- **DWC3 Hot-Plug `nuwa-usb-force=1` override** (`NuwaUsbHotplugCore.h`, `NuwaUsbDebug.cpp`): Preserves default pure-DCP D+ pull-up suppression (`nuwa-usb-force=0`) while allowing `nuwa-usb-force=1` to force D+ pull-up on all detected VBUS states. Zero PM8550B `SCPQ` writes.
- **ADSP `pmic_glink` `op=0x33` prop 5 fix** (`NuwaAdsp.cpp`): Aligned strictly with `UniXNU-sheng/package/ShengBattmgr.c:122-145`: writes ONLY `prop 5` (`kUsbPropInputCurrLim`, removing read-only `prop 4`), requesting `900000 uA` (900 mA) on SDP (`port==1`) and `1500000 uA` (1500 mA) on CDP (`port==3`).
- **Xiaomi `XM_PROP_MTBF_CURRENT` (`0x55` / 85)**: Added `kOpBoardPropSet = 0x51u` (`BC_XM_STATUS_SET`) and `kXmPropMtbfCurrent = 0x55u`, with `op=0x50` readback + SDP periodic keep-alive (`1500 mA`, guarded by `VBUS >= 4600 mV`, ADSP hardware AICL intact).

## Verification
- **Host Unit Tests**: 7/7 PASS (`tests/test_nuwa_usb_hotplug.py` including `forcePullup=1` + prop-5-only + `0x51`/`0x55` assertions, plus `tests/test_nuwa_stage2_wave2.py`).
- **Independent Review**: Scheme B Reviewer (`6a4ab4e6-095c-4d79-8cd6-31972578e2e7`, 方案 B 审查，未经 deep_reviewer) — **PASS WITH CONDITIONS** (unused `bool lastScreenOff` removed before commit).
- **Device Verification (`<nuwa-serial>`, `slot b`, `vendor_boot_b`, `t=83s..88s`)**:
  - `crashes=0`, `dpu=80000003`, `flips=26 lat=26 dir=26 cpy=0`, `COM3 disconnects=0`.
  - `USB cfg=1 dtr=1 hp=2/1/1/1/1/0/0` (`APSD_DONE=1`, SDP `0x01`, `attach=1`).
  - `xm-scan`: `XM: ... 55=1500 56=0 57=255 58=1 59=1` — confirmed `0x55` (`XM_PROP_MTBF_CURRENT`) is aligned on `nuwa OS4.0.2.0` ADSP firmware and reads back `1500`.
  - `ADSP st=5 bat=67% 4046mV 187..272mA 32.9C usb=1/4927mV/450mA(max500/icl500/lim900/m2/t1,1/b1,0/mtbf1500,1)`:
    - Eliminated the prior `icl100` collapse (`icl100 -> icl500`, USB input current rose from `353 mA` to `450 mA`, bright-screen SDP net battery draw dropped from `+704 mA` to `+187..272 mA`, VBUS `4927 mV >= 4700 mV`).
    - Note: On software reboot without physical replug (SDP `t1,1/b1,0`), `nuwa OS4.0.2.0` ADSP firmware enforces the 500 mA USB 2.0 SDP ICL voter cap even with `55=1500`; physical replug on BC 1.2 Hub hits CDP (`t1,3/b3,0`, `icl900`, `822 mA` USB in, `-116..-264 mA` net charge).
  - Power policy: SDP `+272 mA` (not net charging) → automatically `reboot-fastboot` to save power.

## Manual Verification Queue Entry
- Queued in `《待人工验收队列》`: On lock screen, physically unplug and replug the BC 1.2 Hub lightning port repeatedly to confirm CDP (`t1,3/b3,0`) is hit every time and `COM3` auto-reconnects.
