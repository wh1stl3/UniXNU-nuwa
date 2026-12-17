# nuwa Stage 2 Wave 2.1 Real-Hardware Observation — 2026-12-18

- **Device & Slot**: `<nuwa-serial>` (`slot b`, `vendor_boot_b` updated; `boot_b` unchanged Stage 0 `010768e`).
- **Independent Review**: `Scheme B Reviewer Wave 2.1` (方案 B 审查，未经 `deep_reviewer`) — **PASS** (after closing 2 `NuwaBacklight.cpp` conditions: retry/gate `gPanelSleeping` on `rc==0`, atomic `gLastWrittenDbv` + `fadeStep` wake check).
- **Host Tests**: `30/30` passed (`test_nuwa_buildkit.py` + `test_nuwa_stage0_stage1.py` + `test_nuwa_stage2_wave1.py`).

## Live COM3 Telemetry (`<nuwa-serial> slot b`, `t=86s -> t=112s`, `crashes=0`)
- **Boot & Stability**: `DISP flips=28 dir=28 cpy=0`, `WIFI aspm=1/1/a0002 flt=0` (16 APs, 1109 MSI), `SPK st=3 act=0 pwr=1/1 otp=69/0:69/0`, `armcpu-psci-idle=1` active, `AppsSmmuLock` (`Sm8550Gcc.c` from `UniXNU-sm8550-common@2dc650c`) active across USB/ADSP/Wi-Fi.
- **Bright-Screen Idle (`t=86s`)**: `CPU d0:441 d1:729 d2:998 L3:614 gpu:220(L1)` (`THERM cpu=49.1C gpu=46.3C`).
- **DSI `0x28+0x10` True Screen-Off (`bl 0`, `t=106s`)**: `DISP bl=0/0` (true Samsung E6 OLED Display OFF + Sleep IN), `ADSP bat=68% 4052mV 676mA usb=1/4952mV/353mA(max3000/icl100/lim3000/m3/t1,1/b1,0)`.
- **DSI `0x11+0x29` Wake (`bl 512`, `t=112s`)**: `DISP bl=512/350`, `crashes=0`, clean wake.
- **PM8550B Read-Only `PPID=729` Snapshot (for Wave 2.1b)**: `apid=671 ee=0 type=02/ac r6..b=02 00 0f 00 01 01` (`0x2906=0x02` VBUS present, `0x290A=0x01` `APSD_DONE`, `0x290B=0x01` SDP).
- **Note**: Rebooting through `fastboot` caused ABL `UsbConfigDxe` to re-run APSD with D+ high (`t1,1/b1,0`, `1.75 W` USB in, `2.74 W` battery draw); addressed next in Wave 2.1b (DWC3 hot-plug VBUS/APSD state machine).

## 待人工验收队列新增
- 按电源键实测三星 E6 OLED 真熄屏（`0x28+0x10` 全黑防烧屏）与唤醒（`0x11+0x29` 恢复锁屏）。
