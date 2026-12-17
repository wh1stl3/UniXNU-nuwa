# Nuwa Stage 2 Wave 2.1b Observation — DWC3 Read-Only VBUS/APSD Hot-Plug State Machine (2026-12-18)

## Summary
- **Goal**: Add a pure read-only PM8550B (`PPID=0x729`, `0x2906` VBUS / `0x290A` `APSD_DONE` / `0x290B` `APSD_RESULT`) DWC3 hot-plug state machine in `package/nuwa-usb-debug/{NuwaUsbHotplugCore.h,NuwaUsbDebug.cpp}` with zero PM8550B register writes, so physical cable unplug releases D+ immediately (`RunStop=0` + `QSCRATCH UTMI_OTG_VBUS_VALID=0`) and replug waits for `APSD_DONE` (800 ms cap) before pulling D+ up on SDP/CDP (and never pulls D+ up on pure DCP).
- **Host Unit Tests**: `tests/test_nuwa_usb_hotplug.py` (12 C++ state-machine cases + static zero-SCPQ-write check) — **PASS**.
- **Independent Review**: Scheme B Reviewer (`40c10f3e-3254-4153-b474-388bc279b5a0`, 方案 B 审查，未经 deep_reviewer) — **PASS** after fixing Bulk EP `kCmdEndTransfer` teardown, stale event ring drain, read-failure state transition, and boot/reconnect settle timing (`DEVCTRLHLT` + 150 ms SE0 + 20 ms `VBUS_VALID` settle).

## Device Verification (`<nuwa-serial>`, `slot b`, `vendor_boot_b`)
- **Initial boot failure caught & fixed**: First Wave 2.1b flash reached lock screen (`6:48` via webcam) without COM3 enumerating because `APSD_DONE` was already `1` on iteration 0, causing 0 ms turnaround between clearing and re-setting `RunStop`/`VBUS_VALID`. Adding `DEVCTRLHLT` wait + 150 ms SE0 disconnect window + 20 ms `VBUS_VALID` settle fixed it cleanly.
- **COM3 Verification (`t=82s`)**:
  - `crashes=0`, `flips=27`, `bl=1/200`, `GPU 220(L1)`, `WIFI aspm=1/1/a0002`, `SPK act=0 pwr=1/1 otp=69/0:69/0`.
  - `USB cfg=1 dtr=0 ev=193 tx=3599 rx=0 ds=21578 hp=2/1/1/4/1/0/0` (`state=kNuwaHpHostData`, `VBUS=1`, `APSD_DONE=1`, `APSD_RESULT=0x04` CDP, `attach=1`, `unplug=0`, `dcp=0`).
  - `pmic-usb`: `PPID=729 apid=671 ee=0 type=02/ac r6..b=02 00 0f 00 01 04` (live CDP confirmed).
  - `ADSP st=5 bat=66% 4047mV -116mA 34.5C usb=1/4822mV/822mA(max1500/icl900/lim1500/m3/t1,3/b3,0)` — **BC 1.2 CDP active & net charging (`-116 mA`), left on lock screen to charge per power policy**.

## Manual Verification Queue Entry
- Queued in `《待人工验收队列》`: In lock screen, physically unplug and replug the BC 1.2 Hub cable multiple times to confirm `hp` transitions `2 -> 0 -> 1 -> 2`, CDP (`t1,3/b3,0`) is hit every time, and `COM3` auto-reconnects.
