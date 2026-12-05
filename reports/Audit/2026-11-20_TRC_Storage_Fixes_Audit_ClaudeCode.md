# TRC 存盘修复独立只读审计（Claude Code，2026-11-20）

- 执行者：Claude Code（模型 Claude Opus 5.5），会话 UNKNOWN；无子代理。用户授权只读审计，并在审计完成后另行批准把本报告提交、推送到独立分支 `claude/trc-fixes-audit-20261120` 供 Codex 查阅
- 审计对象：修复提交 `fb36ea8`（远程分支 `codex/d2-windows-claude-trc-20261120` 指向同一提交），基线 `0b60a4c`
- 背景文档：`claude/trc-storage-audit-20261120`@`423a6ec` 上的 Claude 原审计、Codex 复核（含增量复核）、Claude 回应，以及 `fb36ea8` 中的 `reports/Audit/2026-11-20_TRC_Storage_Fixes_ClaudeCode.md`
- 方式：逐行读源码；在仓库外编译、运行 Linux Fake 测试；查阅 Qt 6.8.3 源码、PEAK 与 Microsoft 官方资料。**没有修改源码，没有 Windows 构建/CI，没有原生 SDK 或真机**
- 证据分级：【源码事实】【Qt源码】【官方资料】【推论】【Fake】【本机实测】（Linux/Qt 6.8.3/Fake/ASan+UBSan）。采集完整性仍为 UNKNOWN

## 1. 总体结论

**可以合入，但合入前有两件事必须先做；修复文档的一处结论与本机实测不符。**

- **修复本身没有发现问题。** 没有发现会导致丢帧、阻塞 Reader/GUI、或破坏已批准契约的缺陷：Stop 时 4096 次读取上限没变；Ready 判定和记录区间没变；存盘预警仍不停止采集；新增锁存位与 captureFailure、incomplete 互不影响；没有在 Reader 或 GUI 线程上新增磁盘读写。
- **合入前必须做两件事：**
  1. **把 `startFailures(trace_verify)` 改成稳定的断言。** 修复文档称"完整运行时通过"，本机修复版和基线各完整运行一次，这一行都失败（见 P2）。不修的话 Windows CI 会随机失败，容易诱导"重跑到通过"；新增的两个 trace_location 行与它在同一测试函数里，真失败容易被当成老毛病。
  2. **在 Windows CI 上编译并跑完整 D2。** 这批修复从未在 Windows/MSVC 上编译或运行过。
- **首次实测前还缺真设备证据：** H1 依赖 PEAK DLL 写 TRC 时允许共享读；H3 依赖 SDK 回读 TRACE_LOCATION 返回的字符串与设置值一致。两者都没有原生证据，必须先在台架用真 PCAN-USB 确认，不要把第一次确认放到车上。

## 2. 问题列表（按严重程度）

### P1【高｜影响首次实测】H3：回读格式没有原生证据，不一致就拒绝启动

- 位置：`connections/pcanbasicconnection.cpp:621-639`，`unit_tests/d2/fake_pcan_api.h:64-69`
- 证据：
  - 【源码事实】比较前忽略大小写、分隔符、结尾分隔符、`.`/`..`；不处理 8.3 短名与长名、`\\?\` 前缀、联接点或符号链接解析。
  - 【Fake】Fake 的 get 原样回显 set 的字符串，现有测试只证明比较逻辑，不证明 SDK 行为。
  - 【官方资料】PEAK 参数文档 1.0.0（PDF 第 108–110 页）只写"可读写；值为已存在目录的完整路径"，未规定 get 返回原样字符串还是规范化形式；官方示例用 MAX_PATH 大小缓冲，未给该参数长度上限。
  - 【推论】4096 字节缓冲被拒的可能性低；启动前已有 ANSI 往返检查，中文用户名路径在 GBK 系统下可往返。
- 失败场景：若 DLL 内部规范化了路径，每次 Start 都被拒（`Verify Trace location requested=… actual=…`）。fail-closed、不静默，但若首次发生在车上，这次实车测试就浪费了。
- 最小修改：代码不改，保持拒绝启动。实车前在台架用真设备做一次 Start（不接总线也可）；若被拒，按报错中两边原始路径再定比较规则。

### P2【高｜已实测】`startFailures(trace_verify)` 不稳定：基线就有，修复文档结论不成立

- 位置：断言 `unit_tests/d2/tst_pcan.cpp:1861`；生产侧成因 `connections/pcanbasicconnection.cpp:856`；相关 `:490`、`:516-517`
- 根因【本机实测，strace 抓取 session.json 每次写入内容】：
  1. 该行模拟 Trace 打开后回读不一致，返回码为 OK，因此 `lastFailure` 不带 "FAILED/UNKNOWN"，这几个字只在 `latest_event` 的 "session stopped…" 里。
  2. 测试随后再调 `c.stop()`；第二次收尾时 `finalizeTraceNames()` 再次走"无数据"分支，把 `latest_event` 覆盖为 "Trace file check… completeness UNKNOWN"。
  3. 测试读到哪个版本，取决于 Diagnostics 线程最后一次写 session.json 在覆盖前还是后。
- 实测数据：

  | 运行方式 | 结果 |
  |---|---|
  | 单行，双核 | 12 次失败 8 次 |
  | 单行，`taskset -c 0` 单核 | 12 次失败 2 次 |
  | 修复版完整运行 1 次 | 该行失败 |
  | 基线完整运行 1 次 | 该行失败 |

  部分重复运行时后台正在编译，比例只说明存在竞态，不是精确概率。
- 是否掩盖真实问题：不掩盖"采集失败"结论——`hasCaptureFailure()` 断言不受时序影响，落盘结构化字段完整（`capture_failure=true` 两处、`end_reason=startup_failure`）。但：①测试读的是中间版本，没检查最终落盘证据；该路径最终 `latest_event` 总是 "completeness UNKNOWN"，人读易误解；②新增 H3 行在同一函数里，真失败易被忽略；③Windows CI 任一 FAIL 即失败（`tools/ci/qt_test_results.py`），会诱导重跑。
- 最小修改：测试改为检查 session.json 的 `first_end_evidence.capture_failure == true`，不依赖 `latest_event` 文本。可选生产一行：`:856`、`:876` 的无数据事件文本按 `mFailure` 写 "FAILED/UNKNOWN"，与 `:971` 一致。

### P3【中｜需真机】H1：取大小依赖 SDK 允许共享读；退回路径会产生不可清除的误报

- 位置：`connections/pcandiagnostics.cpp:285-316`
- 句柄会不会干扰 SDK 写入或分卷切换：
  - 【Qt源码】Qt 6.8.3 Windows：`QFile::open(ReadOnly)` 调用 `CreateFileW(GENERIC_READ, FILE_SHARE_READ|FILE_SHARE_WRITE, OPEN_EXISTING)`，**不含 `FILE_SHARE_DELETE`**（`qfsfileengine_win.cpp:73、92-98`）；`size()` 走 `GetFileInformationByHandle`，失败时**返回 0 而不是 -1**（`:182-200`）；目录枚举大小来自 `FindFirstFileEx`（`qfilesystemiterator_win.cpp:72、108`）。
  - 【官方资料：Microsoft CreateFileW/FindFirstFileW】共享模式只在打开时检查；已有句柄未给 `FILE_SHARE_DELETE` 时任何进程都不能以删除权限打开（改名、删除失败）；冲突的新打开返回 `ERROR_SHARING_VIOLATION`。FindFirstFileW 说明 NTFS 枚举属性"在少数情况或高负载下可能不是最新"，并推荐 `GetFileInformationByHandle`——修复选择的方法与微软推荐一致。
  - 结论：对 SDK 已打开的写句柄没有影响。仅在 Qt 句柄打开的瞬间（每卷约每 10 秒一次），若 SDK 或其他软件对同一已存在文件以不允许共享读的方式重开、或对其改名/删除，才会失败。【推论】PEAK 文档第 116 页描述分卷为"写满后新建文件"，未提改名或重开，风险低；真实 DLL 行为 UNKNOWN。【源码事实】存储扫描到 Trace OFF、设备释放之后才停止准入（`traceActive` 到 `release():978` 才清零），扫描可能与 Trace OFF 重叠。
- 失败场景：
  - (a) 若 DLL 写当前分卷时不允许共享读，每次都退回目录信息大小（正是 H1 想避开的来源），可能每个会话都锁存"接收增长但TRC未增长"；界面看不出大小来自退回，`trace_size_fallbacks` 只在 health.jsonl/session.json。
  - (b) 某周期用句柄、下周期偶然退回，或 `size()` 失败返回 0，总字节"变小"，锁存不可清除、会被读成"文件被删或截断"的误报。
- 最小修改（约 6 行）：本周期只要有分卷走退回路径，就不判断"回退/无增长"，基线按查询失败重置；另设锁存位（如 16＝"大小来自目录信息，未核实"）并在界面原因中显示；`handle.size()==0` 且 `handle.error()!=NoError` 时按退回处理。没有 Windows 实测前不建议改用 `QFileInfo::refresh()`（Qt 内部用 `GetFileAttributesEx`，对正在写的文件大小是否最新同样 UNKNOWN）。

### P4【中】"存盘可疑"只在明细行，标题行仍显示"Trace Ready，已启用记录"

- 位置：`mainwindow.cpp:90-96`（"Trace Ready" 在 `:93`），`:115`（明细行）
- 证据【源码事实】：锁存只体现在健康摘要明细；生产代码中 `CANConnection::error` 没有任何界面接收者，存盘告警信号发出后不显示。
- 失败场景：SDK 保持 Trace ON 却停止写盘（PEAK 文档只说新建分卷出错时停止记录，未说写到一半出错如何），约 30–40 秒后锁存"接收增长但TRC未增长"，标题行仍是 Ready；车上操作者只看标题行时会做完一个 TRC 不完整的会话。
- 最小修改：`CaptureControlState` 加 `storageSuspect`，标题行在 Ready 后追加"；存盘可疑（已锁存）"；不改 Ready 判定、不停止采集。属产品决定，由用户定。

### P5【中】修复从未在 Windows 编译；新增用例不在 Windows CI 必过清单

- 位置：`tools/ci/run_d2_windows.ps1:268-277`（本次未改）
- 证据【源码事实】：Linux 上分隔符转换函数不转换反斜杠，`traceLocationReadbackEquivalentPath` 在 Linux 上只测到大小写和结尾 `/`，没测到反斜杠。
- 最小修改：在合入候选提交上跑 Windows 全量 D2；可选把 7 个新增行加入必过清单。

### 已核对、未发现问题的项

- 线程安全：新增原子量读写顺序正确（`finalDrainReads` 先写、`finalDrainExit` 后写，读方相反）；唯一瑕疵是锁存位刚置上时界面可能瞬间显示"首次 -1ms前"。
- 磁盘读写：句柄读取只在 Diagnostics 线程（`pcandiagnostics.cpp:451-453 → :285-290`）；H3 是 Worker 上一次 SDK 调用；Stop 新增事件只写内存；界面健康摘要只读原子量。
- 契约：4096 上限未变（`pcanbasicconnection.cpp:744`）；Ready 判定未改（`:118-120`）；锁存不写 captureFailure/incomplete；新字段均为附加，CI 脚本只解析 QtTest 结果。
- 锁存语义：只增不减；首次时间只写一次；每次 Start 新建状态（`:542`），会话间独立。查询失败周期会重置基线，该周期内的删除只体现为"查询失败"位，影响小。
- 最终排空：只对活动采集的 Stop 记录（`:1003`）；措辞符合 Codex 增量复核（达到上限只说"尾部可能未读"，空队列不代表完整）；启动失败后再 Stop 不覆盖最后一条事件。

### 会不会"丢帧却显示正常"或导致首次实测失败

| 路径 | 现在的行为 | 能否看到 | 剩余风险 |
|---|---|---|---|
| QOVERRUN / OVERRUN | `drain()` `:760-772` 计数并锁存采集异常 | 标题行"采集异常" | 次数不等于丢帧数（已知） |
| Stop 尾部 | 新增最终排空结果与读取次数 | 明细行和 session.json | 达到上限只能说"可能"未读（符合契约） |
| 满盘 | 剩余低于 256MiB 时锁存"空间不足" | 只在明细行（P4） | PEAK 文档：新建分卷失败停止记录；若停止，`monitor()` 250ms 内发现 OFF 转为采集异常 |
| SDK 写失败但 Trace 仍 ON | 只能靠"无增长"锁存，至少 30–40 秒 | 只在明细行 | P3、P4 叠加时可能误报或不显眼 |
| 分卷名不符 | 采集中锁存"无增长"；Stop 时命名失败，本次程序运行期间拒绝新 Start | 能看到 | 修复未改，首次实测可用性风险；PEAK 第 116 页示例 `…_PCAN_USBBUS1_1.trc` 符合现有匹配规则，仍需真文件确认 |

## 3. 首次实测前必须先确认的清单（按浪费实车测试的风险从高到低）

1. **Windows CI 全部通过，且针对要带上车的那个提交。** 先按 P2 改稳定，不靠重跑通过。
2. **台架 Start/Stop（真 PCAN-USB、实际笔记本，可不接总线）：** Start 不被 H3 拒绝并出现 Trace Ready；Stop 后"Trace OFF 已确认""设备释放已确认"；无数据命名为 `no_data_not_saved`；session.json 字段齐全；记下 Start、Stop 耗时。被拒时保存报错中 requested/actual 两条路径。
3. **有报文的预检，至少跨一次 100MB 分卷**（台架另一设备发报文属主动发送，需按 AGENTS 自行评估批准；或实车被动采集一段）：真实文件名（首卷是否带 `_1`、编号规则）；`trace_size_fallbacks=0`、`storage_alert_latched=0`；总字节持续增长、分卷切换前后无回退；Stop 无 "naming deferred"、改名成功；记录 `final_drain_exit`；导入 TRC 帧数与 `received` 对比（PEAK 第 108 页：Trace 只记被 `CAN_Read` 读走的报文）。
4. **磁盘余量**远大于"256MiB + 按实测字节速率估算的数据量"，否则一开始就锁存"空间不足"。
5. **判读口径**："Trace Ready"不等于本次采集可用。会话结束检查 `capture_failure=false`、`storage_alert_latched=0`、`read_qoverrun_occurrences=0`、`final_drain_exit`、`trace_size_fallbacks=0`、命名完成；任一不满足，该会话 TRC 不作为完整证据。

## 4. 实际运行的命令和结果

| 命令或动作 | 结果 |
|---|---|
| `git diff 0b60a4c fb36ea8`；`git show origin/claude/trc-storage-audit-20261120:…` 读 3 份报告 | exit 0；未切换分支 |
| 修复版：`cmake -S <repo>/unit_tests/d2 -B /home/dev/build/d2-audit -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64 -DPCAN_BASIC_INCLUDE_DIR=/home/dev/pcan-sdk/Include -DBLUEV8_ASAN_UBSAN=ON && make -j2` | exit 0；2 个警告在原有测试代码 `tst_pcan.cpp:396/400`，不在本次改动内 |
| 基线：同参数，`-S <0b60a4c worktree>/unit_tests/d2 -B /home/dev/build/d2-audit-base` | exit 0 |
| 修复版完整运行：`QT_QPA_PLATFORM=offscreen ./bluev8_d2_fake -o qt-test-full.txt,txt` | exit 1：**178 PASS / 1 FAIL（trace_verify）/ 4 SKIP**（Windows 专用）；无 sanitizer 诊断 |
| 基线完整运行 | 首次被会话中断（部分输出保留）；重跑 exit 1：**170 PASS / 1 FAIL（同一行）/ 4 SKIP**；无 sanitizer 诊断 |
| trace_verify 单行重复 | strace 下 6/6 通过（改变时序）；单核 12 次失败 2 次；双核 12 次失败 8 次；strace 抓到一次失败的完整写入顺序 |
| 7 个新增用例行连跑 8 轮 | 8/8 全部通过 |
| 外部资料 | Qt 6.8.3 源码（GitHub qt/qtbase v6.8.3）；PEAK PCAN-Parameter Documentation 1.0.0（©2026）PDF，SHA-256 `c787c87f82ca5de5736c46681f4973bb29262c3562f7e1a16be61912b4bee1a0`，页码与 Codex 引用版本不同；Microsoft CreateFileW、FindFirstFileW 文档。均于 2026-11-20 读取，原始下载未归档 |
| 未执行 | Windows 编译与 CI、原生 SDK、真机 |

原始测试输出保留在本机仓库外构建目录（`/home/dev/build/d2-audit`、`/home/dev/build/d2-audit-base`），未纳入仓库。本报告是审计意见，不构成实现或测试结论；采集完整性仍为 UNKNOWN。
