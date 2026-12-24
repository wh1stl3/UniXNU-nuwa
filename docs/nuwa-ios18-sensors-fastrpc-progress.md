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

## 后续建议
- 当前 `NuwaSensorProbe` 已具备干净的 FastRPC 线布局、`/sys/devices/soc0/*`、32/16 槽位及防自旋保护；后续需对齐 SM8550 ADSP `sensors_pd` 的确切 `INIT_ATTACH` / FastRPC 域创建参数（对照 Linux `fastrpc_init_attach` / `qcom,fastrpc-domains`）即可推进至 `q190=1` 与阶段 3 系统 HID/UI 闭环。
