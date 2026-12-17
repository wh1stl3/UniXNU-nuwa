# Nuwa Stage 2 Wave 2.2 Observation — Upstream Sync, HW SHA-256, 50µs UFS Spin, Primelist & 3-Stage Direct Scanout (2026-12-18)

## Summary
- **Upstream sync activated (zero dirty commits in `UniXNU/`)**: Removed `.bk-cache/pinned-unixnu` shadowing in `profiles/nuwa/archives.py` so `ArmCpu@d6063448`, `GopFramebuffer@85d0873` (M4.8 3-stage direct scanout), `Adreno740@5c79c4f` (R2-1 / Method 19 / GlobalImportIndex / PhysPageIndex), and `ArmSmmu4K@07cc0d0` compile directly from `UniXNU/`. Updated `profiles/nuwa/payload.py` to upstream boot-args (`smp=1`, `fb-gpu=1`, `vsync=120`, `dpu-scanout=2`, `armcpu-psci-idle=1`, 561 B < 608 B limit) and updated `ShengUfs` to accept both `dpu-scanout` and `sheng-dpu-scanout`.
- **`corecrypto` ARMv8 HW SHA-256**: Compiled `acceleratecrypto/Source/sha256/arm64/{sha256_compress_arm64.s,sha256_compress_arm64neon.s}` with `-march=armv8-a+crypto -DBUILDKERNEL=1 -D__apple_build_version__=14000000` and enabled `-DCC_USE_ASM=1 -DCCSHA2_VNG_ARM=1` strictly for `ccsha256_di.c` + `ccsha256_vng_arm_di.c`, preserving `-mno-implicit-float -fno-vectorize -fno-slp-vectorize` and `-DCC_USE_ASM=0` on all other C files.
- **UFS 50 µs fast-spin & AH8 evaluation**: Upgraded `HardwareTransferPort::delay()` to 50 µs tight spin (`IODelay(1)` + `yield`), 50–500 µs `IODelay(5)`, and preemption-guarded `IOSleep(1)` (else `IODelay(50)`). UFS AH8 (`AHIT 0x18`) evaluated and intentionally kept at firmware default (enabling AH8 without QCOM DME/PHY H8 exit clock callbacks risks UFS link hang).
- **`ios16-20H392.primelist`**: Extracted 137 `.metallib` paths (10,620 B, `extract-j716f-primelist.py --validate` VALID) from `087-86698-044.dmg` via `scripts/extract-nuwa-primelist.py` and packed into `kernel.macho.gpuaddon` (`addons/NativeAdrenoMetal.primelist`, SHA-256 `6397daf0214abbb054a4082a19ec15b3543ad3748d5b9d00b9552ac7d0c059ae`).
- **`sheng-edge-prime-cpu.patch` evaluation**: XNU `8796` does not include `CONFIG_SCHED_EDGE` (`sched_edge.c` absent; uses `CONFIG_SCHED_CLUTCH` + `8796-nuwa-amp-2clusters.patch`), so `sheng-edge-prime-cpu.patch` is not applicable to 8796.
- **Note on `armcpu-psci-idle=1`**: `ArmCpu@d6063448` links against weak null `arm64_platform_idle_{enter,resume}_hook` stubs; actual PSCI idle entry requires an XNU `8796` `cpu_idle` hook (deferred; benign WFI notify counter only).

## Verification
- **Host Unit Tests**: 17/17 PASS (`test_nuwa_stage2_wave2.py`, `test_nuwa_stage2_wave1.py`, `test_nuwa_usb_hotplug.py`, `test_nuwa_stage0_stage1.py`).
- **Independent Review**: Scheme B Reviewer (`6166fc97-d2a9-4b9c-8d71-8dd4407cfd55`, 方案 B 审查，未经 deep_reviewer) — **PASS WITH CONDITIONS** (Condition 1 preemption guard closed before final flash).
- **Device Verification (`<nuwa-serial>`, `slot b`, `vendor_boot_b`)**:
  - Pre-swipe (`t=75s`): `crashes=0`, `dpu=80000003`, `flips=26 lat=26 ret=27 dir=26 cpy=0`, `bl=1/200`, `GPU 220(L1)`, `WIFI aspm=1/1/a0002`, `SPK act=0 pwr=1/1 otp=69/0:69/0`.
  - Post 10× mechanical `swipe` (`t=83s`): `crashes=0`, `flips=298 lat=298 ret=299 dir=298 cpy=0` (100% direct scanout), `fps=46.4 dir_fps=45.6 pk=51.8/52.7 avg=41.6 low1=15.8` (boot-idle floor), `GPU 615(L7)`, `d2:2841 MHz`, `UFS total reqs=242806` (zero FP/NEON kernel traps), `MTL c=4566 s=8/0 e0`.
  - Power policy: SDP `+2188 mA` (not net charging) → automatically `reboot-fastboot` to save power.
