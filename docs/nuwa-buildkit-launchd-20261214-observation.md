# 2026-12-14 nuwa Buildkit 适配与 `launchd` 实机恢复观察

## 1. 交付产物与审查留痕
- **构建系统**：`buildkit@ee6beb2`（`object_cache: true` + `--why-rebuild` + 确定性 `BK_INCREMENTAL_WORKSPACE`）
- **清洁版候选**：`out/latest/out/current/vendor-boot-0.bin`（96 MiB）
- **SHA-256**：`6dd91cbc39ba61b0daade7c9972e97204bc6d827715d9274786ee146d076ada8`
- **自检**：`tests/test_nuwa_buildkit.py` 15/15 PASS；`bk check inputs --deny-history --profile profiles/nuwa/profile.json` 72/72 PASS。
- **审查结论**：`Candidate Image Reviewer`（`research` 独立只读审查，方案 B 审查，未经 `deep_reviewer`）最终清洁版 **PASS**（已确认无残留临时 `panic` / `wfi` / `armcpu_start_step` 打点）。

## 2. 关键修复项（相对 `82106ae`）
1. **`profiles/nuwa/archives.py`**：
   - `storage_bindings` 11 个 `IOBlockStorageDevice`（`IOStorageFamily`）符号地址统一应用 `storage_slide = -0x1000000`（修复 `Undefined kernel instruction: pc=0xfffffff0055d9d98`）。
   - `SmmuTakeover.h` 零写入复用 UEFI 已绑定的 bypass context bank（`slot=2`/`bank=2`，`SCTLR.M == 0`），修复 `"conflicting UFS stream mapping"` 与向 TZ/UEFI 占用 bank 写寄存器触发的 XPU 复位。
   - `replay_record` 与 `hid_cpo_args` 统一过滤 `-fsanitize*`，消除静态驱动归档 UBSan `brk #0x1206` 陷阱。
   - 修复 `_nuwa_original_pmgr_nub_create = 0xfffffff0046832d4`，接入 `libNuwaRootInputs.a`（`RootAnchor.o` + `RootPolicies.o`）并保留 `boot_progress_sync_draw()`。
2. **`profiles/nuwa/xnu-objects.py` / `headers.py` / `kernel-link.py`**：
   - 补回 `start.o_SFLAGS_ADD=-DXNU_NATIVE_ARCH_TIMER=1`、`vm_unix.o_CFLAGS_ADD=-DVM_UNSAFE_TYPES`、`KernelConfigTables.cpo_CFLAGS_ADD=-DXNU_NATIVE_UFS=1`。
   - 全链路 Deployment Target / Triple 对齐回目标系统 iOS `16.0`（`arm64-apple-ios16.0`）。
   - `lastkerneldataconst.o` / `lastkernelconstructor.o` 移至全部 `-Wl,-force_load` 归档之后。
   - 接入 `buildkit@ee6beb2` `object_cache`（3 份白名单 `.o.json` shim）与固定工作目录 `family / "work"`。
3. **`profiles/nuwa/adt.py` / `payload.py` / `build.py` / `profile.json`**：
   - `adt.py` 对齐 `unique_chip_id` 与 `sleep-disabled=1`；`payload.py` 更新为 `unixnu.toml` v1 格式并保留完整显示/HID `BOOT_ARGS`；`build.py` 透传 `--why-rebuild`。

## 3. 实机观察（`<nuwa-serial>` / `nuwa`，`vendor_boot_a` 刷写并 `reboot`）
- **刷写与启动**：门禁通过（`product: nuwa`、`current-slot: a`、`slot-unbootable:a: no`），`fastboot -s <nuwa-serial> flash vendor_boot_a` OKAY、`reboot` OKAY。
- **清洁版实机采样（`time=58s`，用户拍照、主控转录）**：
  - `IRQ=8426`、`GIC stride=40000 last redistributor read: offset=0 typer.lo=1`
  - `UFS requests=354 verified4K=650 failures=0 integrity=0 published=2`
  - `PID1 st=2(RU) comm=launchd init=1 nprocs=1 | SYSOS st=6 err=0`
  - `stage: target pid=1 launchd exec process signature accepted`
  - `RAMDISK sparse=1 capacityMiB=8192 residentKiB=3116`
- **未闭环项**：`launchd` 到达 `exec process signature accepted` 后 `nprocs` 停在 `1`（持续至 >400s 未拉起子进程、未出现 Apple Logo），待下一轮排查。
