# nuwa（Xiaomi 13 Pro / SM8550）构建与刷机指南

本文档面向开发者与 LLM 自动化代理，覆盖三仓布局、外部专有输入提取、GitHub Actions / 本地 `buildkit` 构建、`slot b` 安全刷机与回退 Android 排错流程。

## 1. 三仓与分支布局

建议在统一工作目录并排放置以下仓库：

| 仓库 | 分支 | 用途 |
| --- | --- | --- |
| `UniXNU-nuwa/` | `main`（默认 iOS 18.6.2 `22G100`） | 板级配置（`board.toml`）、补丁、DTS、内核包与验收记录 |
| `UniXNU-sm8550-common/` | `feat/ios-18.6.2-22g100` | SM8550 共享 SoC DTSI、配置与公共补丁 |
| `uefi-nuwa/` | `feat/ios-18.6.2-22g100` | Mu-Silicium UEFI 固件（`nuwaPkg`） |
| `UniXNU-upstream/` | 只读基座 | `unixnu` CLI、`components.toml` 与 `porting-record.py` |

冻结历史分支（仅作参考/回退，不在其上开发）：
- `ios-16.7.16-20h392`：iOS 16 历史基线
- `feat/ios-27.0.1-24a446`：iOS 27 冻结基线

## 2. 前置条件与外部输入提取（零专有文件入库）

本仓库**不包含任何固件、IPSW 或签名凭证**。所有外部输入按 `proprietary-files.txt` 在本地或私有构建环境中准备：

1. **公开 iOS IPSW**：获取 `iPhone14,3` / `D64AP` iOS 18.6.2 (`22G100`) 官方 IPSW，提取 `KernelCache`、`DeviceTree`、`StaticTrustCache`、`Cryptex1,SystemTrustCache` 及运行时所需的 `dyld_shared_cache` / 系统库。
2. **小米官方 OTA 包**：从对应 `nuwa` 官方 ROM `payload.bin` 只读提取 ADSP、VPU（`vpu30_4v.mbn`）、Wi-Fi（`ath12k`）、蓝牙与音频相关固件，存放于 `.cache/` 下对应目录（已在 `.gitignore` 中排除）。
3. **UEFI 二进制**：按 `proprietary-files.txt` 从 `Project-Silicium/Device-Binaries` 检出 `Binaries/nuwa/**` 至 `uefi-nuwa/Binaries/nuwa/`，并校验清单 SHA-256。
4. **GPU 加速 Overlay**：通过 `scripts/assemble_rootfs_overlay.py` 读取 `profiles/nuwa-ios18/overlay-manifest.json`，从本地 `.cache/overlays/` 总装 `gpuaddon.bin` 与 `owner-trust.bundle`。

## 3. 构建与打包方式

### 方式 A：GitHub Actions（推荐用于 Fork 复现与 CI 门禁）
- **Layer 1（自动门禁，`.github/workflows/ci.yml`）**：Push / PR 触发，零专有文件依赖。依次执行 `porting-record.py check`、全量 10/10 主机 C ASan+UBSan 单测及隐私/二进制红线检查。
- **Layer 2（按需打包，`.github/workflows/package.yml`）**：Fork 本仓后在仓库 Secrets 中配置 `UNIXNU_UNIQUE_CHIP_ID`（留空则由打包流程或本地脚本处理），通过 `workflow_dispatch` 选择 `DEVELOPMENT` / `RELEASE` 触发打包，产物为短留存私有 Artifact。

### 方式 B：本地 `scripts/package.sh` / `buildkit`
```bash
# 1. 官方规范校验（需指向含 NativeMetal 定义的上游 UniXNU）
python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .

# 2. 运行主机 C ASan+UBSan 单测（示例）
clang -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -Ipackage tests/test_nuwa_haptics_host.c -o /tmp/t_hap && /tmp/t_hap

# 3. 通过标准模板脚本调用 unixnu release 打包（读取 board.toml [package]）
scripts/package.sh --os ios-18.6.2-22G100 --check
```

#### 本地 `buildkit`（`bk build`）前置检查与避坑清单（必做）
1. **核对正确 ext4 绑定挂载**：每次 `bk build` 前运行 `wsl -e findmnt -n -o FSTYPE,SOURCE,TARGET <目录>`，确认以下三个目录均为 `ext4`（**切勿误传外层 `nuwa/.bk-*`**）：
   - `/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-cache`
   - `/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.bk-work`
   - `/mnt/d/Code/PortingiOS/nuwa/offline-sources`
2. **固定代理环境**：必须显式导出 `HTTP_PROXY`/`HTTPS_PROXY`/`http_proxy`/`https_proxy=http://127.0.0.1:7890`；**严禁 `env -u` 清除代理**，否则 `prepare-xnu-source.py` 裸连 GitHub 会无限阻塞，且破坏缓存环境一致性。
3. **固定 `wsl -u root` 与固定 `--cache-root` / `--work-root`**：统一传入 `UniXNU-nuwa/.bk-cache` 与 `UniXNU-nuwa/.bk-work`，避免 `HOME`/`TMPDIR` 漂移击穿缓存。
4. **新增 `package/*.h` 头文件同步登记 `profile.json`**：凡新增被内核/包源码 `#include` 的头文件，必须同步写入 `profiles/nuwa-ios18/profile.json` 对应节点输入，并先跑 `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`。
5. **改 XNU 补丁先离线 `git apply --check`**：修改或新增 `patches/xnu-11417/*.patch` 后（建议用 Python `difflib.unified_diff` 基于 `offline-sources/xnu-11417.140.69` 只读生成），启动 `bk build` 前必须先执行 `git -C offline-sources/xnu-11417.140.69 apply --check <patch>` 验净。
6. **构建后清理临时目录**：构建成功并写入 `.bk-cache` 后，清理失败残留 `.bk-work/build-*`，交付产物统一输出至单一固定路径 `out/current`。

打包输出上限由 `board.toml` `[package] boot_partition_bytes = 100663296`（96 MiB）强约束，超出上限会直接被拒绝。

## 4. 刷机前置检查与红线分区禁区

刷机前**必须**逐项核对：
1. `fastboot getvar product` 输出为 `nuwa`（严禁混刷其他 SM8550 机型）。
2. 镜像文件大小 `0 < size <= 100663296` 字节（96 MiB），并核对 `sha256sum`。
3. 设备电量 `>= 25%`（建议连接稳定 USB 供电或处于 80% 以上）。
4. **红线分区禁区**：严禁擦除或刷写 `slot a` 任何分区、`xbl`、`abl`、`tz`、`persist`、`modemst1/2`、`fsg`、`metadata`、`cdt` 或 `ddr`。仅允许刷写 **`vendor_boot_b`**。

## 5. 一键刷入 `slot b`（Windows PowerShell）

```powershell
powershell -ExecutionPolicy Bypass -File scripts\flash_nuwa_slotb.ps1 `
  -Image .cache\vendor_boot_ios18_p0_ux_final.img `
  -WaitPort
```

该脚本自动执行：校验设备 `product == nuwa` → 校验镜像大小 `<= 96 MiB` → 刷写 `vendor_boot_b` → `fastboot set_active b` → 验证 `unbootable=no` 且 `retry-count=7` → 等待 USB CDC-ACM 串口上线。

## 6. 回退 Android 与常见排错

- **回退 Android（`slot a`）**：进入 `fastboot` 后执行：
  ```bash
  fastboot set_active a
  fastboot reboot
  ```
- **启动失败或卡死排查**：本分支内核支持自动把 panic 摘要写入 `ramoops` 并落回 `fastboot`；下一次启动后通过串口发送 `last-hang`、`prev-log`、`crash` 与 `status` 读取现场。严禁刷入 `reboot = None` 驻留镜像。
- **串口常用命令**：`ping`、`status`、`fps`、`fps-reset`、`snap preview`、`trace-start` / `trace-stop` / `trace-dump`、`crash`、`last-hang`、`fastboot`。
