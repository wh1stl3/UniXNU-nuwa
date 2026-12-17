# Stage 2.1 Overlapping Module A/B Decision Table — 2026-12-18

Shared read-only `d:\Code\PortingiOS\UniXNU` stays zero dirty commits; exclusive `nuwa/UniXNU-sm8550-common` fast-forwarded to `2dc650c` (+9 commits).

| Module / Component | Upstream Base (`UniXNU` / `sm8550-common`) | nuwa Local Override / Adapter | A/B Decision | Rationale |
|---|---|---|---|---|
| `UniXNU-sm8550-common` (`Sm8550Platform`) | `2dc650c` (`Sm8550Gcc.c`, `Sm8550AppsSmmu.c`, `Sm8550VideoCc.c`) | `NuwaGmuVotes.c` + `package/common/AppsSmmuLock.h` | **Adopt upstream + nuwa board votes** | `Sm8550Gcc.c` provides `sm8550_apps_smmu_lock`/`unlock` used by `AppsSmmuLock.h` across USB/ADSP/Wi-Fi; keep nuwa-specific GMU OPP votes in `NuwaGmuVotes.c`. |
| `kits/ArmSmmu4K` | `07cc0d0` | Consumed directly by `archives.py` | **Use upstream as-is** | Zero nuwa-local patches needed; compatible with XNU 8796 and `NuwaWifiMhi.cpp`. |
| `drivers/ArmCpu` | `d6063448` (`armcpu-psci-idle=1`) | `patches/armcpu/` (kept opt-in, not applied to shared tree) | **Use upstream as-is + enable `armcpu-psci-idle=1`** | Upstream `ArmCpu@d6063448` supports SM8550 SPI IPI + PSCI `CPU_SUSPEND` idle core power-down cleanly via boot-arg. |
| `drivers/GopFramebuffer` | `85d0873` (`sheng_display_standby_notify`) | `archives.py` adapts `NativeLegacyDisplay.cpp` + `NuwaBacklight.cpp` implements standby hooks | **Use upstream + nuwa DSI standby hook** | `GopFramebuffer@85d0873` calls weak `sheng_display_standby_notify`/`wait_awake`; `NuwaBacklight.cpp` provides Samsung E6 OLED DCS `0x28+0x10` / `0x11+0x29` implementation. |
| `drivers/RamBlock` | `4be2d7e` | `package/nuwa-ramblock/NativeRamBlock.cpp` (V1-NODUR retained persist) | **Keep nuwa V1-NODUR wrapper** | nuwa iOS 16 uses V1-NODUR retained persistence; keep shared `UniXNU/drivers/RamBlock` untouched. |
| `drivers/Adreno740` | `5c79c4f` | `package/nuwa-gpu/NuwaGpuProbe.cpp` (per-process TTBR0, DCVS) | **Use upstream + nuwa probe** | Compiled directly from `UniXNU/drivers/Adreno740@5c79c4f` with nuwa Wave B1 DCVS floor (`L1 = 220 MHz`). |
| `drivers/AdrenoMetal` | `bfb49d4` | `patches/gpu/0001..0004` (iOS 16 `20H392` Metal ABI) | **Use upstream + iOS 16 patches** | iOS 16 requires `0001..0004` + `MTLResourceOptions & 0x3FF` mask; Wave 2.2 adds `ios16-20H392.primelist`. |
