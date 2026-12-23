# nuwa iOS 18.6.2 (`22G100`) Preflight

> 日期：2026-12-23
> 分支：`feat/ios-18.6.2-22g100`（`UniXNU-nuwa` 与 `UniXNU-sm8550-common` 均从 `milestone/ios-27.0.1-24a446` / `faae9e7` 切出）
> iOS 27 回退锚点：`d:\Code\PortingiOS\nuwa\backups\ios27-24a446\vendor_boot_b_bk71.img`（`100663296 B`，SHA-256 `46D48D22BDFEF67A80E502197A2EFC55BBA9496A7678C3C667FC31AEA341E1A0`）

## 1. 机型与目标 IPSW 核对（重要）
- 本仓已有 5 份 `22G100` 符号/ABI JSON 均针对 **`D64AP`**。
- 在参考仓 `pubglite55-UniXNU-nuwa` 中，**`D64AP` 对应 `iPhone14,3`（iPhone 13 Pro Max，`chip_id=33040`，`board_id=14`，`1284×2778 @3x`）**；而 `iPhone14,2` 对应 `D63AP`。
- **行动项**：下载 `22G100` Restore IPSW 前确认选择 **`iPhone14,3_18.6.2_22G100_Restore.ipsw`（D64AP）**，即可直接零修改复用全部 5 份既有 `22G100-d64ap` JSON。

## 2. 本仓已有 `22G100 (D64AP)` 资产清单
| 资产路径 | 大小 / 说明 | 状态 |
| --- | --- | --- |
| `scripts/fileset-22G100-d64ap-symbols.json` | 49,193 B | 就绪 |
| `scripts/hid-device-22G100-d64ap.json` | 9,938 B | 就绪 |
| `scripts/legacy-display-22G100-d64ap.json` | 30,565 B | 就绪 |
| `scripts/usb-xdci-22G100.json` | 22,707 B | 就绪 |
| `scripts/usb-xhci-22G100.json` | 27,159 B | 就绪 |
| `scripts/build-adreno740-kits.py` | 已支持 `IOS_VERSION` 主版本 `18` / `22G100`（`__DATA,__data` firmware section） | 就绪 |

## 3. 缺失外部输入核验结果
| 外部输入 | 目标路径 / 主机 | 当前状态 | 说明 |
| --- | --- | --- | --- |
| `22G100` Restore IPSW | `D:\Code\PortingiOS\ipsw\` | **缺失** | 当前仅存在 `iPhone17,2_27.0.1_24A446_Restore.ipsw`（12.3 GB）；建议下载 `iPhone14,3_18.6.2_22G100_Restore.ipsw` |
| `xnu-11417.140.69` 源码 | `D:\Code\PortingiOS\nuwa\offline-sources\` | **缺失** | 当前仅存在 `xnu-12377.121.6` 与 `xnu-8796.101.5-trustcache`（参考 commit `43a90889846e00bfb5cf1d255cdc0a701a1e05a4`） |
| `iPhoneOS18.x.sdk` | `macos-vm` `/Users/wh1stl3/sdks/` | **缺失** | `macos-vm` SSH 可达，当前仅有 `iPhoneOS16.5.sdk`、`iPhoneOS27.3.sdk`、`iPhoneOS27.3-ldcompat.sdk` |
| `profiles/os/ios-18.6.2-22G100` | `UniXNU-upstream/profiles/os/` | **缺失** | 可参考 `pubglite55-UniXNU-nuwa/unixnu-patches/0003-ios-18.6.2-22G100-iphone14-3.patch` 在私有/板级侧定义，**不修改只读上游** |

## 4. `NativeMetal`（零 Vulkan）对 `22G100` 的 AIR/Metal ABI 兼容性评估
- **`air-to-nir`**：支持 Apple AIR `2.4–2.9`（`bitcode_reader.cpp`），完全覆盖 iOS 18.6.2 AIR bitcode。
- **`NativeAdrenoMetalV2`**：当前主要面向 iOS/macOS 27，迁移至 `22G100` 需重点审计 4 项（原 `pubglite55` 针对旧 `metal2vulkan`/`AdrenoMetal` 的补丁不直接适用）：
  1. 4 字节 buffer 对齐（对应 `pubglite55` `0008-nuwa-ios18-metal-buffer-4b-alignment.patch`）；
  2. Extended-range fetch/blend（对应 `0010` / `0011`）；
  3. `22G100` `backboardd` framebuffer 分支与 `NuwaBacklightMode.dylib` SWIZZLE 签名；
  4. `backboardd` / `SpringBoard` `air-cache.nmpack` 缓存路径与沙盒访问。

## 5. `buildkit` 9 节点 DAG 与关键文件迁移清单
目标 DAG（`profiles/nuwa-ios18/profile.json`）：
`xnu-objects` → `{upstream-archives, board-storage, board-bootprogress, board-display}` → `kernel-link` → `prelink` → `payload` → `vendor_boot`

| 文件 / 模块 | 来源 / 方案 | 工作量 |
| --- | --- | --- |
| `scripts/data/ioaccelerator-base-abi-22G100.json` | 直接从 `pubglite55-UniXNU-nuwa` 导入（676 B，`kernelcache_sha256: 56e7a922…`，`instance_bytes: 136`，`virtual_entries: 168`） | 低 |
| `scripts/software-aes-22G100.json` | 全仓均无，拿到 `22G100` kernelcache 后用 `build-software-aes-bindings.py` 审计提取 | 中 |
| `patches/xnu-11417/` | 参考 `pubglite55-UniXNU-nuwa/patches/xnu-11417/`（118 补丁 / 119 行 series），并移植 `nuwa-window-outside-memory-adoption` | 中–高 |
| `configs/nuwa_ios18_defconfig` | 基于 `pubglite55` 对齐当前 `nuwa_ios27_defconfig`（开启 `CONFIG_XNU_BOOT_PROGRESS=y`） | 低 |
| `scripts/policies/ios-18.6.2-22G100/` | 导入 `OS/`、`SystemOS/` 并补齐 `prelink-regression.json` | 低–中 |
| `profiles/nuwa-ios18/` + `board-display` 脚本 | 从 `profiles/nuwa-ios27/` 复制派生，指向 `xnu-11417.140.69`、`legacy-display-22G100-d64ap.json` 与 `dpu-ubwc=0` 线性直扫 | 中 |
| `payload` `text_fixups` + `.cache/data-deltas-22G100.bin` | 待 `22G100` IPSW 就绪后提取 | 中 |

## 6. Feature 不退化清单（对齐 `milestone/ios-27.0.1-24a446`）
- **显示**：`1320×2934` @ `390 MHz` 120 Hz + `ca-triple-buffer=1` + `ca-free-wakeup=1` + 稳定线性 2-LM 直扫（`dpu-ubwc=0`、`dpu-fp16-gc=0`）+ `AppleARMBacklight`（`kPanelDefaultLevel = 650` + `120 ms` 淡入）。
- **内存与存储**：`4 GiB` 静态安全窗口 + `xnu-11417` 窗外内存动态采纳（8 GB / 12 GB 通用）+ 4 档 `NUWADLT1` 稀疏 Data 自动扩容（`92 / 206 / 210 / 450 GiB`）。
- **电源与外设**：`NuwaCpuFreq` + `PSCI` + TSENS + `NuwaSleep` + ADSP 共享 FastRPC 通道（`24` intent）+ `UCSI owner=32779` USB-PD 3.0 + `XM_PROP_MTBF_CURRENT` 15 s 续命 + WCN7850 Wi-Fi（含 `use_tempaddr=0` / `drain_disconnect()` / `wifid,airportd,configd`）+ 蓝牙 + CS35L41 外放/录音 + 马达/手电筒 + 传感器 + OEM 曲面防误触 + VPU30 硬解 + `SoftwareAES`（含 ARMv8 硬件 SHA-256）。
- **Stage 3**：零拷贝 `libNuwaAppleID.dylib` + `org.unixnu.anisetted`（`127.0.0.1:6969`）。
- **硬约束**：`BOOT_ARGS < 608 B`、`size_mib = 185`、不改 UEFI 倒计时、零新增 `-Wno-*`、严禁触碰 `<enuma-serial>` / `slot a`、不跨用 `enuma` 资产。

## 7. Stage 1 开工前待人工确认/准备
1. 确认目标 IPSW 为 **`iPhone14,3_18.6.2_22G100_Restore.ipsw`（D64AP）**（或改为 `iPhone14,2` D63AP 并重新提取 5 份 JSON）；
2. 补齐 3 项外部输入：`22G100` IPSW、`xnu-11417.140.69`、`macos-vm` `iPhoneOS18.x.sdk`；
3. 确认后即启动 Stage 1 构建（**暂不覆盖当前 `<nuwa-serial> slot b` 的 iOS 27**）。
