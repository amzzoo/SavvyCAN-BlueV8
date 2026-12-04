# D2 独立审计交接：三项待处理事项（Claude Code，2026-12-05）

- 执行者：Claude Code（模型 Claude Fable 5.2），会话 `1434a78f`，无子代理。
- 授权：用户 2026-12-05 先要求对 `codex/d2-windows-claude-trc-20261120` 做只读独立审计，随后要求“继续，然后提交，让另外窗口改”。本批只新增本文件。没有改代码，没有改 `PROJECT_STATUS.md`（唯一 Checkpoint 在主工作区维护，本机没有主工作区）。
- 基线：审计对象是 `codex/d2-windows-claude-trc-20261120` @ `e1baad8cab46c3ba3130cf6c07d7119e276e3d59`。本文行号已在 `codex/d2-windows-claude-audit-fixes-20261205` @ `fdf525dcd1f827b350e19fd93e6267a1301ea218` 上复核，接手窗口可以直接定位。
- 方法：只读源码、测试和既有记录。没有构建，没有运行测试，没有接触 PCAN 硬件或原生 SDK。下文“事实”只指能在源码、测试或文档里直接读到的内容；设备、驱动和 Windows 电源行为一律标为“推测”或“待验证”。
- 本机共享锁：写入前用 `tools/bluev8_backup.py guard-acquire` 取得，提交后释放。

## 1. 结论

在 `e1baad8` 上没有发现新的、会导致无声丢帧或意外发送报文的代码缺陷。`unit_tests/d2/tst_pcan.cpp` 全文读过，没有发现假通过。

有三项既有记录没有覆盖、实车前需要处理的事项：

| # | 事项 | 性质 | 建议 |
|---|---|---|---|
| A | 采集期间不阻止系统睡眠，也不把睡眠识别为采集缺口 | 源码事实加行为推测；可能造成没有标记的数据缺口 | 实车前必须落实电源设置；代码修改可选，范围需用户确认 |
| B | 非致命故障把状态首行锁存为“采集异常”，从首行看不出是否仍在记录 | 源码事实；是误操作风险，不丢数据 | 小改首行文案（L1） |
| C | 低帧率下“接收增长但 TRC 未增长”可能误锁存；`fdf525d` 之后它会改写状态首行 | 判定逻辑是事实；是否触发取决于 SDK 落盘粒度（未知） | 先台架测，再决定是否改判定 |

## 2. 事项 A：采集期间的系统睡眠

### 事实

- 全仓库 `*.cpp`、`*.h`、`*.pro`、`*.txt`、`*.cmake` 中没有 `SetThreadExecutionState`、`PowerCreateRequest`、`PowerSetRequest`、`WM_POWERBROADCAST`、`PBT_APM*`、`nativeEvent`、`ES_SYSTEM_REQUIRED`（在 `fdf525d` 上 `git grep` 无命中）。
- 文档里睡眠/唤醒只作为未执行的测试项存在：`PROJECT_REQUIREMENTS.md:44`（R-CLOCK，PLANNED）和 `:62`；`reports/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md:241`、`:437`（D07）、`:714`；`reports/Development/DECISION_LOG.md:53`（“未验证：…热插拔/睡眠”）。
- 唯一和时间跳变有关的逻辑在诊断采样里：两次采样间隔超过周期时计 `missed_periods`，并置 `incomplete`（`connections/pcandiagnostics.cpp:166`–`:168`）；每条 `health.jsonl` 采样带 `utc`、`mono_ms`、`interval_ms`、`missed_periods`（`:189`–`:190`）。界面上对应“诊断证据不完整”（`connections/pcanbasicconnection.cpp:450`）。这个标志不置采集异常，而且任何一个 Status/Error 帧也会置它（`:692`），所以它不能说明发生过睡眠。

### 触发条件

采集中笔记本进入睡眠：空闲超时、合盖、按电源键、电池电量临界，或 Modern Standby。车内采集时合盖放在座位上、长时间没有键鼠输入，都是常见情形。

### 影响（推测）

- 如果设备在唤醒后重新枚举：之后的 `CAN_Read`、`CAN_GetStatus` 或 Trace 回读预计返回硬件类错误，走致命路径并释放设备（`connections/pcanbasicconnection.cpp:773`、`:802`）。这种情况界面可见。
- 如果设备句柄和 Trace 在唤醒后仍然可用：睡眠期间的帧没有进入驱动队列，不一定出现 QOVERRUN；TRC 里只表现为一段时间没有报文，和总线安静无法区分；界面不置采集异常。本项的风险在这里。
- 会发生哪一种、TRC 时间偏移在唤醒后是否连续，取决于 PEAK 驱动和机型，目前没有证据。

### 实车前必须做（不需要改代码）

1. 采集电脑的电源设置：接通电源和电池两种状态都设为从不睡眠；合盖和电源键动作设为不执行任何操作；关闭 USB 选择性挂起。
2. 台架做一次：采集中手动睡眠约 60 秒再唤醒，记录界面状态、`events.txt`、`health.jsonl` 和 TRC 时间偏移，确认属于上面哪一种情况。
3. 现场规则：采集中电脑睡过，该段作废重采。事后可以查 `health.jsonl` 里 `interval_ms` 和 `utc` 的跳变。`utc` 一定会跳；`mono_ms` 用 `std::chrono::steady_clock`（`connections/pcandiagnostics.cpp:26`–`:30`），推测在 Windows 上也包含睡眠时间，未实测。

### 可选代码修改

属于采集契约（L2），是否纳入本批范围请用户确认。

- 采集 active 期间持有“系统必需”电源请求：`SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`，或 `PowerCreateRequest` 加 `PowerSetRequest(PowerRequestSystemRequired)`。停止、失败和析构时撤销。`SetThreadExecutionState` 是线程级状态，设置和撤销要在同一个存活线程上。
- 主窗口处理 `WM_POWERBROADCAST`（`PBT_APMSUSPEND`、`PBT_APMRESUMEAUTOMATIC`）：写一条事件并锁存采集异常，文字说明挂起区间内数据缺失。这符合“记录异常不能显示可靠”。挂起通知里不做 SDK 调用。
- 局限：以下来自对微软文档的记忆，本轮没有核对官方页面，实现前请核对。电源请求只阻止空闲超时睡眠，不阻止合盖、电源键和电量临界；Modern Standby 机器在电池供电时对电源请求另有时限。所以代码修改不能代替上面的电源设置。

## 3. 事项 B：“采集异常”首行不区分是否仍在记录

### 事实

- `fail(reason, code, false)` 置 `mFailure`，但不停采（`connections/pcanbasicconnection.cpp:512`–`:521`）。`mFailure` 只在下一次启动时清除（`:547`）。
- 不停采的调用点有四处：Status 帧数据非零（`:695`）、Error 帧（`:697`）、`CAN_Read` 返回非 OK（`:770`，其中总线告警和 OVERRUN/QOVERRUN 不会接着释放设备）、`CAN_GetStatus` 状态变化（`:806`）。启动时显式打开了 Error 帧和 Status 帧（`:613`–`:614`）。
- 状态首行的优先级是 `info.failed` → “采集异常”，排在“存盘可疑”和“Trace Ready”之前（`mainwindow.cpp:119`–`:122`）。`traceReady` 的定义含 `!info.failed`（`connections/pcanbasicconnection.cpp:119`）。
- `fdf525d` 之后，原因和记录状态都能读到，但不在首行：同一行后面有“Trace关闭：仍为 ON”（`mainwindow.cpp:141`），下方有“最近后端错误”（`mainwindow.cpp:146`）和摘要里的 OVERRUN/QOVERRUN 次数、“最近故障”（`connections/pcanbasicconnection.cpp:442`–`:479`）。

### 触发条件（推测）

一次会话里出现任何一个 Error 帧或总线告警状态，例如起动机拖动时的电压跌落、点火开关切换、模块唤醒。一旦出现，首行变成“采集异常”并保持到停止。实车上出现的频率未知。

### 影响

不丢数据，Trace 继续。风险在操作层面：

- 操作者看到“采集异常”而中止一段有效采集。
- 如果每段都显示异常，操作者会习惯并忽略它，真正的 QOVERRUN 被同一个首行盖住。
- `fdf525d` 新增的“存盘可疑”首行在 `info.failed` 为真时不会出现，只留在下方摘要里。

### 建议修改

L1，只动 `mainwindow.cpp:119` 附近的文案和分支：

- `info.failed` 为真、采集仍 active 且 Trace 未关闭时，首行改成“采集继续中；出现过异常（原因见下方），完整性未确认”一类文字。
- `info.failed` 为真且已不在采集时，保留“采集异常”，并写明已停止记录。
- `info.failed` 和 `info.storageSuspect` 同时为真时，首行同时点出存盘可疑。
- 不改 `mFailure` 的锁存语义，不改 `traceReady` 的定义，不自动清除。
- 判断是否仍在记录不能用 `traceReady`，它在失败后恒为假；可以用 `info.active` 和 `info.traceClosure`。
- 补一个状态行用例；现有用例如果断言了“采集异常”原文，需要同步。

### 实车前必须做

首次接车先短采一段含点火和启动的会话，看首行、`events.txt` 和 OVERRUN/QOVERRUN 次数，确认锁存是否出现以及原因。操作卡上写明判定标准：是否丢帧看 OVERRUN/QOVERRUN 次数，是否仍在记录看“Trace关闭”字段。

## 4. 事项 C：低帧率下存盘“无增长”可能误锁存

### 事实

- 存储观测每 10 秒一次（`connections/pcandiagnostics.cpp:243`）。本周期 `received` 比上周期多、TRC 总字节数不变，无增长计数加一；连续 3 次判为可疑并锁存 `StorageNoGrowth`（`:350`–`:356`、`:368`–`:370`）。没有最小帧数门槛。
- `received` 统计所有被接受的 API 输出，包含 Status/Error 帧（`connections/pcanbasicconnection.cpp:683`）。
- 锁存不自动清除（`connections/pcanbasicconnection.cpp:463`–`:471`）。`fdf525d` 之后，锁存会让首行变成“采集运行中；存盘可疑…记录可靠性未确认”（`mainwindow.cpp:121`）。
- 测试证明门槛就是每周期多 1 帧：`traceStorageEmptyVolumeDoesNotProveGrowth`（`unit_tests/d2/tst_pcan.cpp:874`）每周期 `received` 只加 1，第 3 个周期即判可疑；`traceStorageNoGrowthAndQueryFailureLatched`（`:1978`）同理。
- 没有用例覆盖“文件存在、帧很少、写入方有缓冲”的情形。Fake Trace 只在第一次成功读取时写 21 字节（`unit_tests/d2/fake_pcan_api.h:96`–`:98`），之后不再增长，不能代表 SDK 的落盘行为。

### 触发条件（推测）

SDK 写 TRC 有用户态缓冲，并且总线帧率低到 30 秒内写不满一个缓冲块，例如熄火后总线休眠前后每秒只有几帧。如果 SDK 每条记录都直接写文件，就不会触发。SDK 的落盘粒度既没有官方资料，也没有实测。另外，如果 SDK 不把 Status/Error 帧写入 TRC，连续 30 秒只有这类帧到达也满足条件。

### 影响

只是误报，不影响数据。但 `fdf525d` 之后误报会占用首行并保持到会话结束，操作者可能据此中止或作废一段有效采集。含熄火或休眠工况的会话最容易遇到。

### 建议

先测后改：

1. 台架：每秒 1 帧发 2 分钟，再停发 1 分钟。看 `health.jsonl` 里 TRC 总字节数的变化步长和存盘锁存位。这同时给出 SDK 的落盘粒度，可以和 `PROJECT_STATUS.md:169`–`:170` 的原生 Trace 验收一起做。
2. 如果每帧都增长：不改代码，把结果记入决策记录。
3. 如果按块增长：给无增长判定加门槛，例如累计新增帧数足以写满实测块大小后才计一次无增长。门槛值用实测结果，不凭估计。确认 SDK 不记录 Status/Error 帧后，把只新增这类帧的周期排除出计数。

## 5. 已核对、没有新发现的范围

列在这里是为了后续会话不重复：

- 被动性：`PCANBasicApi` 没有 write、reset、filter 接口（`connections/pcanbasicconnection.h:23`–`:35`）；`piSendFrame` 和 `piSendFrames` 恒返回 false（`:71`–`:72`）；没有发现其他发送路径。
- 时间戳换算：`accept()` 的 64 位微秒换算和溢出处理正确（`connections/pcanbasicconnection.cpp:682`），`receiveAndBackpressure`、`receiveAcrossSecondBoundary` 的期望值手算一致。TRC 内的时间戳由 SDK 生成，连续性属于既有未验证项。
- 测试替身：测试文件里重定义的 `CanConFactory::create` 和 `connections/canconfactory.cpp:36` 起的 `PCAN_BASIC` 分支逻辑一致。
- CI 跳过项：Windows 上会条件跳过的三个用例（`windowsNativeDllLoader`、`windowsReceiveEvent`、`traceStorageLockedVolumeIsQueryFailure`）都在 `tools/ci/run_d2_windows.ps1` 的必过清单里，脚本也设置了 `BLUEV8_PCAN_DLL_SMOKE=1`。
- `events.txt`：`journalWriteFailures`（`unit_tests/d2/tst_pcan.cpp:2236`）断言启动后事件日志不可写时采集继续、不报错。运行期事件只保留最近一条采样，不写盘（`connections/pcanbasicconnection.cpp:488`–`:493`）。这是既定设计，事件日志不是采集数据。

## 6. 不重复报告的既有项

- `fdf525d` 已处理三项：最终排空读满上限、存盘可疑进入状态行、后端错误显示。它注明待硬件事实的两项（`QRCVEMPTY` 精确匹配、Trace 未确认关闭后只能退出）不变。
- 原生 Trace 生成、分卷、停止关闭、场景命名、原生文件导入五项仍是 NOT_EXECUTED（`PROJECT_STATUS.md:169`–`:170`）。其中和实车直接相关的一点：`finalizeTraceNames()` 只接受 `PCAN_USBBUS1[_N].trc`（`connections/pcanbasicconnection.cpp:816` 起）。真实 SDK 的分卷名如果不同，每次停止都会进入命名挂起，数据文件本身不会被改动。此项已记录在 `reports/Audit/2026-11-20_TRC_Storage_Fixes_ClaudeCode.md:54`。
- 本轮没有审查 `fdf525d` 的改动本身，也没有读取 CI 运行 47437324120 的结果。

## 7. 建议接手顺序

1. B：文案修改，范围小，可以直接做。
2. A：把电源设置写进实车操作卡，不需要代码。是否增加电源请求和挂起锁存，由用户决定。
3. C 和 A 的台架项：需要 PCAN 硬件和原生 SDK，和既有五项 NOT_EXECUTED 验收合并执行。
