# nuwa (SM8550) iOS 18.6.2 (`22G100`) ADSP Sensors FastRPC 线布局修复与实机诊断记录

日期：2026-12-24  
分支：`feat/ios-18.6.2-22g100`（`UniXNU-nuwa`）  
测试机：`<nuwa-serial>`（`slot b`，12 GB RAM / 256 GB ROM）。**未触碰 `<enuma-serial>` 或 `slot a`。**

---

## 阶段 1 代码与单测（已完成）
- **新增 [SensorsFastrpc.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/sensors/SensorsFastrpc.h)**：统一 `sfrpc_pack_meta()` 封包器，严格按 `rpra[N] → invoke_buf[N] → phy_page[P]` 排布，彻底消除原代码 `va + 128` 踩踏 `phy_page[2]`、`phy_page[1..]` 漏填以及 `OPEN` 与 `LISTENER_NEXT2` DMA 窗口重叠三个 bug：
  - Region A（`0x0000..0x7fff`）：`INIT_ATTACH_SNS` 与 `LISTENER_NEXT2`（`META@0x0`, `IN0@0x200`, `OUT0@0x300`, `REQ@0x2000`, `PBUF@0x4000`）；
  - Region B（`0x8000..0x8fff`）：`OPEN(adsp_default_listener)`（完全隔离）。
- **更新 [NuwaSensorProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/sensors/NuwaSensorProbe.cpp)**：
  - 全链路接入 `sfrpc_pack_meta()` + Region A/B 隔离；
  - 扩容 `OpenFile`（`16 → 32`）与 `OpenDir`（`8 → 16`），fd 保持 `>= 0x200`（避开 Hexagon `sys_close` 丢弃 `fd <= 2`）；
  - 新增只读 `/sys/devices/soc0/*` 虚拟节点（SM8550：`soc_id=519`, `revision=2.0`, `family=Snapdragon`, `machine=Kalama`, `platform_subtype_id=0`）；
  - 新增 `gNext2ErrStreak` 防自旋熔断保护（连续 3 次非零 `retval` 即退出 `LISTENER_NEXT2` 循环，绝不拖垮 ADSP）。
- **主机单测 [test_nuwa_sensors_host.c](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/sensors/tests/test_nuwa_sensors_host.c)**：新增 `test_fastrpc_wire_layout()` 字节级断言（无重叠、`pgidx`/页数精确匹配、物理地址非零、异常输入拒绝），**PASS**（`-O2 -Wall -Wextra -Werror`）。

---

## 阶段 2 实机诊断证据（两轮上机，ADSP 零崩溃）

| 轮次 | 镜像 SHA-256 | `INIT` 策略 | `FRPC_TRACE` | `ADSP` / `SENS` | 结论 |
| --- | --- | --- | --- | --- | --- |
| Round 1 (`task-457`) | `2653844d…` | `pid=0`, `0x08010000` (1 inbuf) | `rx(11:-2147482610/0) rx(22:-2147482610/0) open=0/0` | `ADSP st=13 err=0`, `SENS st=3 err=0 rpc=2/0 q190=0` | 无崩溃、无自旋；`0x8000040e` |
| Round 2 (`task-488`) | `6fb7bd9a…` | `pid=1001`, `INIT_CREATE_STATIC("sensorspd")` (3 inbuf) | `rx(11:-2147482492/0) rx(22:39/0) rx(52:39/0) rx(72:39/0) open=0/0` | `ADSP st=13 err=0`, `SENS st=3 err=0 rpc=1793/1789 q190=0` | 无崩溃；`0x80000484` 且未注册 pid 返回 `39`（已加防自旋熔断） |

- **全栈零回归（两轮均 PASS）**：`PANEL mode=120 peak=120Hz sw=1 te_live=8252us dbv=336/328`、`CLK mdp=390MHz`、`VPU st=6 state=2 err=0 fw=0 rpmh=7 irq=2 | VTPV st=2/1 e=0(0:0)`、`AUDIO st=60 rc=0 ioa2=1/0`、`SPK amps=3 pll=0 err=0`、`UCSI st=9 ready=1 pd=5 chg=2 err=0`、`PSCI mode=2 att=78 pd=78 err=0`、`THERM 64.4/47.9/48.9°C`、`crashes=0 failed=6 total=215`、`ADDN files=13 same=13`、`MEM 9198MB`、`DATA st=2 gib=210 er=0`、`WIFI st=17`、`BT st=3`、`HAPTICS st=3`、`FLASH st=2`、`IOKIT busy=0 (quiet)`。
- **设备状态**：`<nuwa-serial>` 已按 `BAT ma < 0` 策略安全退回 `fastboot`（`100% / 4390 mV`）。

## 阶段 2B 实机突破（2026-12-24，`sens11` → `sens17`，ADSP 零崩溃 + 1,714/1,714 `apps_std` RPC 全通）

经 **Gemini Carbon (High)** 只读卡点分析与 2 轮定向修复后，**彻底消除了 `sensor_process` `sns_registry_sensor.c:32` 崩溃**！

| 轮次 | 镜像 SHA-256 | 关键改动 | `FRPC_TRACE` / `ADSP` / `SENS` | 结论 |
| --- | --- | --- | --- | --- |
| `sens11` | `0d7dc260…b856` | `clientId=2001`, `msg.pid=0`, `file=` `sns_reg_config` | `r4..r20` 全过、`r21(stat registry)=0`、`r22(stat "")=2` → `sns_registry_sensor.c:32` | `INIT_ATTACH_SNS` + `OPEN` + `LISTENER_NEXT2` 全通；`file=registry=` 键名错误 |
| `sens12` | `13703b76…c762` | `nuwa_sensor_frpc_trace` 扩至 `2048 B` | `r21=0` 后 `r22..r31(stat "")=2` × 10 → `sns_registry_sensor.c:32` | 完整复现并定位 `file=registry=` 非保留字 |
| `sens14` | `1edd7715…8f91` | Carbon 5 项修复：`file=output=`、`fileExists` 1B、补齐 `apps_std` 8..18/20/30/32、256 KiB DMA / 64 KiB `pbuf`、`stat` `dev/ino/mtime`、`ldob9` 3008 mV、`NuwaPersistOverlay` 512 槽 | `l9=1`, `rpc=1725/1721`, `ov=2`, `UCSI st=9`, `AUDIO ioa2=1/0`, `VPU st=6`, `PANEL mode=120`；尾部仍撞 `sns_registry_sensor.c:32` | 反向 RPC 从 `36` 暴涨至 **`1725/1721`** |
| `sens16` (R1) | `abf9dc5d…dff6` | 修复 `AudioProbe.cpp` `gSharedRpcCh` 早退竞态 + `ERR:`/`LAST:` 环形日志 | `ERR: r1711..r1720(101:1a:/odm/etc/sensors/config)=2` | 前 **1,711 条 RPC 零错误**，精确定位唯一缺口 `/odm/etc/sensors/config` |
| **`sens17` (R2)** | `c4118de2…b2e0` | `isVirtualDir()` 补入 `/odm/etc/sensors`、`/odm/etc/sensors/config`、`/vendor/etc/sensors/registry` | **`ADSP st=13 err=0`（无崩溃）**、**`ERR: (none)`**、`rpc=1718/1714`、`q190=0` | **`sns_registry` 完整通关**，`THERM 47.9/45.9/46.1°C` |

- **`sens17` 全栈回归**：`PANEL mode=120 peak=120Hz sw=1 te=16500->8190us dbv=336/328`、`VPU st=6 state=2 err=0 fw=0 rpmh=7 irq=2 | VTPV st=2/1 e=0(0:0)`、`AUDIO st=60 rc=0 ioa2=1/0`、`SPK amps=3 pll=0 err=0`、`UCSI st=9 ready=1 pd=5 chg=2 err=0`、`BAT pct=94% mv=4339 ma=-546`、`WIFI st=17`、`BT st=3`、`HAPTICS st=3`、`FLASH st=2`、`MEM 9198MB`、`DATA st=2 gib=210 er=0`、`THERM 47.9/45.9/46.1°C`；`softwareupdated` 出现 1 次 `sig11`（与 ADSP 无关）。
- **主机单测**：`test_nuwa_sensors_host`（`-O2 -Wall -Wextra -Werror`）**PASS**。
- **Wave 2 `q190=0` 专项审计与止损（2026-12-25）**：
  - 实时核查 `UniXNU-sm8550-common/kits/Sm8550Platform/ipc/QcomQrtr.c`：已完整实现 `QCOM_QRTR_RESUME_TX`（`type = 7`，确认 `confirm` 字段回包）与 `QCOM_QRTR_NEW_SERVER`（`type = 4`）登记，不存在 `enuma` 早期缺失 `RESUME_TX` 的协议缺口。
  - 实机遥测（`w1_2_wifi.img`）：
    - `ADSP st=13 err=0 smp=0x6 items=0x30c qmp=0x1704 msg=4963/4860 ch=0x400f`
    - `QRTR st=3 rx=19 tx=11 lr=7 la=7 bad=0 un=0`（7 次 locator 请求全部应答，`bad=0`，`un=0`）
    - `SENS st=3 err=0 pers=1/325 wr=0 rpc=1718/1714 q190=0 fnd=0 str=0 ov=2 chip=lsm6dso_0,ak0991x_0_platform,bmp5_0_platform,bmp5_0,tcs3720`
  - **止损结论**：`apps_std` 反向 RPC（1,718/1,714）与 QRTR 服务定位器（7/7）均已零错误通关，`q190=0` 属于 `sensor_pd` 完成注册表读取后尚未发布 `0x190`（待后续排查物理传感器供电轨/GPIO 或 `sns_reg` 后段初始化依赖）。按止损原则**严禁冒险改动 ADSP/FastRPC 主链**，完整保护 `ADSP st=13 err=0` 与 `AUDIO st=60 rc=0` 稳态基线。
- **跨仓参考**：已只读 `git fetch` 拉取 `UniXNU-sm8550-common` `origin/main`（`69cbd21`），确认 `kits/Sm8550Platform/sensors/{QcomAlsHidCore.h,QcomQshAls.h,QcomQshPb.h}` 可直接供后续 Stage 3 复用。
- **设备状态**：按 `BAT ma < 0` 策略与 2 轮止损收口要求，`<nuwa-serial>` 已安全停在 **`fastboot`**（`battery-voltage: 4362 mV`，`slot b`）。

## 后续建议（接续 `q190=0` → Stage 3）
- 当前 `sns_registry` 已在零崩溃、零错误下读取完 325 份只读 `persist` 注册表（`ERR: (none)`，`rpc=1718/1714`）。下一步需排查 `q190=0`（为何 `sensor_process` 在完成 `sns_registry` 初始化后尚未向 QRTR 广播 `0x190`，可重点检查 `sensors_pd` 后续是否等待 `QMI`/物理总线或 `apps_std` 目录下的 `sns_reg_config` / `odm` 配置 JSON，以及 `ldob9` 之后的其余电源轨/GPIO）。
- 一旦 `q190=1` 且 `SENS st=5`，按 Carbon 审查方案接续 Stage 3：独立 4 个 `NativeHidInput` 传感器子实例（不动触控实例；Orientation 带 8B µs 时间戳 + `'ashd'` UserClient；ALS 复用 `QcomAlsHidCore.h` + slot `198` `dispatchEvent`）、在 `sensors>=3` 时放开 `com.apple.locationd` 并动态挂载 `IODeviceTree` 节点。
