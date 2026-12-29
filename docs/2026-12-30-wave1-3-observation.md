# 2026-12-30 Wave 1–3 Unattended Observation (`nuwa` iOS 18.6.2 `22G100`)

Final image: `.cache/vendor_boot_ios18_wave3.img` (`100,663,296 B`, SHA-256 `0babfb770f23be4c5ce199b98862c1a3480f8d5f2a42d0e3a65ec93883eaccd9`) on `slot b`, with upgraded `boot_b` (`DarwinBoot 65b337aa6`, `BLOCK_SIZE=SIZE_32MB`).

## Summary

| Item | Status | Evidence |
| --- | --- | --- |
| `#55` Native `16 KiB CPU + 4 KiB SMMU` | Fused to 4K (3+2 rule) | Both 2 MiB and 32 MiB `boot_b` fell back to `fastboot` at `26.3s` with `LAST_HANG none` (prior to `boot_progress_init`). Retained page-size-agnostic cleanups + `tests/test_nuwa_16k_pages_host.c`. |
| `#53` Weather instant hard reset | **CLOSED (PASS)** | Fixed with true 32 KiB kernel stacks (`nuwa-32k-kernel-stack.patch`), `Weather,WeatherWidget` in `nuwa-vmm-present-proc-filter.patch`, and `GpuPowerProbe.cpp` IRQ/restart/ACD guards. Live Weather UI opened cleanly with `LAST_HANG none`, `crashes=0`. |
| `#54` + `#51` Sleep/wake hang & peripheral state machines | **CLOSED (PASS)** | Added `NuwaSleepWatchdog.h` wake-stuck watchdog guard in `ShengSleep.cpp`, fixed `ButtonProbe.cpp` foreign APID clear (`kAccEnable=0` + exact status), `AppleARMBacklight.cpp`, `BluetoothProbe.cpp`, `NuwaSensorProbe.cpp`, `AudioProbe.cpp`, `NuwaPanelProbe.cpp`, `NuwaUcsi.c`, and `uefi-nuwa` `NuwaCrashFallbackDxe.c`. 2x sleep/wake passed (`SLEEP st=1 phase=1 entries=2 pwr_wakes=2 asleep_ms=107033 spur=0 rc=0`), `PANEL slp=0/2/2/0`, `BT st=2 rc=0` (UI confirmed ON), `COM5` responsive. |
| `#15` `NuwaAppleID.mm` 3 `HTTP 433` fixes | Deployed (awaiting user password test) | Rebuilt & 4K-signed `libNuwaAppleID.dylib` (`316,480 B`, `CDHash=ce57848cfb6d714831fd666653ac1cb531c03076`). `ADDN files=40 same=40 fail=0 err=0`. |
| `#22` Baseband Phase 2 | Improved (open for Phase 3) | Fixed `NuwaModemTftp.c` (`x->local_port`, `rsize`/`wsize` OACK, split `ro`/`rw` miss counters) and `NuwaBasebandProbe.cpp` (`m==1 \|\| m==5` + bounded retries). Device: `BB st=4 step=8 err=0 smp=6 glk=1 seen=7 m=5 om=134/3 ne=14a tr=10/3/3 rw=6/0 rm=0/3 d=7 u=3 n=0/3 ok` (zero `/readonly/` FAT misses). |
| `#21` Lockscreen passcode | Open (new clue) | True 32 KiB stacks + heap `zeros[4096]` still reset to `fastboot` on confirming 4th digit (`1234`) with `LAST_HANG none`, `PREV_LOG none`. Device rebooted cleanly to `ACM st=1 kb=1/2 pw=0`. |
| `#16` Camera Phase 4 | Improved (open for daylight check) | Neutral black fallback eliminated pure dark-green frames. Removed premature CSID arm before I2C init and `headWord != 0x5A5A5A5A` gate; `w0=f101010 wmid=10c00f10` streaming with zero stripes in dark-room check. |

## Verification Gates
- Host ASan+UBSan (`-Wall -Wextra -Werror`): `test_nuwa_wave3_host` (gcc), `test_nuwa_16k_pages_host` (clang), `test_nuwa_baseband_phase2_host` (gcc), `test_nuwa_aks_keybag_host` (g++) — all `PASS`.
- `bk check inputs --deny-history`: `inputs: 242 unique files, 0 failures, 0 historical dependencies / PASS inputs`.
- `porting-record.py check`: `nuwa: 14 structured areas checked`.
- Final device status: `ADDN files=40 same=40 fail=0 err=0`, `DATA st=2 er=0`, `UFS aq=48930/48930/11/1 poison=0/0/0`, `WIFI st=17`, `BT st=2`, `AUDIO st=60 amps=3/0/0`, `IFPC off=990 on=3743 fail=0`, `ACM pw=0`, `BAT 100%/4466mV/ma=+176`, `LAST_HANG none`, `crashes=0`.
