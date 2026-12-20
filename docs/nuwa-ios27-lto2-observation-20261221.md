# nuwa iOS 27.0.1 24A446 `vendor_boot_lto2.img` 实机观察（2026-12-21）

## 结论

- 按当轮授权把 `vendor_boot_lto2.img`（sha256 `24797987407975dbdac006ebcb9c089d028ebe74f2b4fa6d924be670f2a8e7dd`，payload kernel `3ef45f1d…`）刷入 `vendor_boot_b`，重启后设备未进入 adb/fastboot，停在探针色块屏。
- 照片判读：新内核到达 **slot 44（`vm_commpage_init()` / `vm_commpage_text_init()` 返回）**，停在 **slot 45（`mac_policy_initmach()` / `vnguard_policy_init()` 返回）之前**。即卡点在 `osfmk/kern/startup.c` 的 `CONFIG_MACF`/`CONFIG_VNGUARD` 段内。
- 与上一轮 `vendor_boot_lto1.img` 的照片（`069baa3c…jpg`，2026-12-20 23:36）逐行对照，slot 行 0–6 的颜色与缺失位置完全一致；因此 **0 unresolved closure references 的 lto2 配对没有改变卡点**，剩余 217 个 stub 函数（82 个唯一目标）仍可能是下一道障碍。
- 本轮未加新探针。

## 设备门禁与刷写

- `fastboot devices`：`<nuwa-serial> fastboot`（唯一）。
- `fastboot -s <nuwa-serial> getvar product`：`product: nuwa`；`current-slot: b`；`slot-unbootable:b: no`。
- `fastboot -s <nuwa-serial> flash vendor_boot_b C:\Users\Public\vendor_boot_lto2.img`：`Sending 'vendor_boot_b' (98304 KB) OKAY`，`Writing 'vendor_boot_b' OKAY`，exit 0。
- `fastboot -s <nuwa-serial> reboot`：`Rebooting OKAY`；约 35 s 后 `adb devices` 与 `fastboot devices` 均无设备（停在探针色块屏）。

## 照片判读方法

- 探针几何（`osfmk/arm/arm_init.c` `nuwa_probe_fb`）：slot `n` 方块位于 `x=(n%10)*80`、`y=220+80*(n/10)`，尺寸 64×64 像素；`slot%10` 列颜色按固定序列循环：0 白、1 青、2 蓝、3 黄、4 橙、5 品红、6 红、7 绿、8 紫、9 灰。
- `osfmk/arm64/start.s` 的入口探针在 `(0,100)` 等处画品红/黄/白方块（照片顶部 y≈358 的一行），不属于 slot 网格。
- 本轮对照片做了颜色采样与方块连通域检测；青色方块因相机曝光/分类阈值在自动检测中漏检，后按像素 RGB 直接采样确认。

## 逐行结果（2026-12-21 00:43 照片）

| slot 行 | 对应位置 | 观察到的方块 | 判读 |
| --- | --- | --- | --- |
| 0（0–9） | `arm_init` 入口到 `cpu_init` | 10/10 全亮（白青蓝黄橙品红红绿紫灰） | slots 0–9 全部到达 |
| 1（10–19） | `processor_bootstrap` 到 `PE_create_console`，含 `arm_vm_init` 13–16 | 10/10 全亮 | slots 10–19 全部到达 |
| 2（20–29） | `PE_init_printf`、`PE_init_platform`、`kernel_bootstrap`、`kernel_bootstrap_thread`、`bsd_init` | 20–26 亮（橙品红青绿红灰白），27–29 黑 | 到达 slot 26；未进入 `bsd_init()`（27–29 缺失） |
| 3（30–39） | 调度器/线程/时钟/设备/`STARTUP_SUB_SYSCTL` | 10/10 全亮 | slots 30–39 全部到达 |
| 4（40–49） | `PE_init_iokit`、`STARTUP_SUB_EARLY_BOOT`、开中断、`initialize_screen`、`vm_commpage_init`、`mac_policy_initmach`/`vnguard_policy_init` | 40–44 为固定色（白青蓝黄橙）；45–49 仍为启动 tag 颜色（紫黄橙品红灰） | 到达 slot 44；slot 45 未画（固定品红未覆盖 tag 色） |
| 5（50–59） | `source_corecrypto14_bootstrap`、`early_random`、`machine_lockdown` | 50 橙、51 青，其余黑 | `source_corecrypto14_start_once` 返回；未到 `machine_lockdown`（50 仍为橙而非固定白） |
| 6（60–69） | `sysctl_register_oid_early` | 60 青、61 绿，其余黑 | slots 60/61 到达 |
| 7+ | 后续启动 | 无 | 未到达 |

- 启动 tag 说明：`__startup_func` 中的 `nuwa_probe_tag()` 从 slot 40 起顺序写入，共 10 个（白/青/蓝/黄/橙/红/绿/紫/品红/灰）；`STARTUP_SUB_SYSCTL` 完成后固定槽位 40–49 会依次覆盖它们。照片中 40–44 已是固定色、45–49 仍是 tag 色，正好锁定执行停在 slot 44 与 slot 45 之间。
- 上一轮 `vendor_boot_lto1.img` 照片（`069baa3c209d1141ef586217614815f7.jpg`）逐行采样得到同样的行 0–6 与同样的行 4 颜色（40–44 固定色、45–49 tag 色），说明 lto2 没有越过该卡点。

## 下一步候选（尚未执行）

1. 在 `mac_policy_initmach()` 与 `vnguard_policy_init()` 之间加细分探针（需重新允许加探针），区分 `mac_policy_initmach()` 内的 `load_security_extensions_function()`（`bootstrapLoadSecurityExtensions()` 加载 security kexts）与 `vnguard_policy_init()`。
2. 静态线索：`kernel.json` 的 `stubbed` 显示 security kexts（`com.apple.security.sandbox`、`com.apple.security.AppleImage4`、`com.apple.security.Image4`、`com.apple.driver.AppleMobileFileIntegrity`）仍引用多个 stub 目标，包括 `OSDictionary`/`OSString`/`IOService::serviceMatching`、`IOBufferMemoryDescriptor` 及 `0xfffffff00b4320d8`/`0xfffffff00b432308` 等；继续收敛剩余 82 个唯一 stub 函数可同时覆盖这条路径。

## 验证状态

- 已验证（设备）：fastboot 门禁、刷写 `vendor_boot_b` 与重启命令均返回 OKAY；照片为当轮用户提供，判读基于像素采样与 `startup.c` 槽位定义。
- 尚未验证：slot 44→45 的具体停点（`mac_policy_initmach()` 还是 `vnguard_policy_init()`，以及是否命中某个 stub 函数）。
