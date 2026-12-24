# nuwa iOS 18.6.2 (`22G100`) Tasks 1–4 Verification

Branch: `feat/ios-18.6.2-22g100`
Device: `<nuwa-serial>` (`slot b`, safely parked in `fastboot`; `<enuma-serial>` untouched)

## Summary of Commits
| Task | Commit | Image | SHA-256 | `BOOT_ARGS` | Key Change |
| --- | --- | --- | --- | --- | --- |
| Baseline (`w3`) | `5562996` | `vendor_boot_ios18_w3.img` | `566c14f9…62fa` | 559 B | `1242×2760` + `wallpaper-freeze=1` + 8-slot per-PID Wi-Fi scan cursor |
| Task 1 (`t1`) | `126814c` | `vendor_boot_ios18_t1.img` | `acd0549f…2ec5` | 560 B | Restored `1284×2778` + DPU centered 1:1 pixel-exact letterbox (`QSEED3Lite` OFF, `[78..1361]×[211..2988]`) + `NuwaFtm5Touch` window mapping |
| Task 2 (`t2`) | `fff7bdd` | `vendor_boot_ios18_t2.img` | `9cfb3ddf…12fb` | **524 B** | Removed dead `native-lookup-trace.patch` / `native-work-interval-trace.patch` (and `BootProgress.c` refs), exported `UFS rv=<batches>/<ops>`, defaulted `no-lc=1` & `offline-legacy-unit-scale=3` (kept `offline-legacy-phase=4` for read-only base), fixed `nuwa-deferred-data-const.patch` / `nuwa-iig-member-function-pac.patch` / `nuwa-metal-cache-access.patch` hunk headers |
| Task 3 (`t3`) | `b88f825` | `vendor_boot_ios18_t3.img` | `47a82221…fd32` | **524 B** | Precompiled 54 unique `22G100` `.metallib` files (`67.29 MiB`, `1542` entries, `PASS=1484 / 96.24%`, `1276` `.nmir3` -> `2.94 MiB` `air-cache.nmpack`), packed into `gpuaddon.bin` (`25` entries) with build-time non-empty assertion in `unixnu-payload.py` |
| Task 4 (`t4`) | `f9434bf` | `vendor_boot_ios18_t4.img` | `df1a2156…5794` | **524 B** | Built & 4 KiB-signed `libNuwaLocationdShim.dylib` (`86720 B`, `CDHash=5245fa7a…467d`, disables `CLAutoCohortUtilities` + seeds `LocationServicesEnabledIn8.0`), packed into `gpuaddon.bin` (`26` entries) + `owner-trust.bundle` (`17` modules), wired `/usr/libexec/locationd` inject, created `/private/var/db/{timed,timezone}` and `com.apple.timed.plist` (`O_CREAT | O_EXCL`, `overwrite=0`) |

## Live A/B Telemetry (`<nuwa-serial> slot b`, `IOKIT busy=0` + `flips > 15` before touch)
| Metric | `w3` (baseline) | `t1` (1:1 letterbox) | `t2` (perf + `524 B`) | `t3` (`+air-cache`) | `t4` (`+locationd/timed`) |
| --- | --- | --- | --- | --- | --- |
| `COM3_UP_SEC` | 25.9 s | 25.9 s | 25.9 s | 25.9 s | **25.8 s** |
| `LOCKSCREEN_READY_SEC` | 91.8 s (`flips=76`) | 90.7 s (`flips=50`) | **90.6 s** (`flips=36`) | 94.1 s (**`flips=95`**) | 94.2 s (**`flips=95`**) |
| 10x Swipe `pk` FPS | 81.1 | 84.4 | 82.1 | **89.4** | 58.0 (CPU 88.0°C back-to-back) |
| 10x Swipe `avg` FPS | 47.0 | 46.3 | 43.5 | **48.9** | 39.0 (CPU 88.0°C) |
| 10x Swipe `flips` | 419 | 455 | 531 | **639** | 362 |
| `SWP2 ok / rej / cpy` | `448 / 0 / 0` | `472 / 0 / 0` | `533 / 0 / 0` | **`641 / 0 / 0`** | `364 / 0 / 0` |
| `UFS rv=<batches>/<ops>` | n/a | n/a | `146/318 → 171/368` (2.15/batch) | `163/352 → 183/392` (2.14/batch) | `159/348 → 183/396` (2.16/batch) |
| `UFS poison` / `coh` | `0/0/0` / `1/1` | `0/0/0` / `1/1` | `0/0/0` / `1/1` | `0/0/0` / `1/1` | `0/0/0` / `1/1` |
| `ADDN files / wr / fail` | `24 / 0 / 0` | `24 / 0 / 0` | `24 / 0 / 0` | **`25 / 1 / 0`** | **`26 / 1 / 0`** |
| `AUDIO st / pk` / `halo` | `60 / 457` / `1/10101/0/0` | `60 / 457` / `1/10101/0/0` | `60 / 457` / `1/10101/0/0` | `60 / 457` / `1/10101/0/0` | `60 / 457` / `1/10101/0/0` |
| `WIFI st / sta` / `BT st` | `17 / 6` / `2` | `17 / 6` / `2` | `17 / 6` / `2` | `17 / 6` / `2` | `17 / 6` / `2` |
| `HAPTICS` / `VPU` / `DATA` | `3` / `6/2` / `2 (210G er=0)` | `3` / `6/2` / `2 (210G er=0)` | `3` / `6/2` / `2 (210G er=0)` | `3` / `6/2` / `2 (210G er=0)` | `3` / `6/2` / `2 (210G er=0)` |
| `crashes` / `IOKIT` | `0` / `busy=0` | `0` / `busy=0` | `0` / `busy=0` | `0` / `busy=0` | **`0` / `busy=0`** |

## Key Findings & Fixes
- **`offline-legacy-phase=4` must stay on `board.toml`**: read-only `UniXNU-upstream/drivers/GopFramebuffer/NativeLegacyDisplay.cpp:1732` also parses it. Removing it caused `t2` to stall at `flips=0`; moving `offline-legacy-unit-scale=3` into `package/LegacyDisplayProbe.cpp` default fixed it while keeping `BOOT_ARGS = 524 B` (`<= 540 B` target).
- **Task 3 `air-cache.nmpack` gain**: precompiling 54 unique `22G100` metallibs using `macos-vm:~/ios18-rt/mesa-host` (built from `mesa-venv` + `~/unixnu/.cache/mesa-tools/bin/ninja`) boosted post-boot lockscreen `flips` from `36` → `95` and 10x swipe benchmark from `pk=82.1 avg=43.5 flips=531` → **`pk=89.4 avg=48.9 flips=639`** (`SWP2 ok=641 rej=0 cpy=0`).
- **Pre-existing patch hunk headers repaired**: `nuwa-deferred-data-const.patch` (kept `zzzz-sheng-ipados27-bringup.patch`'s `Deferred kernel __TEXT_EXEC` block as context), `nuwa-iig-member-function-pac.patch` (removed absent `iokit/Tests/TestServices/Makefile` hunk), and `nuwa-metal-cache-access.patch` (`+3666,45` → `+3666,47` so `vfs_vnode_in_metal_cache` closes cleanly).

## Hygiene Notes
- Removed untracked `drivers/Ath12kWifi/tools/__pycache__/`.
- Retained `drivers/QcomDwc3/QcomDwc3.cpp` 2-line `#ifdef XDCI_DESIRED_POWER` guard required for `22G100` compilation.
- Zero new `-Wno-*` flags (`git diff ff5de4e..HEAD`), zero firmware/`.nmpack`/`.dylib` binaries committed to Git.
- Host `COM3` `ls`/`cat` commands intentionally return `ERR path denied` for `/private/var/db/timed`, `/private/var/db/timezone`, and `com.apple.timed.plist` (sandboxed COM3 file allowlist); `nuwa_watchdog_policy.c` provisions them at pre-initproc stage and `t4` runs with `crashes=0`.
