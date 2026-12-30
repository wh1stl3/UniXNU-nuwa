# 2026-12-30 Native `16 KiB CPU + 4 KiB SMMU` Observation (`nuwa` iOS 18.6.2 `22G100`)

Final image: `.cache/vendor_boot_ios18_16k_rc6.img` (`100,663,296 B`, SHA-256 `a5300a877b5447b06418946f9b8a63d1c9ad9191079683d7db65ea448eaccdaa`) on `slot b`, with `boot_b` (`DarwinBoot 65b337aa6`, `BLOCK_SIZE=SIZE_32MB`), hard-verified `assym.s` **`#define KERNEL_STACK_SIZE 32768`** (`0x8000`), and `gpu-owned-coherent=1` enabled in `board.toml`.

External `fileset-reference` input (matching `profiles/nuwa-ios18/profile.json`):
- Path: `/root/nuwa-ios18-bk/unixnu-out/nuwa/ios-18.6.2-22G100/nuwa_ios18/tree/build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf`
- SHA-256: `a29d0dee4e59aee23ceb2de1c087a3de9512fab1c7571963842a9862c377489a`

## Fixes Landed in `rc5` / `rc6`

1. **`#55 (R1)` — `cshash-timebase-fixup-revalidation.patch` 92 B cross-boundary overlap**: Replaced the non-overlapping 256 B loop with `ml_timebase_user_restore_window()` scanning `[win_off - 92, win_off + win_len + 92)` so 40/60/92 B timebase patch sequences straddling any 256 B boundary restore identically to full-page. Covered by `tests/test_nuwa_cshash_overlap_host.c` (wired into `.github/workflows/ci.yml`).
2. **`#54` — `AppleARMBacklight.cpp` fast sleep/wake watchdog false reset**: Moved `nuwa_sleep_watchdog_panel_awake()` outside `if (stepLevel != sentLevel)` (still inside `if (panelReady)`). Verified with `tests/test_nuwa_wave3_host.c` and **3x `< 1.5s` quick sleep/wake + 70s stay-awake** on `rc5` (`DISP flips=1840 bl=422/70`, `PANEL dbv=70/328`, `BT st=2`, `LAST_HANG none`, `crashes=0`).
3. **`#21` — True 32 KiB kernel stacks on 16K + heapified AKS buffers**: Removed `&& !__ARM_16K_PG__` in `patches/xnu-11417/nuwa-32k-kernel-stack.patch` (`assym.s`: `KERNEL_STACK_SIZE 32768`); heap-allocated `outRaw[3584]` (`NativeKeyStoreEvents.cpp`) and `outerScratch[1024]` / `blobRaw[1024]` (`NativeKeyStoreRefKey.h`, under `#ifdef KERNEL`) in `stage_upstream_archives.py` private copy. `ACM st=1 kb=1/2 pw=0` (manual Settings > Passcode tap deferred by user).
4. **`#22` — Baseband `m=3` trigger & `rsize=0` OACK audit**: Extended `NuwaBasebandProbe.cpp` to send `SET_OPERATING_MODE(0x00)` from `m=3` as well as `m=1`/`m=5`; verified `NuwaModemTftp.c` omits `rsize` from OACK and serves full file when `rsize=0` (`test_nuwa_baseband_phase2_host.c`). MPSS returned `om=134/3` (`QMI_ERR 0x34`) from both `m=3` and `m=5`.
5. **`#55 (R2)` — `gpu-owned-coherent=1` (correction)**: Earlier draft mistakenly attributed the 16K `APP_LIBRARY`/`TODAY_VIEW` gap to `NativeAdrenoPoolMapRange()`; in reality `nuwa` uses `gpu-pool=0` on both 4K and 16K. On 16K kernels, `NativeAdrenoMemory.cpp` rounds small BOs to 16 KiB (4x), amplifying `dc civac` zero-fill cache clean when `gpu-owned-coherent=0`. Enabling `"gpu-owned-coherent=1"` in `board.toml` (`rc6`, verified zero artifacts with `COH H d64/64 a1 r1024/0 w1024/1024 s0 k6 -> on`) boosted **`TODAY_VIEW` by `+4.87 fps (+5.50%)`** and `1x` from **`74.9% -> 80.6%`** (matching 4K `80.7%`).

## 4-Track `NUWABIN1` Comparison (`rc6` `gpu-owned-coherent=1` vs `rc5` `coh=0` vs 4K Baseline)

| Track | 4K Baseline (`REPEAT`) | 16K `rc5` (`coh=0`) | **16K `rc6` (`coh=1`)** | `rc6` vs `rc5` | `rc6` vs 4K |
| --- | --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` | `115.86 fps` (`1x=96.2%`) | `117.12 fps` (`1x=96.9%`) | **`116.22 fps`** (`1x=96.2%`, `seg#3/7/9=121.0 100%`) | `-0.77%` | **`+0.31%`** |
| `CC_SWIPE` | — | `118.93 fps` (`1x=98.3%`) | **`118.44 fps`** (`1x=98.1%`, `seg#5/6=121.0 100%`) | `-0.41%` | — |
| `TODAY_VIEW` | `96.41 fps` (`1x=80.7%`) | `88.61 fps` (`1x=74.9%`, `slow=93`) | **`93.48 fps`** (**`1x=80.6%`**, `slow=80`, `seg#2=113.5`) | **`+5.50%` (`1x +5.7%`)** | `-3.04%` |
| `APP_LIBRARY` | `90.41 fps` (`1x=68.2%`) | `76.45 fps` (`1x=55.3%`, `slow=111`) | `72.09 fps` (`ALL=74.18`, `slow=105`, 1 `ca_cpu_late=140ms`) | `seg#1/3/6` +1–2 fps | open (`#43`) |

## Final Hardware Status & Gates

- **Device status (`rc6`, `slot b`, Home Screen)**:
  - `COH  H d64/64 a1 r1024/0 w1024/1024 s0 k6 -> on`
  - `MEM  max=10154MB out=0MB ref=0 tier=12G bo_cap=256MB pg=16384/16384/16384 comp=2 kf=0x11060`
  - `ADDN files=40 wr=0 same=40 fail=0 err=0`
  - `DATA st=2 er=0` | `WIFI st=17` | `BT st=2` | `AUDIO st=60` | `IFPC req=1 st=2`
  - `BB st=4 step=8 err=0 smp=6 glk=1 srv=48[42,2b,f,ffe4] seen=7 m=5 om=134/3 ne=14a tx=534/1 rx=129 sr=4/6/35 tr=13/6/3 rw=6/0 rm=0/3 d=7 u=3 n=0/3 l=0/0/0 ok`
  - `ACM st=1 kb=1/2 pw=0` | `IOKIT busy=0 (quiet)` | `LAST_HANG none` | `crashes=0`
  - `BAT pct=100% mv=4465 ma=0 t=3590` | `THERM cpu=46.3C gpu=46.3C ddr=46.5C cap=100%/L8`
- **CI gates**:
  - 38 host ASan+UBSan C/C++ unit tests (`setarch x86_64 -R`, incl. `test_nuwa_cshash_overlap_host`) + 5 Python unittests: **PASS**.
  - `bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`: **GATES_OK**.
  - `porting-record.py check --device .`: `nuwa: 14 structured areas checked`.
