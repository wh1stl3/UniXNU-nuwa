# nuwa iOS 18.6.2 (`22G100`) Apple ID / Anisette 对齐记录（2026-12-26 轮次）

- 设备：`<nuwa-serial>`（`slot b`，`COM3`，`nuwa` / SM8550）；`crashes=0`。
- 状态：设备运行 `aid9` 镜像（`.cache/vendor_boot_ios18_appleid9.img`，SHA-256 `a0c20205ddccb2ac96764add5b7f373f8bf119fe12e24940e35da0f20a27fa13`）；按用户要求**未重启**收口。
- 参考：`nx789j-hakios-ios26/userland/inject_store26.m`（`rw_fetch_anisette_headers_ex` / `rw_anisette_configured_url` / `rw_trigger_anisette_reprovision` / `rw_sync_http_request`，18 s 超时）、`nx789j-hakios-ios26/userland/redwood_anisetted.mm`（`GET /`、`/v1/headers`、`/reprovision`）、`pubglite55-UniXNU-nuwa/package/FuxiAppleID.mm`（GSA/AuthKit hook 基线）。
- 凭证与设备标识不入 Git；镜像与调试日志仅在 `.cache/`。

## 本轮改动（`userland/NuwaAppleID.mm` + `profiles/nuwa-ios18/overlay-manifest.json` 的 `libNuwaAppleID.dylib` 条目）

1. **ADI 端点与解析修正**：设备运行 `nx789j` 的 `redwood_anisetted`（apple-auth 0.1.3，`127.0.0.1:6969`），其端点为 `GET /v1/headers`（或 `/`），**没有 `/anisette`**；响应是无 `ok` 字段的纯字典，以 `X-Apple-I-MD` 与 `X-Apple-I-MD-M` 非空判定成功。原 `GET /anisette` 且判 `ok` 必然 404 失败（每轮 `ani sync fail` 约 2 ms 返回）。
2. **取数方式对齐 nx789j**：改用 `NSURLSession` 同步 GET（`nuwa_http_get_sync`，`ephemeralSessionConfiguration` + 信号量、`invalidateAndCancel`），优先读 `/private/var/hakios_sapd/anisette_url.txt`（限定 `http://127.0.0.1:`），否则默认 `http://127.0.0.1:6969/v1/headers`。裸 socket 版本在 `akd` 中 5 ms 即失败，无法判明沙箱/端口语义。
3. **去掉 OTP 缓存**：响应里的 `X-Apple-I-MD` 是时间相关 OTP，原 30 s 快照缓存会复用同一 OTP；改为每次现取（`__thread` 重入保护），与 nx789j 每次 `rw_fetch_anisette_headers()` 一致。
4. **`/reprovision` 对齐**：`AKNativeAnisetteService eraseAnisetteWithCompletion:` 与新增的 `AKAnisetteProvisioningController` `eraseWithCompletion:` 在 erase 时调用 `GET /reprovision`（15 s 冷却，同 nx789j `rw_trigger_anisette_reprovision`）；并补齐 `provisionWithCompletion:`、`syncWithSIMData:completion:` hook（对齐 nx789j `hook_apc_*`）。
5. **超时对齐**：`/reprovision` 与 `/v1/headers` 超时取 **18 s**（对齐 nx789j `rw_sync_http_request(..., 18, ...)`）。4 s / 1.2 s 会在现场 provisioning 期间被截断（`NSURLErrorTimedOut -1001`）。
6. **调试追踪（临时）**：`nuwa_logf` 同时写 `/private/var/mobile/Library/Logs/nuwa_appleid.log`（仅 `accountsd`/`Preferences` 可写）并 UDP 发到宿主机 `192.168.1.2:19999`（`akd` 可见），覆盖 `init/install`、anisette 取数/重签、`ak_add*`、`AKAppleIDSession` 两个 hook、`AIASSession`、`AKNativeAnisetteService` 与 APC 的进入日志。收口前应移除或加开关。

## 实机证据（COM3 + 宿主机 UDP 追踪）

- `aid7`（`ani sync ok` 首现）：`Preferences[269] ani sync ok`、`akd[130] ani bg refresh ok`；`akd` 处理 `gsa.apple.com/grandslam/GsService2/fetchAuthMode`，`akurlsess reqor cb ok=1`；无 `fail/timeout/no-ani`。
- `aid8`（4 s 超时）：`akd[155] apc_erase enter` → `ani get fail st=0 ec=-1001 url=.../reprovision` → 同一时刻 `/v1/headers` 也 `-1001`（单线程 anisetted 正在现场 provisioning）。
- `aid9`（18 s 超时）：
  - `akd[149] ani reprovision apc_erase st=200 ok=1`，`anisetted.log` 同步出现 `provisioned OK (blob=636 B, rinfo=67437824)`；
  - 0.2 s 后 `fetchAuthMode` 再次触发 `apc_erase enter` → `ani reprovision apc_erase st=503 ok=0`、`ani get fail st=503`、`akurlsess reqor cb ok=0`；
  - 即**重签成功但 GSA 的 `fetchAuthMode` 仍被拒**，AuthKit 立刻再次 erase/provision，形成转圈循环。
- 产物（仅本地 `.cache/`）：`aid9` dylib `223,040 B`、SHA-256 `2024167e95e2b24aac2f13583407d9c56805ab50244fc452ae6615be81067e1e`、CDHash `205a122834cbc1a75a9df507738e7a8da5cd8237`；overlay `OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=28107310`；`base-owner-trust.bundle` 29 modules；`vendor_boot` `a0c20205…a27fa13`。

## 待续（下一轮按 nx789j 对齐）

1. **GSA `fetchAuthMode` 被拒**：需要 HTTP 状态与响应体诊断后才能定位。`AAResponse initWithHTTPResponse:data:bodyIsPlist:` 目前只 `os_log`（不可读），且 `akd` 角色不含 `kRoleAbsinthe` 未安装该 hook。建议参照 nx789j 在 akd 侧增加只读诊断（状态码/`x-apple-reason-code`/JSON `ec`）或继续对齐 `AAURLSessionContext`/`AKAppleIDServerResourceLoadDelegate` 四元组。
2. **`AIASSession` hook 未生效**：`aid7/aid9` 的 UDP 日志无任何 `aias enter` 行；`nx789j` 的 selector 为 `requestWithURL:data:clientInfo:proxiedClientInfo:companionClientInfo:appleITeamId:appleIClientId:additionalHeaders:`，本库为 `...teamId:clientId:...`。需确认 iOS 18.6 AuthKit selector 并还原 `Request.cpd` 对齐（nx789j 文档：解决 `ec=-22410/-80044/-7026/-14004`）。
3. **触摸断流（独立专项）**：用户现场确认此前“卡死”是触摸事件丢失而非画面冻结；详见 `docs/nuwa-ios18-crash-todo-20261226.md` 的“修正（2026-12-26 晚）”与 TODO 5。
4. **调试追踪收尾**：交付前移除文件/UDP 日志与 `anihook` 进入日志，或改为环境开关；`overlay-manifest.json` 该条目随最终 dylib 再更新一次。
