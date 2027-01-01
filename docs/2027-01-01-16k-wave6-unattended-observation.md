# nuwa (SM8550) iOS 18.6.2 (22G100) 16 KiB Wave 6 Unattended Observation Report

- **Date**: 2027-01-01
- **Device**: `nuwa` (Xiaomi 13 Pro / SM8550, serial `<nuwa-serial>`, slot `b` only)
- **Branch**: `UniXNU-nuwa` `main` (head before report: `19d31b3`)
- **Final `vendor_boot`**: `out/current/vendor_boot-0.bin` (`100,663,296 B`, `UNXNFAT1 @ 4096`, SHA-256 `ce26e1ae27863dc8d6780000d8039ebc8d1b7e230d302b929e3b3da4a6934dfd`)
- **Scope**: Wave 5 prereq commit + Wave 6 tasks (`#66`, `#65`, `#64`, `#47` incl. boot fade-in, `#1`, `#16`, `#21`, `#20`) + final 4 WSL gates + `slot b` zero-regression check.
- **Privacy**: Zero PII (no Wi-Fi SSID, no location/city names, no Apple ID identity, no MAC/BSSID, no raw device serial, no photos or snap captures committed). `ISSUES.md` intentionally left unmodified for independent review.

## 1. Commit Ledger & Task Summary

| Task | Issue | Commit | Status | Summary |
| --- | --- | --- | --- | --- |
| Prereq | `#69`, `#68` | `ab1370d` | PASS | Committed Wave 5 16 KiB contiguous kernel VA patch & BT lifecycle heat fix (11 clean files). |
| Task 3 | `#64` | `a9f414d` | PASS | Let Data disk claim `disk0` and mark internal storage (`SourceStorage.cpp`, `apply_nuwa_ufs_defer_register.py`, `stage_board_storage.py`, `profile.json`, `test_nuwa_storage_disk0_order.py`). On-device Storage UI shows `2.77 GB / 226 GB` (`DATA gib=210`). |
| Task 4 | `#47` | `0ef5b3e` | PASS | Removed `want_level <= 48` ramp skip, added 180 ms ease-out sleep ramp with mid-ramp reversal and `RAMP` telemetry (`NuwaWakeRampPolicy.h`, `AppleARMBacklight.cpp`, `NuwaUsbDebug.cpp`, `test_nuwa_wake_ramp_host.c`). Verified `RAMP wake=6 sleep=7 skip=0 last=13`. |
| Follow-up | `#47` | `3faf2a9` | PASS | Armed `gBootRampPending = 1u` so the first lit frame after boot fades in smoothly. Verified `RAMP wake=1 sleep=0 skip=0 last=1` right after boot and `wake=2 sleep=1 skip=0 last=13` after sleep/wake. |
| Task 5 | `#1` | `c5e869c` | PASS | CS35L41 mute-first power-up (`DAC_PCM1_SRC` disconnected, 10 ms waits after `PWR_CTRL1`/`PWR_CTRL2`, 16 ms `ramp=4` soft unmute) + `nuwa_audio_guard_reset_filters()` on `startOutput()` (`NuwaCs35l41.c`, `AudioProbe.cpp`, `test_nuwa_audio_guard_host.c`). Verified `AUDIO st=60 rc=0 amps=3/0/0 mic=1 crashes=0` (final ear-check deferred to user). |
| Task 6 | `#16` | `28de021` | PASS | Rear S5KJN1 (`s=3`) stream-on sequence (`0x6028=0x4000`, `0x6010=0x0001`, 6 ms, `0x6226=0x0001`, 11 ms, 8-bit `0x0100=0x01`), `nuwa_cam_csiphy_settle_cnt()` (`0x1d`), idle loop poll 3 ms→1 ms, AEC throttle 128→200 ms. On-device rear `CAM live s=3 done=180->270 nz=81 avg=74 max=122` (clear non-black preview) and front `s=1 done=150 nz=72 avg=86`. |
| Task 7 | `#21` | `0dca74d` | PASS | Added pure C11 `nuwa_aks_resolve_sls()` in `NuwaPasscodeEscapePolicy.h` so legacy `aks-sls=3` never overrides `pw=1`; updated `KeyStoreProbe.cpp` to resolve `sls` dynamically; removed hardcoded `aks-sls=3` from `BootWatchdogPolicy.c`; fixed `NuwaUsbDebug.cpp` hardcoded `AES aks=0u` to report real `native_aks_keybag_diag_state()`. Verified `ACM kb=1/0 pw=0`, `AES aks=1`, `crashes=0` (2D Face ID untouched; device left unlocked/no-passcode for automation). |
| Task 8 | `#20` | `19d31b3` | PASS | Synced `ShengChargeAuth.{h,c}` retry FSM from `UniXNU-sheng` (`FastchgMode 0x2b`, `ChargeCheckPdVerified`, `ChargeCheckFastchg`, `retry_mipps_or_diag`, FG late retry, PDO2/SVID retry & late reprobe, `AdapterId` retry, `VdmState` timeout retry) while preserving `single_cell=1u`, `diag_errors`, and `sheng_charge_auth_revoke()` (clearing pending late retry/reprobe timers). Set default `charge-auth=0` in `BootWatchdogPolicy.c` (overridable via boot-arg `charge-auth=1`). Added `tests/test_nuwa_charge_auth_host.c`. Verified `AUTH en=0` and PC USB zero regression. |
| Task 1 | `#66` | RCA only | BLOCKED (out-of-tree `NativeMetal`) | Static Weather UI opens & renders cleanly (`crashes=0`, `>= 16 s` awake), **but pull-down/scroll reliably crashes with `SIGTRAP` (`ESR=0xf2000001`)**. Symbolized against `dyld_shared_cache_arm64e` (`22G100`): `PC` → `libswiftCore.dylib` `Swift._assertionFailure`, `bt[0]` → `VFX.framework` (`VFX/TextureCache.swift:235`), exact fatal error: **`"Fatal error: Can't perform purgeReferenceCount on non loaded cache entry"`**. `AGXDeviceUserClient` `deny(1)` lines are Seatbelt MAC audit logs emitted before `native_sandbox_grant()` (`isEqualTo("*")`) allows open. |
| Task 2 | `#65` | RCA only | BLOCKED (out-of-tree `NativeMetal`) | Today View MapKit widget reproducibly shows black/blue blocky tile corruption on first render (while standalone Maps snapshot renders cleanly). Root cause sits in out-of-tree `NativeMetal` (`NativeAdrenoMetalV2`, pre-staged as `ADDN files=43`, not a `bk` build node in `UniXNU-nuwa`). |

## 2. Task 1 (`#66`) Exact Symbolication Details

- Repro on `0dca74d` (`slot b`):
  - Open Weather from Today View, pull down / scroll vertically.
  - `crashes=2 failed=13 total=320`
  - `CRASH[0] p350 Weather sig5 PC18d0948c4 LR8643d2818d0948c4 Ef2000001 F0 +be28000`
  - Unslid `PC`: `0x18126c8c4` → `/usr/lib/swift/libswiftCore.dylib + 0x338c4` (`_$ss17_assertionFailure__4file4line5flagss5NeverOs12StaticStringV_SSAHSus6UInt32VtF + 172`)
  - Unslid `bt[0]`: `0x1b63f5824` → `/System/Library/PrivateFrameworks/VFX.framework/VFX + 0xdc824` (`brk #0x1` in `VFX/TextureCache.swift:235`)
  - Unslid `bt[1..7]`: `VFX + 0x115b4`, `0xb6f84`, `0x630c4`, `0x62bfc`, `0x7f5630`, `0x7410d4`, `0x7f442c`
  - Extracted literal assertion string: `"Fatal error"`, `"VFX/TextureCache.swift"`, `"Can't perform purgeReferenceCount on non loaded cache entry"`.
- Next step (in external `NativeMetal` repo): audit `setPurgeableState:` / `MTLTexture` purge-state transitions and texture-load completion reporting for VFX `TextureCache`.

## 3. Verification Gates (4/4 PASS)

All four mandatory WSL gates passed cleanly after all code edits:

1. `ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh` → **`HOST_C_TESTS_OK pass=56 skip=0 total=56`**
2. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests` → **`Ran 14 tests in 7.296s OK`**
3. `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history` → **`inputs: 300 unique files, 0 failures, 0 historical dependencies`**
4. `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .` → **`nuwa: 15 structured areas checked`**

## 4. Final `slot b` Image Verification (`ce26e1ae...4dfd`)

- **Build**: `elapsed_s=316`, `partial=false`, `SIZE=100663296`, `MAGIC=UNXNFAT1`, SHA-256 `ce26e1ae27863dc8d6780000d8039ebc8d1b7e230d302b929e3b3da4a6934dfd`.
- **Fresh boot telemetry (`COM5`)**:
  - `MEM pg=16384/16384/16384 comp=2 kf=0x11060`
  - `ADDN files=43 wr=0 same=43 fail=0 err=0`
  - `DPU9 reg=1 hbb=16 uerr=0 mix=0x102`
  - `DATA st=2 gib=210 ... why=ok`
  - `AUDIO st=60 rc=0 amps=3/0/0 mic=1 ioa2=1/0`
  - `WIFI st=17 mhi=21 pwr=1 sta=6 err=0`
  - `BT st=2 rc=0`
  - `AUTH en=0 st=0 on=0 gv=0 av=0 rd=0 wr=0 err=0 to=0 res=0`
  - `UCSI st=9 ver=0x0110 ready=1 conn=1 pd=5 chg=3 err=0 vbus=1`
  - `ACM st=1 opens=3 calls=7 last=0 kb=1/0 pw=0`
  - `AES rc=1 kat=1 reg=1 done=3 cx=-1/-1 aks=1`
  - `USB_REC l1=0 l2=0 ok=0 exh=0 rst=1 susp=0`
  - `RAMP wake=1 sleep=0 skip=0 last=1`
  - `LAST_HANG none`, `crashes=0 failed=7 total=215`
- **After 40 s deep sleep/wake cycle (`COM5`)**:
  - `SLEEP st=1 phase=2 entries=2 pwr_wakes=1 wifi_m3=0 usb_inh=2 asleep_ms=48648 spur=0 rc=0 bt_g=1 bt_r=0`
  - `RAMP wake=2 sleep=1 skip=0 last=13`
  - `THERM cpu=48.7C gpu=45.9C ddr=47.3C cap=100%/L8`
  - `BAT ... pct=100% mv=4482 ma=751 t=3610` (net charging +751 mA)
  - `USB_REC l1=0 l2=0`, `LAST_HANG none`, `crashes=0 failed=10 total=303`
  - Note: saw `[adreno ifpc] fail-closed R reg=0x210 rc=-3 gx=0 ahb=0 fc=0` on earlier Weather session and `IFPC ... fail=1` after sleep/wake (`GpuIfpc.h` `0x0b09` guard untouched per hard rule).
