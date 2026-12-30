# 2026-12-30 Native `16 KiB CPU + 4 KiB SMMU` Observation (`nuwa` iOS 18.6.2 `22G100`)

Final image: `.cache/vendor_boot_ios18_16k_rc5.img` (`100,663,296 B`, SHA-256 `582e9f76dac30e7810ae03367cd9df31cc774524ecca1ed07aa3469ac71294a5`) on `slot b`, with `boot_b` (`DarwinBoot 65b337aa6`, `BLOCK_SIZE=SIZE_32MB`), and hard-verified `assym.s` **`#define KERNEL_STACK_SIZE 32768`** (`0x8000`).

External `fileset-reference` input (matching `profiles/nuwa-ios18/profile.json`):
- Path: `/root/nuwa-ios18-bk/unixnu-out/nuwa/ios-18.6.2-22G100/nuwa_ios18/tree/build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf`
- SHA-256: `a29d0dee4e59aee23ceb2de1c087a3de9512fab1c7571963842a9862c377489a`

## Fixes Landed in `rc5`

1. **`#55 (R1)` — `cshash-timebase-fixup-revalidation.patch` 92 B cross-boundary overlap**: Replaced the non-overlapping 256 B loop with `ml_timebase_user_restore_window()` scanning `[win_off - 92, win_off + win_len + 92)` so 40/60/92 B timebase patch sequences straddling any 256 B boundary restore identically to full-page. Covered by `tests/test_nuwa_cshash_overlap_host.c` (wired into `.github/workflows/ci.yml`).
2. **`#54` — `AppleARMBacklight.cpp` fast sleep/wake watchdog false reset**: Moved `nuwa_sleep_watchdog_panel_awake()` outside `if (stepLevel != sentLevel)` (still inside `if (panelReady)`). Verified with `tests/test_nuwa_wave3_host.c` and **3x `< 1.5s` quick sleep/wake + 70s stay-awake** on `rc5` (`DISP flips=1840 bl=422/70`, `PANEL dbv=70/328`, `BT st=2`, `LAST_HANG none`, `crashes=0`).
3. **`#21` — True 32 KiB kernel stacks on 16K + heapified AKS buffers**: Removed `&& !__ARM_16K_PG__` in `patches/xnu-11417/nuwa-32k-kernel-stack.patch` (`assym.s`: `KERNEL_STACK_SIZE 32768`); heap-allocated `outRaw[3584]` (`NativeKeyStoreEvents.cpp`) and `outerScratch[1024]` / `blobRaw[1024]` (`NativeKeyStoreRefKey.h`, under `#ifdef KERNEL`) in `stage_upstream_archives.py` private copy. `ACM st=1 kb=1/2 pw=0` ready for manual Settings > Passcode lifecycle test.
4. **`#22` — Baseband `m=3` trigger & `rsize=0` OACK audit**: Extended `NuwaBasebandProbe.cpp` to send `SET_OPERATING_MODE(0x00)` from `m=3` as well as `m=1`/`m=5`; verified `NuwaModemTftp.c` omits `rsize` from OACK and serves full file when `rsize=0` (`test_nuwa_baseband_phase2_host.c`). On `rc5`, MPSS received 3x `SET_OPERATING_MODE(0x00)` and returned `om=134/3` (`QMI_ERR 0x34`, same as `m=5`).
5. **`#55 (R2)` root cause identified**: Upstream read-only `drivers/Adreno740/NativeAdrenoCpu.cpp:390` `NativeAdrenoPoolMapRange()` enforces `NativeAdrenoCpuPageBytes() == 4096`, disabling the GPU BO reuse pool under 16 KiB pages and causing heavy blur scenes (`APP_LIBRARY` / `TODAY_VIEW`) to hit `gpu_fence_late` on every slow frame.

## 4-Track `NUWABIN1` Comparison (`rc5` Cooled 42.0–46.7°C vs 4K Baseline)

| Track | Start `THERM` | 4K Baseline (`REPEAT`) | Native 16K `rc5` (`REPEAT`) | Delta | Notes |
| --- | --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` | `46.7°C` | `115.86 fps` (`1x=96.2%`, `p99=16.57ms`) | **`117.12 fps`** (`1x=96.9%`, `p99=16.54ms`, `1%low=60.47fps`) | **`+1.09%`** | `seg#5/9` hit `121.0 fps` (`100% 1x`) |
| `CC_SWIPE` | `42.8°C` | — | **`118.93 fps`** (`1x=98.3%`, `p99=16.54ms`, `max=16.61ms`, `>=3x=0.0%`) | — | `seg#5/6` hit **`121.0 fps` (`100% 1x`)** |
| `APP_LIBRARY` | `42.0°C` | `90.41 fps` (`1x=68.2%`) | `76.45 fps` (`1x=55.3%`, `p99=33.06ms`, `gpu_fence_late=111`) | `-15.4%` | `NativeAdrenoPoolMapRange` 4K-only pool gate |
| `TODAY_VIEW` | `42.8°C` | `96.41 fps` (`1x=80.7%`) | `88.61 fps` (`1x=74.9%`, `ALL=91.40 fps`, `gpu_fence_late=93`) | `-8.1%` | `NativeAdrenoPoolMapRange` 4K-only pool gate |

## Final Hardware Status & Gates

- **Device status (`rc5`, `slot b`, Home Screen)**:
  - `MEM  max=10154MB out=0MB ref=0 tier=12G bo_cap=256MB pg=16384/16384/16384 comp=2 kf=0x11060`
  - `ADDN files=40 wr=0 same=40 fail=0 err=0`
  - `DATA st=2 er=0` | `WIFI st=17` | `BT st=2` | `AUDIO st=60` | `IFPC req=1 st=2`
  - `BB st=4 step=8 err=0 smp=6 glk=1 srv=47[42,2b,f,ffe4] seen=7 m=3 om=134/3 ne=14a tx=536/1 rx=131 sr=4/7/35 tr=13/6/3 rw=6/0 rm=0/3 d=7 u=3 n=0/3 l=0/0/0 ok`
  - `ACM st=1 kb=1/2 pw=0` | `IOKIT busy=0 (quiet)` | `LAST_HANG none` | `crashes=0`
  - `BAT pct=100% mv=4486 ma=+433 t=3400` | `THERM cpu=44.0C gpu=44.0C ddr=45.0C cap=100%/L8`
- **CI gates**:
  - 38 host ASan+UBSan C/C++ unit tests (`setarch x86_64 -R`, incl. `test_nuwa_cshash_overlap_host`) + 5 Python unittests: **PASS**.
  - `bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`: **GATES_OK**.
  - `porting-record.py check --device .`: `nuwa: 14 structured areas checked`.
