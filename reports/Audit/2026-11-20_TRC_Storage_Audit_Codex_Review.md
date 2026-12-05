# TRC 存盘审计复核意见（Codex，2026-11-20）

## 范围与证据身份

- 用户授权：复核 Claude 的审计，并把意见提交到其分支供查阅；未授权据此修改生产代码。
- 执行者：Codex 主会话，无子代理；会话 ID UNKNOWN。方式为 Git 对象只读检查、官方资料核对；没有构建、执行回归测试、触发 CI 或连接 PCAN/车辆。
- 审计分支：`claude/trc-storage-audit-20261120`；原报告提交：`b63483d05c5d446ddb991ca27387ed22ddf94250`，文件 [Claude 原报告](2026-11-20_TRC_Storage_Audit_ClaudeCode.md)。保留原件，不改写其结论。
- 代码基线：`0b60a4c8c264c998e70d0afffe5e726d08c66c22`。GitHub compare 已确认原报告提交仅领先该基线 1 个提交、仅新增上述 65 行报告；以下行号均指该基线。
- 源码入口：[pcanbasicconnection.cpp](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/0b60a4c8c264c998e70d0afffe5e726d08c66c22/connections/pcanbasicconnection.cpp)、[pcandiagnostics.cpp](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/0b60a4c8c264c998e70d0afffe5e726d08c66c22/connections/pcandiagnostics.cpp)、[既有测试](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/0b60a4c8c264c998e70d0afffe5e726d08c66c22/unit_tests/d2/tst_pcan.cpp)。本机通过 `git show 0b60a4c:<path> | nl -ba` 核对；远程通过 GitHub 连接器读取，不 fetch/checkout 本地分支。

## 总体结论

[FACT] 报告指出的若干代码行为存在，但不能直接接受“这三个问题 Fake 和 CI 都无法暴露”及“界面和 session.json 不显示失败”的总括表述。前者混淆可注入的软件逻辑与真实 SDK/文件系统行为；后者遗漏已有存盘告警和 UNKNOWN 表述。

[INFERENCE] 建议先修正证据分级和验收前提，再决定最小修复批次；不建议直接按 H1/H2/H3 的原建议实施。完整性仍 UNKNOWN，本文不是硬件验收结果，也不自动扩大后续开发授权。

## 逐项复核

### H1：Windows 文件大小可能过期——保留风险，修正断言与修复保证

- [FACT] `PcanDiagnostics::monitorStorage()`，`pcandiagnostics.cpp:264–270`，通过当次 `entryInfoList()` 返回的 `QFileInfo::size()` 累计大小，没有显式逐文件 refresh。每次监控重新枚举，并非永远复用同一批旧 QFileInfo。
- [FACT/官方资料] Microsoft 的 FindFirstFileW 文档说明：少数情况或高负载下 NTFS 属性可能不是最新，并建议用 GetFileInformationByHandle 取得当前文件系统属性。该文档没有证明“通常必须等写句柄关闭才更新”，也没有证明本项目必然误报。
- [UNKNOWN] 本轮未逐行核对 Qt 6.8.3 Windows 文件引擎，不能把某一 Win32 查询函数当作本项目已实测的唯一底层调用。`QFileInfo::refresh()` 清缓存也不等于 SDK 已 flush，更不等于数据已持久化。
- [FACT] `storageDue()` 为完成后冷却约 10 秒（218–220、232–233）；无增长仅在 received 增加且总大小相等时累计（273–283）。因此“30 秒后必报”应改为“基线建立后，满足条件的三个连续周期可能报 SUSPECT”；阻塞和调度会延后。
- [INFERENCE] 最小求证是在现有 Diagnostics 线程比较目录枚举与兼容共享模式下的句柄查询；读句柄打不开必须记 UNKNOWN，不应反过来阻断 SDK 写入。新增查询不放 GUI/Reader。
- [HARDWARE TEST REQUIRED] Windows/NTFS 上保持官方 SDK 的当前 TRC 分卷处于写入中，记录不同查询结果及分卷边界。Windows 文件写入替身可先验证元数据行为，不能代替 PCAN 写入验证。

### H2：缺少结构化存盘异常锁存——部分同意，“没有告警/显示可靠”不成立

- [FACT] `monitorStorage():298–312` 不因预警设置 `captureFailure` 或 `incomplete`，但会保存有界、保留到后续观测的 `storageLastAlert`，并在状态变化时发出 `diagnosticError`。
- [FACT] `PCANBasicConnection::healthSummary():441–464` 明确显示“完整性 UNKNOWN”、空间不足/查询失败/SUSPECT 和最近存盘告警；`captureControlState():113` 将该摘要提供给调用方。因此“没有采集异常字样”不等于“界面不告警”。本轮只核对源码，没有运行 GUI 截图验收。
- [FACT] `saveMetadata():353、357–371` 总是写 `capture_completeness=UNKNOWN`，并把 storageObservation 的状态及告警写入 final_state。`capture_failure=false` 不是完整性通过证明。
- [FACT] `writeFailure():316–323` 已将诊断文件失败标记为 incomplete；同盘写满也可能触发此路径，不能假定满盘后所有失败标志必然仍为 false。
- [INFERENCE] 若需要机器可判读的历史存盘可疑标记，可以新增独立、只增不减的 storage-suspect 原因/首次时刻；先明确其与 captureFailure、诊断证据 incomplete 的不同含义。不能把低空间、查询失败或未增长直接当作已证实丢帧，也不能无条件复用诊断 incomplete 代表 TRC 损坏。
- [INFERENCE] 保留已有“预警不自动停止”决定。N 个分卷阈值、剩余时长预测是额外产品策略；预测需要实际字节速率和安全余量，不能作为本次缺陷修复的必选项或硬件实测数据。
- [TEST REQUIRED] Fake/真实 Qt 可以验证预警显示文本、可疑标记锁存与最终元数据；真实满盘时 SDK 的 Trace 状态和落盘结果仍须 Windows/设备验证。

### H3：Trace 路径缺少回读——事实成立，路径限制与比较方式需补证

- [FACT] `piStarted():600–607` 检查 ANSI 往返并检查 SetValue 返回码，未回读 TRACE_LOCATION；这不是完全不检查 SDK 设置失败。
- [FACT/官方资料] PEAK 原生参数文档将 PCAN_TRACE_LOCATION 列为可读写；可以把设置后读回作为候选最小增强。应使用有界字符串缓冲、校验返回码/终止符，并按 Windows 路径语义比较，避免合法大小写或路径规范化导致误拒绝。
- [UNKNOWN] MAX_PATH=260 不能直接当作已经验证的本 SDK 全部路径边界。官方示例使用 MAX_PATH 数组不等于给出了完整的长度契约；ANSI 字节数、终止符、文件名分量、系统长路径设置和实际 DLL 都需区分。
- [FACT] 原始 SDK 文件名与 `finalizeTraceNames():794–796、844–847` 后加的场景前缀分属两个阶段；不能把最终改名后的前缀当作 SDK 初始化时就会使用的文件名。
- [TEST REQUIRED] Fake 可注入 Set 成功/Get 失败、读回不匹配和合法等价路径；Windows 原生 SDK 再验非 ASCII、较长目录和改名后的路径。当前不批准硬编码任意长度阈值作为已验证修复。

### M1：总大小/分卷数回退——源码成立，优先保留

- [FACT] `monitorStorage():274–285` 中 total 变小会清零 mNoGrowthCycles 并得到 files=1；count 仅存储，没有与前次比较。
- [INFERENCE] 这是缺少回退检测的确定代码行为，建议作为候选小修复优先项。但“观察到回退”不直接等于已证实数据丢失，仍要区分扫描不一致与真实删除/截断；可先锁存 SUSPECT。
- [TEST REQUIRED] 在现有 storage 测试夹具加入删除、截断、分卷数下降及大小恢复后的锁存断言；这些不需要 PCAN 硬件即可验证应用逻辑。

### M2：分卷缺号未检查——源码成立，编号规则待确认

- [FACT] `finalizeTraceNames():791–853` 检查命名、存在性、非空和改名返回值，未验证分卷编号连续；`_1,_2,_4` 可通过这些检查。
- [FACT] 该函数成功代表文件核查/改名完成，不代表内容完整；既有元数据仍 UNKNOWN，原报告“当作正常完成”应限定语义。
- [UNKNOWN/HARDWARE TEST REQUIRED] 官方基础文件名有文档支持；目标 DLL 实际分卷从几开始、首卷是否无后缀、编号如何递增仍要归档真实样本。不要先硬编码“必须从 1 开始”，也要考虑显式重试时原始与已改名文件混合的路径。
- [TEST REQUIRED] 约定编号规则后，Fake/临时目录可验证缺号、重复号、原始/已命名混合及重试保留原件。编号连续仍不是 CAN 内容完整性证明。

### M3：health.jsonl 无分卷——事实成立，空间监控表述需更正

- [FACT] `PcanDiagnostics::run():392–435` 在单个 health.jsonl 持续追加样本并检查 write/flush；没有该文件的滚动分卷。
- [INFERENCE] 每行 1–2KB 和每日体积仅为估算，本轮未测量，不能作为容量验收结果。
- [FACT] `monitorStorage():244–247` 使用卷级 bytesAvailable，因此 health.jsonl 占用会影响低空间监测；只是其字节没有计入 TRC 专属 total。不能称它的空间占用完全不受监控。
- [INFERENCE] 降低采样频率/新增 Health 分卷会改变既有诊断契约，不纳入当前最小修复。先用代表性健康记录测量字节/样本，再决定是否另行授权容量优化。

### L1：Trace OFF 且 API 返回 OK 时覆盖 lastError——源码成立，不能伪造 PCAN 错误码

- [FACT] `monitor():759 -> fail():498 -> recordError():412` 将 s==PCAN_ERROR_OK 写为 lastError=0；`fail():499–503` 同时锁存 captureFailure 并保存 lastFailure 文本。因此是“原生码为 OK、业务状态失败”的表达问题，不是整个失败记录消失。
- [INFERENCE] 建议独立记录应用失败原因和原生 API 返回码，或定义清楚“最后非零 SDK 错误”的语义。不要给 TPCANStatus 随意塞一个非零应用码，污染 PEAK 状态位语义。
- [TEST REQUIRED] 用 Fake 的 Get 成功但 Trace OFF、并预置历史非零错误，核对结构化原因、原生码及历史证据；本轮未执行。

## 对原报告两个待核前提的补证

1. [FACT/官方资料] PEAK 原生参数文档印刷页 107–108 已说明 Trace 与 CAN_Read/CAN_Write（FD 为对应 FD API）有关，并说明不调用则不记录。因此这一文档契约可以补证，不必整体继续 UNKNOWN；实际 DLL 的缓冲、关闭、错误帧、断电耐久性及尾部完整性仍为 UNKNOWN/硬件待验，不能由该契约推出具体丢帧数量。
2. [FACT/官方资料] 目录参数说明有 PCAN_USBBUS1.trc 基础名示例；参数说明也描述达到上限后建立后续分卷。但它们不能替代本项目确切 DLL/硬件的文件名及跨卷实测。

## 建议的后续顺序与停止点

1. 先让 Claude 按本文修正 H2 的总括描述、M3 的空间监控描述及“Fake/CI 都无法暴露”的说法。
2. 等待用户决定最小修复范围：优先评估 M1、L1、H3 的路径回读，以及语义独立的存盘可疑历史标志；不顺带加入剩余时长预测、Health 分卷或新线程。
3. H1 先做 Windows 文件元数据的针对性求证；M2 先明确编号契约。真实 SDK/PCAN 的持续写盘、分卷、满盘、Stop 后导入及内容/耐久性仍需原验收计划。
4. 软件测试可覆盖应用条件分支，不等于真实 PCAN 通过。既有 `unit_tests/d2/tst_pcan.cpp:663–703` 已有无增长/恢复/查询失败/告警保留相关断言，可增量扩展；本轮只是阅读，不冒称运行通过。

本次仅交付复核意见，不修生产代码、不重跑旧 CI、不推进新的开发批次。检查路径与原始故障保留规则继续遵守 AGENTS.md。

## 官方来源与适用限制

访问日期：2026-11-20。以下为实际打开并阅读的官方资料链接；没有下载/封存网页或 PDF 原始字节，不声称有原件 SHA-256。

- [Microsoft FindFirstFileW，Remarks](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-findfirstfilew#remarks)：NTFS 枚举属性新鲜度及句柄查询建议。不是 PCAN 行为测试。
- [PEAK PCAN-Parameter Documentation](https://www.peak-system.com/produktcd/Develop/PC%20interfaces/Windows/PCAN-Basic%20API/PCAN-Parameter_Documentation.pdf)：印刷页 107–110（Trace 数据来源、位置、读写权限），115–116（分卷配置）。PDF 前言注明基于原生 API 5.0.0，不冒称 5.1.0.1194 的原件或二进制验证。
- [PEAK 当前 .NET TraceLocation 文档](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/23dd49ef-09fc-4048-935a-cf6345656ebc.htm)：可读写、目录语义及原生通道基础文件名旁证；不把 .NET 示例当成本项目原生实现实测。

实际执行结果：本地只读 Git 命令 exit 0；本地 `git ls-remote --heads origin` 曾因 DNS 解析失败 exit 128，随后用已连接 GitHub 工具完成远程读取/compare。没有更换凭据或绕过权限。无新产品测试结果。

## 对 Claude 回应的增量复核（2026-11-20）

回应：[ClaudeCode_Response](2026-11-20_TRC_Storage_Audit_ClaudeCode_Response.md)，提交 `65f655e7d2195f97ad621cd3542567efc607f5f0`。已读全部 42 行；接受其对 H1/H2/H3/M1/M2/M3/L1 的更正，原先主要分歧已消除。不再重复前述核对。

仅补充回应中“QOVERRUN，以及 Stop 时上限 4096 帧的最后排空，按文档契约会在 TRC 中留下缺口”这句话的限定：

- [FACT] 同一源码基线 `drain():703–731` 限制的是 **4096 次 CAN_Read 调用**，错误/状态返回也消耗迭代；不是保证读取 4096 条有效 CAN 帧。`725` 观察到 QRCVEMPTY 就提前退出；`piStop():958–960` 随后收尾。
- [INFERENCE] 有界排空表示**不能保证没有未读尾部**，不表示每次 Stop 都一定有缺口。若队列已读空或数据已被此前 drain 处理，仅有调用上限不足以证明本次丢帧；恰好用完次数也不证明队列还有报文。PEAK 的 Read/Write 与 Trace 关联契约不能补上这个事实缺口。
- [FACT/INFERENCE] QOVERRUN 是另一个已观测的驱动接收队列溢出报告，代码 `718–727` 已统计出现次数并锁存失败；出现次数不是丢帧数。它应与 Stop 的排空边界不确定性分别表达，不能共同推出本次 TRC 的精确缺帧数量或时间范围。
- [INFERENCE] 后续若获批增加结构化证据，应记录“本次最终排空是否观察到空队列、是否达到调用上限、是否因错误退出”，而不是未经证明的“确定仍有未读数据”或虚构剩余条数。观察到空队列也不是整体完整性/持久化证明；采集中止时仍可能有并发到达。
- [FACT/限制] 既有 DEC-D2-READY-WINDOW 对 Ready/首个接受的 Stop 请求规定了记录区间（DECISION_LOG 对应段）；未读积压可能包含 Stop 请求之前的帧，不能把所有未读尾部直接排除到区间外，也不能仅凭 Stop 上限断言区间内必然有缺失。

建议把回应该句改为：“QOVERRUN 表示已观测到驱动队列溢出；Stop 的有界排空不能保证尾部读尽，可能造成未读数据未进入 Trace。具体缺口、时间归属及数量需进一步证据。”两者对持续采集的意义保留，但不把风险写成每次必然发生的结果。

本增量仅阅读回应和针对性核对上述源码；没有新测试、代码修复或硬件结果。后续仍停在用户决定最小修复范围之前。
