# AGENTS.md — UniXNU-nuwa

长期规则见 `../../docs/context-brief.md`；当前阶段、下一步与阻塞一律以 `../AGENTS.md` 为准（本文件不复制进度流水账）；路由见 `../../docs/routing.md`，决策见 `../../docs/decisions.md`。

## 目标
小米 13 Pro（nuwa / SM8550）通过 UniXNU 运行 iOS 27.0.1（donor: iPhone17,2 / 27.0.1 / 24A446，D94AP，xnu-12377 线）。

## 构建与基线
- **共享构建系统（优先）**：已接入 `../../buildkit/`（`bk build`）的目标一律走 `buildkit`，固定复用 `.bk-cache`，单一交付路径 `out/current`，严禁引用历史 `out/<轮次>/`（规则见 `../../docs/context-brief.md`「Buildkit 构建规则」与 `../../buildkit/README.md`）。
- **活动基座**：`../../UniXNU-upstream`（`nuwa-ios27-base` 分支，含 `profiles/os/ios-27.0.1-24A446`）；SoC 共享仓 `../UniXNU-sm8550-common`。
- **官方 format 2 布局**：`board.toml`、`porting.toml`、`feeds.toml`、`configs/nuwa_ios27_defconfig`、`dts/`、`patches/xnu-12377/series`、`package/`（构建树内为 `kits/nuwa`）、`scripts/package.sh`、`proprietary-files.txt`、`local.toml.example`。本机覆盖写 Git 忽略的 `local.toml`，设备输入写 `unixnu.local.toml`。
- `drivers/`、`kits/` 来自基座组件仓，不落本仓；`scripts/` 历史审计工具不再充当 ADT 生成器。

## 本仓硬边界与记录纪律
- 不照抄 sheng 板值（MMIO/IRQ/面板/电源/chip_id 均须 nuwa 证据）；组件一律用规范 ID；启动链绕过补丁保持 opt-in，不列入 `patches/xnu-12377/series`。
- `porting.toml` 是唯一权威记录：改代码同步对应区域的 findings/evidence，提交前在 `../../UniXNU` 目录运行 `python3 scripts/porting-record.py check --device ../nuwa/UniXNU-nuwa --base origin/<分支>`。
- 其余通用硬约束（设备写入授权、ECID/Apple 产物隔离等）见 `../../docs/context-brief.md`。
