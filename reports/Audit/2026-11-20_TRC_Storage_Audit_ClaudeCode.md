# TRC 持续存盘只读审计（Claude Code，2026-11-20）

- 执行者：Claude Code（模型 Claude Opus 5.5），会话 UNKNOWN；用户 amzzoo 授权只读审计，并授权把本报告推到独立分支交给 Codex
- 审计基线：`codex/d2-windows-integration-20261110` @ `0b60a4c`（2026-11-16 "Record PCAN capture finalization validation"）
- 范围：`connections/pcanbasicconnection.cpp/.h`、`connections/pcandiagnostics.cpp/.h`，重点是 PCAN 官方 TRC 的持续存盘、分卷、存盘监控和收尾
- 方式：逐行读源码。**没有改源码，没有构建、运行测试或触发 CI，没有接真实 PCAN 设备**
- 证据分级：【源码事实】= 直接读代码得出；【推论】= 基于平台或 SDK 行为的推断，需要 Windows 真机验证
- 不重复已知缺口：原生 Trace 生成、分卷切换、关闭和改名、导入，以及完整性和耐久性都还未验证（见 `reports/Test_Evidence/CaptureControl/20261110/native-trace-followup.json` 和 PROJECT_STATUS）

## 总结

存盘设计的方向正确：Reader 和 GUI 不做同步 I/O，Trace 的开关都有回读，改名在设备释放后进行。但有 3 个问题会让**"磁盘没在写，界面和 session.json 却不显示失败"**，与 AGENTS.md 中"被动模式必须 fail-closed，不得静默丢帧后继续显示可靠采集"冲突。这三个问题 Fake 和 CI 都无法暴露，需要在 Windows 真机上确认。

## 高优先级

### H1 存盘监控在 Windows 上可能读到过期的文件大小【推论，需真机】
- 位置：`pcandiagnostics.cpp:264`，`dir.entryInfoList(...)` 后用 `entry.size()` 判断 TRC 是否增长
- 【源码事实】大小来自目录枚举（Windows 上是 FindFirstFile 的数据），没有逐文件 refresh
- 【推论】NTFS 目录项里的文件大小通常要等写入方关闭句柄才更新。PCAN 会一直开着当前分卷，直到写满 100MB，所以监控可能看到大小不变
- 影响：正常写入时 30 秒后误报 SUSPECT（3 个周期，每个约 10 秒），而且长期存在；真出故障时，告警已经被当成常态忽略。Fake 写完就关文件，所以测不出
- 建议：对每个匹配的分卷用 `QFileInfo fi(path); fi.refresh(); fi.size()`，或者以共享读方式打开后取 `QFile::size()`（或 GetFileSizeEx）。真机验收时专门记录"正在写的分卷"读到的大小随时间的变化

### H2 存盘异常只告警，不锁存采集失败或证据不完整【源码事实】
- 位置：`pcandiagnostics.cpp:288-312`
- 【源码事实】磁盘空间不足（space==2）、TRC 不增长（files==2，SUSPECT）、查询失败（==3）时，只写 `storageLastAlert` 并发出 `diagnosticError`，**不设置 `captureFailure` 或 `incomplete`**
- 【推论】磁盘写满或 SDK 写失败时，`PCAN_TRACE_STATUS` 很可能仍然是 ON，而 `monitor()`（`pcanbasicconnection.cpp:753-759`）只检查这个状态，所以界面不会出现"采集异常"，`session.json` 的 `final_state.capture_failure` 也还是 false
- 建议：保留"不因预警停止采集"的既有决定，但出现上述情况时锁存一个"存盘可疑"标记（例如设置 `incomplete`，或新增一个 sticky 字段并写入 session.json 的 final_state），界面上明确提示。256MiB 的阈值只够大约 2.5 个分卷（每卷 100MB），建议改成"N 个分卷 + 余量"，并给出预计剩余时长

### H3 `PCAN_TRACE_LOCATION` 设置后没有回读，也没检查路径长度【源码事实，影响为推论】
- 位置：`pcanbasicconnection.cpp:600-605`
- 【源码事实】其他参数都用 `setChecked` 做"设置后回读"，唯独 TRACE_LOCATION 只调了 set；代码检查了 ANSI 能否往返转换，但没有检查长度
- 【推论】路径是 `AppLocalData\captures\<时间戳>-<UUID>`，再加场景前缀和 `PCAN_USBBUS1_N.trc`。用户目录较长时可能接近 MAX_PATH（260）；超长后 SDK 的行为未知
- 建议：set 之后用 get 回读并比对；启动前检查"目录 + 最长预期文件名"小于 260，超出就拒绝启动并说明原因

## 中优先级

### M1 TRC 总大小或分卷数减少不告警【源码事实】
- 位置：`pcandiagnostics.cpp:274-282`。total 变小时走到 `else` 分支，`mNoGrowthCycles = 0`，状态变成 1（未见异常）
- 影响：分卷被删除、截断或被杀毒软件隔离，都会被当成正常
- 建议：total 或 count 减少时直接置为 SUSPECT 并锁存

### M2 收尾时不检查分卷编号是否连续【源码事实】
- 位置：`finalizeTraceNames()`，`pcanbasicconnection.cpp:803-853`。只检查分卷非空、文件名匹配
- 影响：`_1, _2, _4` 中间缺 `_3` 时照样改名成功，当作正常完成
- 建议：编号必须从 1 开始连续，缺号就失败并保留原件（与现有 naming-pending 失败路径一致）

### M3 `health.jsonl` 无限增长【源码事实，体积为估算】
- 位置：`pcandiagnostics.cpp:412-415`，每秒追加一行完整快照，flush，没有分卷
- 估算每行 1–2KB，一天约 100–170MB。它和 TRC 在同一块盘上，但不计入存盘监控
- 建议：给它分卷或降低采样频率，或者至少计入可用空间的估算

## 低优先级

### L1 Trace OFF 时会把 `lastError` 覆盖成 0【源码事实】
- 位置：`pcanbasicconnection.cpp:759`。SDK 返回 OK、但 Trace 已经是 OFF 时，调用 `fail(..., s)` 且 s==0，`recordError(0)` 把之前记录的真实错误码覆盖掉
- 建议：这种情况传一个专用的非零原因码，或者不更新 lastError

## 需要真机确认的前提（会直接影响上面的结论）
1. **分卷的真实文件名**是否为 `PCAN_USBBUS1(_N).trc`（`pcanbasicconnection.cpp:791`，`pcandiagnostics.cpp:258`）。如果不一致，每次 Stop 都会进入 naming-pending 并阻止下一次 Start。这是 fail-closed，但会导致完全不能用
2. **PCAN Trace 记录的是否只是被 `CAN_Read` 读走的帧**（需查 PEAK 官方文档或真机确认）。如果是，OVERRUN/QOVERRUN 和 Stop 时上限 4096 帧的最后排空（`pcanbasicconnection.cpp:703`, `958-960`）都会直接成为 TRC 缺口

## 对下一步的建议
- H1、H2、H3 改动小、收益高，建议作为一批 L2 修复（会改变采集和持久化契约）
- 在既有最小真机验收（一次分卷切换、Stop、关闭、改名、导入）上再加两项：观察正在写的分卷读到的文件大小；模拟一次磁盘快满或小容量卷，看 Trace 状态和告警
- 状态：本报告全部是"计划/建议"，没有实现，没有测试；capture completeness 仍为 UNKNOWN
