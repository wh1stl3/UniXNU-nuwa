# nuwa iOS 18.6.2 (`22G100`) Waves 1–4 Verification

Branch: `feat/ios-18.6.2-22g100`
Device: `<nuwa-serial>` (`slot b`, safely parked in `fastboot`)

## Wave 0: Workspace Hygiene
- Removed untracked `drivers/Ath12kWifi/tools/__pycache__/`.
- Kept `drivers/QcomDwc3/QcomDwc3.cpp` 2-line `#ifdef XDCI_DESIRED_POWER` guard required for `22G100` compilation.
- Zero firmware binaries, XML configs, or personal credentials in Git (all CS35L41 `.wmfw`/`.bin` and stock XMLs reside strictly under `.cache/nuwa-stock-audio/`).

## Wave 1 (`0cd0fda`): Boot/Runtime Perf & Zero `bootprogress` Flash
- Confirmed `ShengUfs-4640c19d/NativeUfs.cpp` already enables multi-slot concurrent `native_ufs_store_readv` (`native_ufs_readv_enabled = 1`, `hostReadRuns`) and `RamBlock/NativeRamBlock.cpp` calls it directly.
- Removed `-v`, `debug=0x14e`, and `boot-progress=2` from `board.toml` `kernel_args` (and dropped the obsolete `boot-progress=2` assertion in `profiles/nuwa-ios18/unixnu-payload.py`).
  - `BOOT_ARGS`: `572 B -> 541 B` (**-31 B freed**).
  - `BootProgress.c` runs with `enabled = 0` (immediate return on every `boot_progress_*` hook, zero GOP drawing/spinlock, preserving `boot_progress_panic_text[2048]` ramoops auto-fallback).
- Live verification (`.cache/vendor_boot_ios18_w1.img`, SHA-256 `353da34ef5ca6a2f72d8806da7fd765e1458f18143633b1defae1f5a9c0f92b1`):
  - `COM3_UP_SEC = 25.9 s`
  - `THERM cpu=62.0C gpu=52.6C ddr=53.3C`
  - `UFS direct=287379 staged=128174 busy=0 long=r/7 win=224030/4840M/26396ms`
  - `crashes=0 failed=0 total=0`, `IOKIT busy=0 (quiet)`

## Wave 2 (`d041250`): Font Sharpness (`1242×2760`) & Wallpaper Freeze
- Switched logical canvas from `1284×2778` (2.7% vertical stretch relative to `1440×3200`) to equal-aspect **`1242×2760`** (exact 9:20 ratio matching `1440×3200`, `0.00%` stretch).
- Added **`wallpaper-freeze=1`** (`BOOT_ARGS = 559 B < 608 B`).
- Checked `air-cache.nmpack`: `macos-vm:~/ios18-rt/` has the `22G100` `NativeMetal` build tree and `os-mnt-22g100/` mount, while on-device `air-v3` disk cache persists across reboots (`148` buckets).
- Live verification (`.cache/vendor_boot_ios18_w2.img`, SHA-256 `8b5bc7b5e5887f574ad90d28326e32b29945f2085f39ec20f758334d91a9573a`):
  - `COM3_UP_SEC = 25.9 s`
  - `DPU v0=0ac8026d` (`2760×1242 -> 3200×1440`), `SWP2 ok=520 rej=0`, `DISP fps=103.7 dir_fps=104.4`, `PANEL mode=120`, `cpy=0`
  - `crashes=0 failed=0 total=0`, `halo=1/10101/0/0`, `AUDIO st=60 rc=0`

## Wave 3: Per-PID Wi-Fi Scan Cursor & Full-Stack Verification
- Upgraded `package/WifiNet.cpp` from a single shared `gScanCursor` to an **8-slot per-PID LRU cursor table** (`gScanCursors[8]`, keyed by `proc_selfpid()`), preventing concurrent `wifid` and `locationd` scan iterations from clobbering each other.
- Also compiled in `f694c00`'s `-6 dB` digital headroom (`>> 16`) in `package/AudioProbe.cpp` alongside `kNuwaVolQ15` stock Xiaomi volume curve.
- Live verification (`.cache/vendor_boot_ios18_w3.img`, SHA-256 `566c14f9cb805eef9eb6b4f50122a4ee36a0171f386f39d7339dfbf5cc2962fa`):
  - `COM3_UP_SEC = 25.9 s`
  - `DPU v0=0ac8026d`, `SWP2 ok=166 rej=0`, `PANEL mode=120`, `cpy=0`
  - `UFS direct=459375 staged=195472 busy=0 long=r/1 win=363750/5714M/36157ms`
  - `ADSP st=13 err=0 ch=0x400f msg=11910/11807`
  - `SPK amps=3 pll=3 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0`
  - `AUDIO st=60 rc=0 tx=3312 rx=3312 amps=3/3/0 mic=1 ioa2=1/1 vol=100 pk=457`
  - `WIFI st=17 mhi=21 pwr=1 sta=6 bss=3 sc=1 err=0`
  - `BT st=2`, `HAPTICS st=3`, `VPU st=6 state=2 err=0`, `ADDN files=24 same=24`, `DATA st=2 gib=210 er=0`
  - `THERM cpu=73.0C gpu=57.3C ddr=58.5C`, `IOKIT busy=0 (quiet)`, `crashes=0 failed=0 total=0`
  - Immediately parked `<nuwa-serial>` back in `fastboot` (`slot b`) after test.

## Remaining Follow-Up Items
- Offline compile-time `air-cache.nmpack` precompilation via `macos-vm:~/ios18-rt/`.
- Userspace `locationd` shim / `/private/var/db/timed` & `/private/var/db/timezone` persistence and `22G100` Preferences location entry.
- Subjective user listening verification of `w3`'s `-6 dB` Halo DSP headroom and subjective visual verification of `1242×2760` font sharpness and `wallpaper-freeze=1`.
- Settings Apple ID (`akd` -> `6969`/`19836`).
- `BOOT_ARGS` further slimming (`559 B` -> `<= 520 B`).
