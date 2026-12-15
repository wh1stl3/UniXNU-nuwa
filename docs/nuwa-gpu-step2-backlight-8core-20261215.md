# nuwa 真 8 核修复、AMOLED DSI0 背光、紧凑 `LOAD` 与 GPU Phase 3 Step 1–2 全绿预检记录（2026-12-15）

- **设备**：Xiaomi 13 Pro (`nuwa`, SM8550, serial `<nuwa-serial>`, slot `a`), iOS 16.7.16 (`20H392`), XNU `8796.141.3`。
- **审查口径**：方案 B 审查 PASS（覆盖 Step 1 + Step 2 + `NuwaBacklight` 解耦与 `postModLoad(handle)` 修复，未经 `deep_reviewer`）；`tests/test_nuwa_buildkit.py` 18/18 PASS。

## 1. 关键修改
1. **真 8 核 `ccache` `.s` 缓存修复**（`profiles/nuwa/xnu-objects.py`）：
   - 根因：`ccache 4.5.1` 将小写 `.s`（`osfmk/arm64/start.s`）按纯汇编处理不做预处理，导致修改 `board_config.h` (`MAX_CPUS=8`) 后命中旧 `MAX_CPUS=4` `start.o`（`_reset_vector` `add x3, x1, #64`），`cpu4..cpu7` 陷入 `Lskip_cpu_reset_handler`。
   - 修复：`cross-clang-wrapper` 对 `*.s` 输入绕过 `ccache` 直编，反汇编核验 `_reset_vector` (`0xfffffff007406428`) 更新为 `add x3, x1, #128`。
2. **独立 AMOLED MIPI DSI0 背光驱动**（`package/power/NuwaBacklight.cpp`、`patches/xnu/8796-offline-legacy-display-late.patch`、`profiles/nuwa/{xnu-objects.py,archives.py,kernel-link.py,payload.py}`）：
   - 移植 SM8550 DSI0（`0x0ae94000`）TPG 命令 DMA FIFO 写 DCS `0x51`（12-bit 高字节在前 `0..2047`，下限钳位 `8`，出错自动 `gDsiHalt` 锁停）；
   - 独立静态库 `libNuwaBacklight.a`、`bsd_autoconf()` 独立钩子（`XNU_NUWA_BACKLIGHT=1`）、独立启动参数 `nuwa-backlight=1`，伪装 `AppleARMBacklight` 并设 `NativeSandboxGrantProcess = backboardd`；不主动改 BootProgress 亮度，全权交由 iOS 控制中心/系统管理。
3. **紧凑 banner 常驻 `LOAD` 与电池 SPMI v7 stride 修复**（`profiles/nuwa/archives.py`、`package/power/NuwaBattery.h`、`profiles/nuwa/variant.json`）：
   - 紧凑 banner 保留 `LOAD` 行以便随时观察 8 核 ticks；`NuwaBattery.h` 修正 SM8550 SPMI v7 stride（`0x8000`/`0x20`/`1024`）并恢复 `battery: true`。
4. **GPU Phase 3 Step 1–2 内核全量集成与实机预检**（`package/nuwa-gpu/*`、`patches/xnu/8796-nuwa-gpu-probe.patch`、`package/boot-progress-r13/nuwa_boot_progress_stubs.c`、`profiles/nuwa/{headers.py,xnu-objects.py,archives.py,kernel-link.py,payload.py,profile.json}`）：
   - 接入 `patches/gpu/xnu/series` 全部 6 个 XNU 8796 GPU 补丁（含 `task_get_gpu_role`）并静态链接 `libArmSmmu4K.a`、`libAdrenoPM4.a`、`libAdrenoFirmware.a`、`libSm8550Platform.a`（`NuwaGmuVotes.c`）、`libAdreno740.a`（含 20H392 `IOAcceleratorES` 绑定）、`libNativeGOPPresenter.a`、`libNuwaGpuProbe.a`；
   - `nuwa-gpu-probe=2` 先校验 `aop-cmd-db` (`0x81c60000`) + `ShengGmuBuildStartup` 干跑，再开启 `GCC_GPU_CFG_AHB_CLK`（正确处理 `HW_CTL` bit 1）与 `GPUCC` `CX_GDSC` / `SMMU` / `GMU` 时钟，只读扫描 `kgsl-smmu@3da0000` 与 `GMU`/`RSCC`/`CX_MISC`。

## 2. 实机观察（`<nuwa-serial>`）
- **Step 1（`4247bcdc…`）+ Step 2（`60bf6179…` / `dcc48c03…`）**：
  - **真 8 核在线**：`t=119s` 进锁屏，`LOAD user=6% sys=7% idle=86% (ticks 800)`；
  - **AMOLED 亮度控制**：下拉控制中心亮度条实时生效；
  - **`aop-cmd-db` 与 `NuwaGmuVotes`**：`GPU3 cmdb v=1 m=c0330db db=0 vs=0 gx=0`、`GPU4 lvl g=32/1b0 m=32/1e0 c=32/1e0 x=0/0`、`GPU7 bcm SH0=50004(8) MC0=50000(8) ACV=50068(8) CN0=50038 opp=9/3 bw=6`（已定版 `NUWA_GMU_COMMAND_DB_EXPECTED_VERSION = 1u`）；
  - **`kgsl-smmu@3da0000`**：`GPU5 smmu cr0=2e0406 id0=4c017e18 id1=40000016 gf=0`、`GPU8 smmu smr=24/24 cb=22/22 used=0 act=0 id2=5511 sids=[]`（全部 24 个 SMR 槽位与 22 个 CB 均空闲无冲突）；
  - **`GMU`/`RSCC`/`CX_MISC`**：`GPU6 gmu rst=1 ret=0 rsc=0 hfi=0`（4/4 满足 `ShengGmuColdStart` 硬复位前置条件）。
