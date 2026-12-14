# NuwaBattery Phase 1 Driver & `libNuwaBattery.a` Wiring Note (2026-12-14)

## 1. Scope & Files Added (Offline Phase 1)

The original offline Phase 1 was self-contained inside `UniXNU-nuwa` with zero edits to `profiles/nuwa/*`, `package/nuwa-halt-restart/*`, `tests/test_nuwa_buildkit.py`, `UniXNU/`, `buildkit/`, or `enuma/`; the later build integration and its status are recorded in §4.

- [NuwaBattery.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/power/NuwaBattery.h) — Public header defining `NuwaPower` constants/helpers, `NuwaSpmiTransport` injectable read/MMIO interface, `NuwaBattery : public IOPMPowerSource`, and `nuwa_battery_is_enabled()` / `nuwa_battery_install()`.
- [NuwaBattery.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/power/NuwaBattery.cpp) — Driver implementation:
  - Gated strictly on boot-arg `nuwa-battery=1` (`PE_parse_boot_argn("nuwa-battery", &enabled, sizeof(enabled)) && enabled == 1U`). When absent or non-1, `nuwa_battery_install()` returns `false` with zero MetaClass registration, zero service attachment, zero workloop/timer creation, and zero MMIO mapping attempts.
  - Registers MetaClass on demand via `OSMetaClass::preModLoad(g_kernel_kmod_info.name)` -> `nuwa_battery_static_init()` (`__GLOBAL__sub_I_NuwaBattery.cpp`) -> `OSMetaClass::postModLoad(handle)` after boot-arg activation, attaches to `IOService::getResourceService()`, starts an `IOWorkLoop` + `IOTimerEventSource` (`kPollIntervalMs = 2000U`), and calls `registerService()`.
  - Publishes `nuwa` factory `M2_4820mah_120w` baseline parameters:
    - `DesignCapacity = 4820` (`kDesignCapacityMah`), `AppleRawMaxCapacity = 4820` (`kRawMaxCapacityMah`), `AppleRawCurrentCapacity = 3856` (`80%` of `4820`), `MaxCapacity = 100` (`kMaxCapacityPercent`), `CurrentCapacity = 80` (`kDefaultCurrentCapacityPercent`), `BatteryInstalled = true`, `Temperature = 2980` dK (`24.85 °C`), `Model = "M2_4820mah_120w"`.
    - `Voltage = 4000` mV (`kNominalVoltageMv`), clamped via `NuwaPower::clampVoltageMv()` into `3350..4480` mV (`kVoltageMinMv..kVoltageMaxMv`).
  - Reads USB-C plugin state from SM8550 SPMI PMIC Arbiter v7 (`qcom,spmi@c42d000`: Core `0x0C400000` / APID map `0x2000`, Observer `0x0C440000` / EE `0` / stride `0x80`) targeting `PM8550B` (`SID 7`, `USBIN` base `0x1300` + `INT_RT_STS` offset `0x10` = `0x1310`, bit 4 `0x10`) behind `NuwaSpmiTransport` (`readByte` or `mmioRead32`/`mmioWrite32`, defaulting to `IODeviceMemory::withRange` + `map(kIOMapAnywhere | kIOMapInhibitCache)` in `kernelMmioRead32`/`Write32`, which return `false` safely when unmapped).
  - Flushes changed state through `IOPMPowerSource::updateStatus()` (`kIOPMMessageBatteryStatusHasChanged`), updating `ExternalConnected`, `ExternalChargeCapable`, and `IsCharging` while preserving last valid connection state across transient SPMI errors.
- [test_nuwa_battery.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/tests/test_nuwa_battery.cpp) — Single-TU host unit test (`NUWA_BATTERY_HOST_TEST`) mocking `IOPMPowerSource`, `IOWorkLoop`, `IOTimerEventSource`, `IODeviceMemory`, `OSMetaClass`, and `PE_parse_boot_argn`.

---

## 2. How to Wire `libNuwaBattery.a` into Buildkit Later

When integrating Phase 1 into the nuwa buildkit image:

### Step A — `profiles/nuwa/archives.py`
Right before packing `archives.tar` (e.g., as `# 10b. NuwaBattery` next to `# 10. NuwaSupport` around [archives.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/profiles/nuwa/archives.py#L1567)):

```python
    # 10b. NuwaBattery (IOPMPowerSource + SM8550 SPMI Observer, gated by nuwa-battery=1)
    bat_dir = DEVICE / "package/power"
    bat_o = replay_xnu_cpp(
        bat_dir / "NuwaBattery.cpp",
        work / "obj/NuwaBattery.o",
        ["-I", str(bat_dir)],
    )
    bat_late_o = late_transform(
        bat_o,
        work / "obj/NuwaBattery.late.o",
        "__GLOBAL__sub_I_NuwaBattery.cpp",
    )
    make_archive("libNuwaBattery.a", [bat_late_o])
```

Notes:
- `make_archive(...)` automatically adds `libNuwaBattery.a` to `built_archives` (packaged into `archives.tar` and recorded in `archives.json`).
- `late_transform(..., "__GLOBAL__sub_I_NuwaBattery.cpp")` is required so the `OSMetaClass` global constructor does not run automatically in `.mod_init_func`; instead `nuwa_battery_install()` invokes `OSMetaClass::preModLoad` -> `nuwa_battery_static_init()` -> `OSMetaClass::postModLoad` only when `nuwa-battery=1` is set.

### Step B — `profiles/nuwa/kernel-link.py`
Add `"libNuwaBattery.a"` to `force_load_archives` in [kernel-link.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/profiles/nuwa/kernel-link.py#L100-L111):

```python
    force_load_archives = (
        "libArmDTPlatform.a",
        "libArmCpu.a",
        "libBootProgress.a",
        "libNativeLegacyDisplay.a",
        "libShengUfs.a",
        "libNativeRamBlock.a",
        "libNuwaPlatformPower.a",
        "libAppleKeyStoreState.a",
        "libNuwaHidStandin.a",
        "libNuwaSupport.a",
        "libNuwaBattery.a",
    )
```

### Step C — `profiles/nuwa/profile.json`
Declare `package/power` as a source input in `nodes.archives.inputs` around [profile.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/profiles/nuwa/profile.json#L348-L351):

```json
        {
          "path": "package/power",
          "kind": "source"
        },
```

### Step D — Platform Hook in `profiles/nuwa/headers.py` (or a new opt-in XNU patch)
In [headers.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/profiles/nuwa/headers.py#L126-L135), alongside the `nuwa_halt_install(this)` hook inside `IOPlatformExpertDevice::startIOServiceMatching()` in `iokit/Kernel/IOPlatformExpert.cpp`:

1. Declare `extern "C" bool nuwa_battery_install(void);`
2. Call `(void)nuwa_battery_install();` after `nuwa_halt_install(this);` / `nuwa_pmgr_run(this);` (safe at runtime when `nuwa-battery=1` is absent).

Also check [test_nuwa_buildkit.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/tests/test_nuwa_buildkit.py) if any manifest or archive-list assertions validate `archives.json` or `profile.json` inputs.

---

## 3. Verification Status

- **XNU 8796 arm64 cross-compile & symbol check** (`self-checked`, offline before `NuwaBattery.*` freeze):
  - Compiled `package/power/NuwaBattery.cpp` against extracted `out/current/headers-0.bin` + `xnu-objects-0.bin` using XNU's `IOPlatformExpert.cpo.json` compile flags (`compile rc: 0`).
  - Processed with `archives.late_transform(..., "__GLOBAL__sub_I_NuwaBattery.cpp")`.
  - Audited undefined symbols of `NuwaBattery.late.o` against `out/current/kernel-link-0.bin`: `Total undefined: 204, missing in kernel-link-0.bin: 0`.
- **Host ASan/UBSan unit test** (`self-checked` via mock IOKit/SPMI in WSL):
  - Command: `clang++ -std=c++17 -O2 -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -I/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/package/power /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/tests/test_nuwa_battery.cpp -o /tmp/test_nuwa_battery && /tmp/test_nuwa_battery`
  - Result: exited `0`, 5/5 suites passed (`testBootArgGating`, `testUnmappedMmioAndFactoryParams`, `testSpmiReadCallbackPlugUnplug`, `testSpmiObserverV7MmioStateMachine`, `testKernelMappedMmioPath`).
- **Real nuwa hardware behavior / PM8550B `0x1310` live MMIO**: `尚未验证` (no device access or kernel-link image build was run in this offline phase).

## 4. Integration and lock-screen round status (2026-12-15)

- The driver is now wired into the active build: `package/power` is an archives input, `libNuwaBattery.a` is force-loaded by `kernel-link.py`, `xnu-objects.py` passes `-DXNU_NUWA_BATTERY=1` to `bsd_init.o`, the `8796-offline-legacy-display-late.patch` late hook calls `nuwa_battery_install()`, and `variant.json`/`payload.py` include `nuwa-battery=1`.
- Host test re-run 2026-12-15 (self-checked): `clang++ -std=c++17 -O2 -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -Ipackage/power tests/test_nuwa_battery.cpp -o /tmp/test_nuwa_battery && /tmp/test_nuwa_battery` -> 5/5 suites passed.
- The sbfix image (`b4072c63…`, flashed) and the review-fixed compact-r2 candidate (`32eaa8b7…`, **not flashed**) were built with this integration; the device reached lock screen with `nuwa-battery=1`; that is a boot/lock-screen observation, **not** a runtime battery/SPMI/PM8550B acceptance. Actual battery readings, plug/unplug and hardware `0x1310` MMIO remain unverified.
- Register provenance/risk: the SPMI Core `0x0C400000` / APID map `0x2000` and PM8550B SID 7 `USBIN 0x1300` / `INT_RT_STS 0x1310` bit 4 constants come from the earlier nuwa live-FDT/Android observation recorded in the board evidence; they were **not** re-read from a live FDT this round. When enabled, the mapped observer path writes SPMI command registers every 2 s; real MMIO safety/ownership remains unverified and is part of why the battery hardware claim stays open.
