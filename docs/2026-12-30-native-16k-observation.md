# 2026-12-30 Native `16 KiB CPU + 4 KiB SMMU` Observation (`nuwa` iOS 18.6.2 `22G100`)

Final image: `.cache/vendor_boot_ios18_16k_rc4.img` (`100,663,296 B`, SHA-256 `c0d32d9e217159dbb9d8f0e13e8a15667d730e81497b097bd811d4f8a6a5ef06`) on `slot b`, with `boot_b` (`DarwinBoot 65b337aa6`, `BLOCK_SIZE=SIZE_32MB`).

## Root Causes Resolved

1. **Early boot `T1SZ_BOOT=17` PAC mismatch (`xnu-11417`)**: Kept `__ARM64_PMAP_SUBPAGE_L1__=1` in `BCM2837.h` under `XNU_ARM64_16K_PAGES=1` so `T0SZ_BOOT == T1SZ_BOOT == 25` matches donor `22G100` (`iPhone14,3` / `H14.h`).
2. **Bootstrap tables & 16K toolchain consistency**: Expanded `BOOTSTRAP_TABLE_SIZE` to `ARM_PGBYTES * 34` for 16K; rebuilt 16K `fileset-reference` and passed `-DXNU_ARM64_16K_PAGES=1` across all linked objects (`libpthread_kernel` included); dynamicized `scripts/patch-xnu-entry-probe.py`.
3. **16K `BootReset` & SMP secondary bring-up**: Added `PAGE_MASK`-aligned mapping in `BootReset.c`; added `isb sy` after `msr CPACR_EL1, x0` in `osfmk/arm64/start.s` (`arm64-bcm2837-16k-option.patch`) fixing secondary CPU `dup.2d` trap (`cpu 1 failed to boot`); gated `stack.c` `ptoa(3)` under `#if !__ARM_16K_PG__`; updated `NuwaCamSensorProbe`, `NuwaBluetoothProbe`, `GpuPowerProbe`, `build-camera-hal.py` for `PAGE_SIZE=16384`.
4. **16K userspace resigning (`h0_match`)**: Fixed `scripts/resign_macho_16k.py` to update `LC_CODE_SIGNATURE` and `__LINKEDIT` in page 0 *before* hashing `[0, effective_limit)`. Verified all 13 Mach-O binaries (1,937 × 16 KiB pages 100% MATCH) and reassembled `gpuaddon.bin` / `owner-trust.bundle` (`--pagesize 16384`).
5. **16K baseband `mapWin` & 264 MiB `gMpssWin`**: Aligned `mapWin()` in `package/baseband/NuwaBasebandProbe.cpp` to `PAGE_SIZE` and replaced the permanent 264 MiB `gMpssWin` mapping with 16 MiB chunked `mapWin`/`unmapWin` in `stageSplitMdt()`. Result: `BB st=4 step=8 err=0 smp=6 glk=1 srv=48[42,2b,f,ffe4] seen=7 m=3 om=ff/0 ne=14a tx=531/1 rx=126 sr=4/6/35 tr=13/6/3 rw=6/0 rm=0/3 d=7 u=3 n=0/3 l=0/0/0 ok`.

## 4-Track `NUWABIN1` Comparison (Native 16K `rc4` vs 4K Baseline)

| Track | 4K Baseline (`REPEAT`) | Native 16K `rc4` (`REPEAT`) | Delta | Notes |
| --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` | `115.86 fps` (`1x=96.2%`, `p99=16.57ms`, `1%low=60.34fps`) | **`115.92 fps`** (`1x=96.2%`, `p99=16.53ms`, `1%low=60.50fps`) | `+0.05%` | `seg#5/7/9` hit `121.0–121.1 fps` (`100% 1x`) |
| `APP_LIBRARY` | `90.41 fps` (`1x=68.2%`) | `74.78 fps` (`1x=57.4%`, `gpu_fence_late=111`) | `-17.3%` | Run back-to-back without cooldown (`THERM 61.6C`) |
| `TODAY_VIEW` | `96.41 fps` (`1x=80.7%`) | `88.48 fps` (`1x=77.6%`, `ALL=90.95 fps`, `gpu_fence_late=86`) | `-8.2%` | Warm run; follow-up GPU BO 16K tuning |

## Hardware & Gate Verification

- **Device status (`rc4`, `slot b`)**:
  - `MEM  max=10154MB out=0MB ref=0 tier=12G bo_cap=256MB pg=16384/16384/16384 comp=2 kf=0x11060`
  - `ADDN files=40 wr=0 same=40 fail=0 err=0`
  - `DATA st=2 er=0` | `WIFI st=17` | `BT st=2` | `AUDIO st=60` | `IFPC req=1 st=2 fail=0`
  - `BB st=4 step=8 err=0 smp=6 glk=1 seen=7 m=3 om=ff/0 ne=14a tr=13/6/3 rw=6/0 rm=0/3 d=7 u=3`
  - `ACM st=1 kb=1/2 pw=0` | `IOKIT busy=0 (quiet)` | `LAST_HANG none` | `crashes=0`
  - `BAT pct=100% mv=4485 ma=+562 t=3660` | `THERM cpu=47.1C gpu=47.1C ddr=47.3C`
- **Sleep/wake (`#54`)**: Verified 2x sleep/wake on `rc3` (`SLEEP entries=2 pwr_wakes=2 asleep_ms=22083 spur=0 rc=0 bt_g=1`, `PANEL slp=0/2/2/0 dbv=8/328`, `BT st=2`, `LAST_HANG none`, `crashes=0`), plus `BootReset.c` `wdt_thread` weak hook `nuwa_sleep_watchdog_healthy()` and atomic `NuwaSleepWatchdog.h`.
- **CI gates**:
  - All 37 host ASan+UBSan C/C++ unit tests (`setarch x86_64 -R`, including `test_nuwa_16k_pages_host`, `test_nuwa_wave3_host`, `test_nuwa_aks_keybag_host`, `test_nuwa_baseband_phase2_host`, `test_nuwa_button_core_host`) + 5 Python unit tests: **PASS**.
  - `bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`: `242 unique files, 0 failures, 0 historical dependencies`.
  - `porting-record.py check --device .`: `nuwa: 14 structured areas checked`.
- **Pending manual/follow-up items**: `#15` Apple ID password test, `#21` passcode full lifecycle (ending at `pw=0`), `#16` daylight camera shot, `#22` `m=3 -> m=0 (ONLINE)`, `#56` `FairPlayIOKit` prelink + `fairplayd` enablement.
