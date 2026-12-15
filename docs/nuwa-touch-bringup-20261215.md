# nuwa Real-Finger Touch Bring-Up Observation (2026-12-15)

- **Target**: `nuwa` (Xiaomi 13 Pro / SM8550, serial `<nuwa-serial>`), iOS 16.7.16 (`20H392`), XNU `8796`.
- **Review mode**: 方案 B 审查，未经 `deep_reviewer`（Scheme B Reviewer `PASS` on each incremental change: HID ABI/stand-in, compact banner, FTS driver, THP-off fix, HID lift fix）。
- **Status**: Real-finger touch pipeline verified on hardware (`<nuwa-serial>`): `ST FTM5` (`36 40`, `fw0017`) → `QUPv3_1 SE4` GENI SPI + Apps SMMU bypass (`SID 0xa3`) → `FtsTouchCore` → `NuwaHidStandin` (`IOHIDEventDriver`) → iOS 16.7.16 lockscreen responds to real-finger touch (Control Center pull-down works). Full unlock/home-bar edge gesture (`kIOHIDDigitizerEventFromEdgeTip` `0x800`) and hardware buttons follow in the next round.

## 1. Key Changes
1. **20H392 HID ABI & `NuwaHidStandin`** (`scripts/derive-nuwa-hid-abi.py`, `package/NuwaHidStandin.cpp`):
   - Added `IOHIDReportType` and `IOHIDDevice::handleReport` (`slot 181`, `0xfffffff00572a730`) with `slots[181]`/`slots[197]` assertions.
   - Kept `nuwa-hid-standin=1` default identity-only; added opt-in `nuwa-hid-kf=1` (keyboard-first composite descriptor + 1-finger Touch Screen Report ID 3) and `nuwa-hid-rpt=1` (diagnostic report), non-busy-wait `nuwa_hid_send_1finger(...)`, child-class telemetry (`TOUCH` banner row).
   - Fixed lift packet: `pkt[1] = tip ? 0x03 : 0x02` (`Touch Valid = 1` on lift so `IOHIDEventDriver` does not classify lift as palm), preserving `contact_id` (`lastId`) and `ContactCount = 1`.
2. **ST FTS/FTM5 SPI Driver** (`package/nuwa-touch/`):
   - Imported BSD-2-Clause-Patent `FtsProtocol.{h,c}`, `FtsTouchCore.{h,c}`, `SmmuBypass.h` from `fuxi` reference; authored `nuwa`-specific `NuwaTouchBoard.h` and `NuwaTouchProbe.cpp` (`nuwa-touch=1..4`, default `0`).
   - Root-caused `GPIO25=0` + empty `0x87` FIFO: `nuwa` `st_fts_m2` (`fw0017`, DT `fts,support-thp` + `fts,support-thp-fw`) boots in THP mode by default and latches `0x20000029` bit `0x02`. Sending stock `fts_enable_thp_onoff(0)` (`A0 00 00` → `50 ms` → `C0 21 01` → `FA 20 00 00 29 02` → `A0 00 01` → `12 ms`) restores `GPIO25=1` and standard `0x87` coordinate events (`0x13`/`0x23`/`0x33`).
3. **Ultra-compact Banner** (`profiles/nuwa/archives.py`):
   - `banner-compact=1` (default) skips verbose `SBU`/`WAITCHAIN`/`ARK`/`MADF` rows and displays concise `TOUCH` + `FTS` telemetry (`banner-compact=0` restores full banner).

## 2. Verification & Hardware Observations (`<nuwa-serial>`)
- **Host checks**:
  - `tests/test_nuwa_buildkit.py`: 18/18 OK
  - `bk check inputs --deny-history --profile profiles/nuwa/profile.json`: 87/87 PASS
  - `bk build --profile profiles/nuwa/profile.json`: exit 0 (`out/current/vendor-boot-0.bin`, `100,663,296` B)
- **Hardware runs (user-flashed on `<nuwa-serial>`)**:
  - `be95541928ed8c8cf9a6b55c8c7b614ad70475171ce44de92d54ddfcc746d8a8` (THP-off `C0 21 01`):
    - `FTS s4/4 e0 id3640 fw0017 p3199x1439 irq1 nz2606 ev2971 c0 4475,19667`
    - `TOUCH st=5 kf=1 ro=0 ok=1827 off=0 err=0 last=0 cls=IOHIDEventDriver uc=IOHIDEventS`
  - `6ad835403ed9e970578b2538a1524a47dbdc20152a87ae939ab8865626fe49f8` (HID lift fix: `Touch Valid=0x02`, `lastId`, `ContactCount=1`):
    - Real-finger touch responds on lockscreen; user successfully pulled down Control Center (sluggish under CPU GOP software rendering).
    - New observation after Control Center pull-down: `SpringBoard p25 sig6` (`NSInternalInconsistencyException`, reason: `'Failed to create work interval'`), then respawned as `p209:RUN`.

## 3. Edge-Gesture Unlock (`0x800`), Hardware Buttons, & `work_interval` Fix (2026-12-15)
- **Changes**:
  - `package/NuwaHidStandin.cpp`:
    - Added 20H392 (`IOHIDFamily-1915.140.3.702.1`, arm64) `IOHIDEventDriver::dispatchEvent` vtable wrapper (`edge::install`, verified against `kernelcache.decompressed`: 219 slots, `dispatchEvent` slot 198, `IOHIDEvent` slots 18/23/24/25, `_children` `+24`) to set `kIOHIDDigitizerEventFromEdgeTip` (`0x800`) on edge-started contacts.
    - Appended 33-byte Consumer Control Report ID 2 collection (Home `0x40`, Power `0x30`, Vol+ `0xe9`, Vol- `0xea`) and `nuwa_hid_send_buttons(uint8_t mask)`.
  - `package/nuwa-touch/NuwaButtons.cpp` (+ `BootResetCore.h`, `FuxiButtonsCore.h`, `profiles/nuwa/archives.py`, `NuwaTouchProbe.cpp`):
    - Read-only SPMI PMIC Arbiter v7 observer polling of PMK8550 PON (`PPID 0x013`, `INT_RT_STS 0x10`) and PM8550 GPIO6 (`PPID 0x18d`, `INT_RT_STS 0x10`) every 4 ms after `nuwa_hid_stage == 5`, wired into `nuwa_touch_install()` when `stage >= 4` (0 extra `BOOT_ARGS` bytes).
  - `patches/xnu/8796-nuwa-work-interval-soft-fail.patch` & `patches/xnu/8796-nuwa-priv-work-interval.patch` (added to `patches/xnu/series`):
    - 8796 ports of `UniXNU`'s `native-work-interval-soft-fail` and `native-priv-work-interval` patches to eliminate `SpringBoard` `NSInternalInconsistencyException: 'Failed to create work interval'`.
  - `package/boot-progress/BootProgress.c`: lowered `crash_banner` refresh throttle from 2 s to 1 s.
- **Review & Host Verification**:
  - Scheme B Reviewer: **PASS**（方案 B 审查，未经 `deep_reviewer`）。
  - `tests/test_nuwa_buildkit.py`: 18/18 OK；`bk check inputs --deny-history`: 87/87 PASS；`bk build`: exit 0 (`out/current/vendor-boot-0.bin`, SHA-256 `c7659c0591cf181e69a9f68d9b3ad3296b8b4771eb3fbf5e41b8ab66975512a1`).
- **Hardware Verification (`<nuwa-serial>`, `c7659c05...`)**:
  - Bottom home-bar swipe-up unlocked lockscreen into Home Screen with `SpringBoard` (`SB 25:RUN`) staying alive and 0 `SpringBoard` crashes.
  - All 3 hardware buttons (Power / Vol+ / Vol-) captured via SPMI v7 and delivered to `IOHIDEventDriver`: `FTS s4/4 e0 id3640 fw0017 irq1 ev241 c0 4448,2605 btn1/0/6`, `TOUCH st=5 kf=1 ok=225 off=0 err=0` (volume HUD still gated by `mediaserverd`, screen sleep/wake gated by backlight driver).
