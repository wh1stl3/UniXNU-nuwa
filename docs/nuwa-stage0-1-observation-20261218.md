# nuwa Stage 0 + Stage 1 Real-Hardware Observation — 2026-12-18

- **Device & Slot**: `<nuwa-serial>` (Xiaomi 13 Pro / `nuwa` / SM8550, iOS 16.7.16 `20H392`), `slot b` (`slot a` untouched stock HyperOS).
- **Commits Verified**:
  - `uefi-nuwa` @ `main` `010768e` (`SILICIUM_UEFI.fd` = `3,145,728 B`, SHA-256 `f4c46c49c8c8e0ebbb340bb3eec4998079df06eccfdbd55bcce600d529109ed4`)
  - `UniXNU-nuwa` @ `main` `d2f08c9` (`vendor-boot-0.bin` SHA-256 `2e726597a6228176bd027cdf1b54ec2a8d58ae2d1a46699c7691ee88f79e47d6`)
- **Independent Review**: `Scheme B Code Reviewer` (方案 B 审查，未经 `deep_reviewer`) — **PASS WITH CONDITIONS** on both `uefi-nuwa@010768e` and `UniXNU-nuwa@d2f08c9`; 26/26 host unit tests (`test_nuwa_buildkit.py` + `test_nuwa_stage0_stage1.py`) passed.

## Stage 0: UEFI / `DarwinBoot` Auto-Fallback to `fastboot` — **PASS**

1. **Simulated `DarwinBoot` Failure (`fastboot -s <nuwa-serial> boot boot-stage0-fail-trigger.img`)**:
   - Temporary RAM boot with 1s auto-boot entry pointing to `/nonexistent-kernel`.
   - `DarwinBoot->Boot` failed → `NuwaCrashFallbackDxe` caught failure → `gRT->ResetSystem(EfiResetPlatformSpecific, ..., L"bootloader")` → `NuwaResetSystemLib` flushed cache, wrote PMIC SDAM `0x7148` via SPMI v7, and issued `PSCI SYSTEM_RESET2`.
   - **Result**: Device automatically returned to `<nuwa-serial> fastboot` (`product: nuwa`) in ~30 s with zero manual button press.
2. **Normal Temporary Boot (`fastboot -s <nuwa-serial> boot boot-stage0-stage1-test.img`)**:
   - Passed Apple Logo (`flips=5`, `sa=2/3840/0/0`, `ADSP st=5`, `SPK st=3`, `WIFI ee=2`) to lock screen and stayed alive past `t=90s` with zero UEFI watchdog false-triggers.
   - Condition satisfied → flashed Stage 0 `boot_b` + Stage 1 `vendor_boot_b` to `slot b`.

## Stage 1: Charging & Bright-Screen Power Saving (3.5-Min COM3 Telemetry) — **PASS (with 2 observations)**

- **Duration & Stability**: `t=70s → t=269s` (`216s` continuous COM3 sampling, `13` samples), **`crashes=0`**, **`disconnects=0`**, `DISP flips=204 dir=204 cpy=0 pk=60.7 FPS`, `THERM cpu=43.6-44.4C gpu=41.2-41.6C ddr=42.2-42.6C`.
- **WCN7850 PCIe ASPM L1**: **`aspm=1/1/a0002`** (`en=1`, `sup=1`, RC `0x000a` L1 ON, EP `0x0002` L1 ON), `mhi=201 ee=2 flt=0`, 16 APs, 1477 MSI IRQs — **PASS**.
- **Dual CS35L41 On-Demand `StartIO`/`StopIO` + OTP**:
  - Chime active (`t=70s`): `SPK st=3 act=1 pwr=1/0 otp=69/0:69/0`, `AUD io=1/1 wr=144/147456 pk=3568`.
  - Idle (`t=74s..269s`): **`SPK act=0 pwr=1/1 irq=400000/2f`** (both amps + boost `BST_EN` cleanly powered off post-`PDN_DONE`) — **PASS** (real-ear pop check queued in 《待人工验收队列》).
- **Wave B1 Bright-Screen Idle**:
  - **GPU**: dropped cleanly from R109 `348 MHz (L3)` to **`220 MHz (L1)`** at quiet idle and bounced to **`680 MHz (L8)`** on touch — **PASS**.
  - **CPU**: dropped to `d1:729 MHz / d2:998 MHz / L3:844 MHz` (vs R109 `d1:844 / d2:1132`); did not hit `499 / 595 MHz` floor because `quietIdle` gated on `maxDomUtilAll` including Silver `d0` background ticks (follow-up: gate `d1/d2` independently in next wave).
- **BC 1.2 CDP / `pmic_glink` 1500 mA**:
  - VBUS steady **`5007–5040 mV`** (`>=4700 mV`), `disconnects=0`, `pmic_glink` applied `max1500/lim1500/m3` (zero APPS SCPQ writes).
  - On this PC/Hub port, PM8550B APSD remained `t1,1/b1,0` (`icl100`, `353 mA`) because APSD ran during UEFI/XBL prior to XNU DWC3 500 ms D+ release (without VBUS toggle, PM8550B does not re-run APSD).

## 待人工验收队列（Stage 0+1）
1. **双 CS35L41 上下电实耳听感**：确认 `StartIO`/`StopIO`（开机充电音 / `Settings → Sounds` 播停铃声）无明显爆音。
2. **真 CDP 口冷插验证**：换接支持 BC 1.2 CDP 的供电口/Hub 冷启观察 `t1,3/b3,0` 与亮屏净充电流。
