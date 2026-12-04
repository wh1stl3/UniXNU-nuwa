# nuwa recovery 只读补充（2026-11-26）

状态：self-checked。先复用 `recovery/display-input.txt` 和 `nuwa-fdt-resources-20261126.md`，不重复已采 connector modes/status 或无 panel 链接。`adb devices -l` 唯一匹配 nuwa 且处于 recovery，固定该设备；`id` 为 root，`ro.product.device=nuwa`。未监听事件、做自测、设置属性、唤醒、读像素、挂载、读 pstore 内容或访问 raw 分区；未重启。设备序列号不入库。

## 已绑定 input7 / event7

既有记录将 input7 `fts` 和 SPI `fts@0` 关联；本次 `adb -s <serial> shell getevent -lp /dev/input/event7` 查询能力并退出 0。以下是接口声明而非实际触摸测量；所有列出的 ABS fuzz、flat、resolution 均为 0。

| ABS | min | max |
|---|---:|---:|
| MT_SLOT | 0 | 9 |
| MT_TOUCH_MAJOR | 0 | 14400 |
| MT_TOUCH_MINOR | 0 | 32000 |
| MT_WIDTH_MAJOR / MT_WIDTH_MINOR | 0 | 127 |
| MT_ORIENTATION | -90 | 90 |
| MT_POSITION_X | 0 | 14399 |
| MT_POSITION_Y | 0 | 31999 |
| MT_TRACKING_ID | 0 | 65535 |
| MT_DISTANCE | 0 | 127 |

slot 0–9 即接口声明 10 slots；`INPUT_PROP_DIRECT`。声明的 KEY：W、E、O、LEFTBRACE、RIGHTBRACE、S、F、L、Z、C、V、M、F1–F5、UP、LEFT、RIGHT、DOWN、WAKEUP、WWW、BTN_TOOL_FINGER、BTN_TOUCH、`0152`、GOTO；这些只是能力位，不是实测按键映射或事件。

SPI 设备目录没有名称明确且可确认纯读取的固件版本属性。`appid`、`fwupdate`、`fw_file_test`、`selftest_info`、`stm_fts_cmd` 等私有接口副作用及语义未核实，未读取；固件版本在本次安全只读接口中不可得，非断言设备没有固件。

## 显示和背光

本次 `/sys/class/graphics`、`/dev/graphics` 和 `/dev/fb*` 不存在，因此 framebuffer 的 format、stride、bpp 和 virtual_size 无现成 fb sysfs 接口，不推算。已采 connector modes/status/enabled 见旧 `display-input.txt`；本次仅补 `card0-DSI-1/dpms=On`，`uevent` 空，`edid` 长度 128 字节，前 12 字节 `00 ff ff ff ff ff ff 00 44 6d 01 00`；未读取或记录其余内容，不据此判定实际面板。DPMS 与背光瞬时值不能证明画面或刷新率。

`panel0-backlight` 的 `brightness=0`、`actual_brightness=0`、`max_brightness=4095`、`type=raw`、`scale=unknown`；未写入。

## pstore

`mount` 已显示 `/sys/fs/pstore` 为 pstore 挂载；`ls -ln /sys/fs/pstore` 输出 `total 0`，无文件名、无文件长度可列。本次 `command -v` 找到 `/system/bin/cat`、`toybox`、`busybox`，说明 recovery 中存在通用文件 reader，不代表存在数据、持久日志专用解码器或跨重启保留。未读取日志内容、未挂载或改变挂载状态。

## 边界

本范围无已确认安全且尚未采的接口：固件私有属性需先证实驱动 show 实现无主动硬件操作；实际方向/按键事件、面板身份、GOP/XNU surface、帧时序及跨重启 pstore 持久性均未验证，不从 recovery 静态能力推导。
