# nuwa SBU daily 候选 — 2026-11-29

## 刷写前审查与授权

- 主控转述：普通 `reviewer` **PASS**，接受 outer SHA-256
  `7451848c8d89f8779f2684439b6ef5baaf0b82d1869399accc2bdef3186c9ee2`
  与 kernel SHA-256
  `f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe`。
- 主控转述：`deep_reviewer` **PASS WITH CONDITIONS** 的放行条件
  `_vm_map_read_user` 定义与绑定已由普通 `reviewer` 独立核实：
  `BL 0xfffffff0073717a8`，指令字 `0x97e743a5`。
- 本轮刷写 `vendor_boot_a` 与随后重启均已获用户当轮授权；执行结果
  以本轮设备观察记录为准。

状态：主机构建、打包及指定检查 **self-checked**；未提交或 push。
主控转述构建前 `deep_reviewer` **PASS**；独立 `verifier` 尚未完成。

## 构成与身份

- 工作树 `535fed8620fd7e9d395ed16d51bd70a3492a4c8a` 加既有未提交改动；
  UniXNU 本地基座 `693f5d9cae8a408dd18b39f3f9fdc4228c934241`。构建前后
  上游 HEAD 分别均为 nuwa `535fed8620fd7e9d395ed16d51bd70a3492a4c8a`
  与 UniXNU `47657585ad2b357de7d544e7bd94057d0cef6c13`。
- 在上一候选 outer `29203927a0d6b3f8f9906afd7252c18ceb7a834334aacf5d133bfadfad800803`
  的诊断构成上加入主线程 `SBU`、固定主线程首项的 `SBT`、`SBW`/`SBT`
  过期保留及 `~`。保留 `BK/CLI/DSV/SBF/SBW/SGM/SGT/SGD/MCM/UCRT`
  等路径。对上一候选实际内核的 `SBF/DSV/BK/CLI/SGM/SGT/SGD/MCM/UCRT`
  行格式字符串集合逐字节比较相同；这不是所有实现或运行行为相同的证明，
  行预算也可能影响可见性。
- retained v1 daily，构建和打包均未传 `--v1-reset`；`--mg-reset` 是
  另一个既有选项，不是 Data reset。包内无 `sheng-data-reset`，不表示
  删除内核中的 reset 代码。`V1-NODUR` 不证明断电耐久。既有 `UCRT`
  满足门禁后会请求创建目录，本候选不是只读运行候选。旧 `3049bf97…`
  内核含容器属主 fixup，本候选未链接该 fixup。

| 项目 | 数值 |
| --- | --- |
| kernel | `out/nuwa-sbu-candidate-20261129-build/kernel.macho`，52260864 B，SHA-256 `f5195422af0939afe4c7758c541f50aefa5cd67327f2a248e38418f94efcd6fe` |
| outer | `out/nuwa-sbu-candidate-20261129-package/vendor_boot.img`，100663296 B，SHA-256 `7451848c8d89f8779f2684439b6ef5baaf0b82d1869399accc2bdef3186c9ee2` |
| FAT | SHA-256 `d7d555a5559c78c9576150bab8d3b13fbdae98cd2fdd3ba2d9f7798160456be7`，空闲 10968576 B |
| CHMH | SHA-384 `b6eca5e03d0a696cde890d11557c3be73b8695e64b3bdc432fba298757f7060c77380d758e833685bfdfd5ce915ff82f` |
| staged manifest | SHA-256 `06ad2ee8d67ce4593e26d4ad6be7ec0e07323c1a03ca598580bd7ee39e6fbdf5` |

CHMH 是未认证实验绑定；认证仍 **NOT REACHED**。

## `SBU`、`SBT` 与过期标记

- `SBU0 n=<n> chain=<n>[+] img=<main|mix|?> [err=<errno>] ...` 和可选
  `SBU1` 展示最多 12 个成功读取的主线程 `[fp+8]` 值，不包含 `SBF`
  当前 PC/LR。`chain=12+` 表示达到 12 帧上限且下一个 FP 非零；它只是
  采到的帧数和上限标记，**不证明调用链真实性**。目标线程未暂停，
  寄存器、各次内存读取和映像采样非原子，数值可能跨时刻或来自无效、
  被修改的数据；更不能据此证明等待或黑屏因果。
- `img=main` 为显示帧均落在经 UUID 等检查的主映像 `__TEXT`，`mix`
  为部分命中，`?` 为无可确认主映像偏移；帧项 `+` 表示主映像相对装载
  地址的偏移，其余为原始值。`err` 为提前终止错误，零帧时显示
  `SBU n=0 err=... img=? chain=0`；`SBU stale` 为身份变更或样本过期。
  每行按列宽轮换一或两项；第二行及完整帧集不保证可见。
- 仅 process monitor worker 展开；同一目标一次尝试完成后至少间隔
  15 秒再展开。用户栈每帧读取 16 字节、最多 12 帧，附加映像读取
  最多 4 次，总读取次数最多 16 次，并有地址范围及对齐检查。
  `vm_map_read_user` 可缺页或阻塞，**次数上限不是墙钟上限**，阻塞会
  延迟该 worker 后续诊断；设备上的时延、缺页及运行结果尚未验证。
- `SBT` 至多采 32 项，唯一 `THREAD_TAG_MAINTHREAD` 固定为 `t0`；
  不唯一时显示 `main=?`。`t1...` 是该轮非主线程的枚举序号，不是
  稳定 TID；`R/C/S/W/?` 为采样的运行/接收/发送/等待/未知状态，
  `port=?` 不提供接收端身份。`+n` 为该行未显示项，`trunc` 表示截断。
  在 79 列下不保证 32 线程八次采样覆盖，且跨轮线程集合可能变化。
- `SBW` 活跃窗口和 `SBT` 超过 6 秒未更新时保留最近已发布内容并追加
  `~`；列宽不足可退化为带标记的截断行。正常 `SBW ... done` 是冻结
  终态，不因该阈值加 `~`。`~` 不是新采样；`SBW` 的 `CAND` 仍只代表
  候选对端，不证明请求处理或因果。原 600 秒窗口与 done 终态见
  [waitchain 记录](nuwa-waitchain-candidate-20261129.md)。
  更多字段与边界见 [采样设计](nuwa-sb-waitchain-sample-20261129.md)。

## 构建、链接与包审计

- 最终内核构建成功，使用本次 `waitchain-inputs.json` 的
  `derive-nuwa-waitchain-abi.py --staged-inputs` exit 0；`proc.p_comm`
  offset 1464、width 17。`_task_set_uniqueid` 在 map `[102]` 由本次
  `waitchain-task.o` 提供。导出 JSON 的通用 `status` 原样为
  `baseline-only; rederive and recheck the final linked kernel`，不能
  把该字段改称 PASS；本记录依据显式 staged 校验及本次最终链接。
- 深审放行链接门禁：map `[186]` 的
  `osfmk/DEVELOPMENT/vm_map.o` 定义 `_vm_map_read_user`，地址
  `0xfffffff0073717a8`。map `[958]` 为本次 `nuwa_systemos.o`；
  最终 native 与 kernel 的 `_nuwa_sbu_map_read` 在
  `0xfffffff0079a0914` 均直接 `bl` 到该定义。两个最终二进制的
  `llvm-nm -u` 均为空。反汇编留在 build 的
  `native-with-stabs.macho.sbu-link.disasm` 与 `kernel.macho.sbu-link.disasm`。
- `_uio_createwithbuffer` 为 map `[562]`
  `bsd/DEVELOPMENT/kern_subr.o` 的 private external，
  `0xfffffff007711328`；native、kernel、`nuwa_data_mount_prepare` 的
  调用一致。后者调用位于 `0xfffffff0079a5648`；静态帧
  `96+3408=3504 B`。4096 B plist 缓冲在 `__DATA,__bss` 而非该帧；
  默认内核栈 16384 B，静态帧不是实测余量，不包含所有下游调用。
- 对 `3049bf97d49b98b89a1fd533c58e81b627728ecf3cee5aa2c1b666e1344dabdb`
  的实际 outer 与新 outer 分区回读比较：FAT 启动参数 577→576 字节，
  仅删除 `nuwa-sb-stack=900` 并在末尾加入 `nuwa-waitchain=1`；
  其余参数字节及顺序不变，两者均无 `sheng-data-reset`。仅 FAT 中
  kernel、重绑 ADT 和 `unixnu.toml` 内容变化，outer 首尾及其他 FAT
  文件相同；FAT 内 kernel 等于构建内核。
- 最终内核字符串按 `标签+空格` 计数：`SBW` 11、`SBF` 4、`SBU` 3、
  `SBT` 5、`DSV` 2、`BK` 6、`CLI` 2、`SGM` 4、`SGT` 2、`SGD` 2、
  `MCM` 2、`UCRT` 7；另含 `SBU0`、`SBU1` 各 1。无 `CFX `、
  `_nuwa_container_fixup` 或 `_nuwa_container_fixup_row`，mount 对象
  无 `_vnode_setattr` 引用。字符串与静态符号不能证明实机显示。

## 主机检查与复跑

均为 **self-checked**：

- SBU fixture；全部 waitchain fixture（ABI anchor、core、hooks、task-id、
  package、worker、renderer、XNU syntax）；PIX 及并发 fixture（含
  ASan/UBSan）；scanout-cli、display-census；container-snapshot 与
  dirent64 ASan/UBSan；UCRT 普通与 ASan/UBSan；seed guard；post-event
  合成与最终链接检查；SBTH、UFS、XR、crashcap、RG、retained v1，
  均 exit 0。retained fixture 中的 reset/CDB 是主机模拟，不是设备操作。
- outer `--audit-only` 和 `fsck.fat -vn` exit 0；FAT 为 9 files、
  107599/129022 clusters。Windows `git diff --check` exit 0，仅覆盖
  已跟踪文件；本文另做未跟踪文件空白检查。构建脚本 `bash -n` exit 0。
- 首次自写链接门禁因错误假设 `llvm-nm -u` 输出带 `U` 而断言失败；
  实际该模式只输出符号名。修正 host 检查后从已成功的构建及 staged
  derive 续跑，首次失败及后续结果均保留在
  `out/nuwa-sbu-candidate-20261129-host.log`。未修改内核源码或重新打包。
- 标记精确计数及与前版行格式比较在 host 脚本增强后单独重跑成功；
  增强只改 host 复跑脚本，不改变已生成 kernel 或 outer。

独立 verifier 应在 WSL root、该工作树下指定**全新**目录重建并复跑：

```sh
cd /mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
bash out/nuwa-sbu-candidate-20261129-host.sh \
  out/nuwa-sbu-VERIFIER-build \
  out/nuwa-sbu-VERIFIER-package \
  out/nuwa-sbu-VERIFIER-host.log
```

Windows Git 另执行 `git diff --check`。该命令及主机脚本不访问设备；
最终验证由独立 verifier 在最终输入上复跑，集成和验收留给主控。
