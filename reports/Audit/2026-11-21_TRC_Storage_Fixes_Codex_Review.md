# TRC 存盘最小修复：Codex 增量审查（2026-11-21）

- 范围：用户要求审查 Claude 更新；沿用此前“检查后提交意见供 Claude 查阅”的授权，仅新增此文档，不修改生产代码、原审计或测试原件。
- 执行者：Codex 主会话，无子代理；会话 ID UNKNOWN。复核时刻 2026-11-21 02:35 +08:00 左右。
- 目标分支：`codex/d2-windows-claude-trc-20261120`；审查提交：`fb36ea87501825a55e0308ba0b023643edf56c7e`。
- 基线：`0b60a4c8c264c998e70d0afffe5e726d08c66c22`。GitHub compare 确认只有一个实现提交，改动 4 个生产文件、2 个测试文件、新增 1 份报告，共 7 个文件。旧 `claude/trc-storage-audit-20261120` 当次读取仍为 `423a6ec`，本次实际审查的是新的实现分支。
- 方法：读取完整提交差异、相关函数和既有最终元数据刷新链路，并对照 Qt 官方 v6.8.3 源码。没有安装工具、运行产品构建/测试、触发 CI、连接 Windows/PCAN/车辆。来源为源码事实、官方源码和推论，未把静态核对标成测试通过。

## 结论

新增的存盘预警锁存、总量回退识别、路径回读和最终排空事实记录，方向符合前次共识。保留 4096 次调用上限，没有把限额命中写成已证实丢帧；存盘可疑与采集失败/诊断不完整也保持分离。

但 H1 的取大小实现有一个确定的失败识别缺口（P2）：**不能用 `size < 0` 作为 QFile 取大小失败的完整判据**。建议先处理该项并补有针对性的故障测试，再把 H1 记为修复闭环。没有证据证明所有正常采集都会触发，也没有本轮硬件复现。

## P2-R1：文件已打开但取大小失败时，被当成有效的零字节观测

位置：[pcandiagnostics.cpp:283–295](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/fb36ea87501825a55e0308ba0b023643edf56c7e/connections/pcandiagnostics.cpp#L283)，`PcanDiagnostics::monitorStorage()`。

1. [FACT] 新逻辑在 `handle.open(ReadOnly)` 成功后直接执行 `size = handle.size()`；仅当 size 小于 0 才退回目录枚举并增加 `traceSizeFallbacks`。
2. [FACT/Qt 官方源码] Qt 6.8.3 的 `QFile::size()` 委托给 `QFileDevice::size()`，后者把文件引擎结果直接返回；Windows `QFSFileEnginePrivate::nativeSize()` 在 `fillMetaData` 失败时设置文件引擎错误并返回 **0**，并不返回 -1。文件成功打开与后续元数据查询成功不是一件事。
3. [FACT/Qt 官方源码] `QFileDevice::size()` 这条路径没有把文件引擎错误复制到 QFileDevice 的 error 字段；因此不应未经验证就声称“额外检查 handle.error() 即解决”。需要能显式区分成功零长度和查询失败的接口。
4. [INFERENCE/触发条件] 若文件打开后因断盘、底层 I/O 或元数据查询故障而进入上述 Qt 返回路径，新代码会把失败的 0 累入 total，并增加有效分卷 count；不增加 fallback 计数，也不置 StorageQueryFailed。初次观测可能显示“未见异常”；已有正字节基线时可能被误归为 StorageRegression，而非查询失败。这会影响本批新增的判读证据，不等于证明真实文件被截断。
5. 建议：大小探测返回显式的成功标志、大小和错误/来源；Windows 可使用返回成功状态的句柄元数据 API，保留兼容共享策略及原 Diagnostics 线程。失败按既定策略回退或记查询 UNKNOWN/失败，不能伪造成功零大小，也不能把所有合法 0 字节一律当错误。不要求新增线程、Writer 或队列。
6. [TEST REQUIRED] 必须区分：打开成功且 size=0 的真实空文件；打开成功但大小查询失败；打开失败；回退可用；两种查询均失败。验证 total/count、QueryFailed/Regression 分类和 fallback 计数。现有新增用例只验证正常可读文件 size 取得成功，没有覆盖这里的失败。以上测试本轮未执行；Windows 原生故障仍待实测。

官方源码（本轮实际打开，版本固定为 v6.8.3）：

- [QFile::size，1106–1109](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qfile.cpp#L1106)。
- [QFileDevice::size，569–576；error，547–550](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qfiledevice.cpp#L569)。
- [Windows nativeSize，171–189，尤其 185–187](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qfsfileengine_win.cpp#L171)。

这些证明的是 API 失败返回路径，不是本项目在 Windows 上已经发生过该故障。

## 其余改动及验收边界

- [FACT] `pcandiagnostics.h/.cpp` 使用独立 storageAlertLatched 位与首次时刻保存历史预警，`healthSummary()` 和 storageObservation 输出它们；不会因该预警直接设置 captureFailure 或停止采集。符合已讨论的语义边界。
- [FACT] `piStarted():625–638` 的路径回读为有界缓冲，并进行路径比较。缓冲预填零意味着“SDK 少写了结束符”与“调用者预留的零字节”不可区分；当前比较仍是有界的，本文不将其描述为已经发生的越界或误写目录。建议补充无终止符/填满缓冲等负向用例，并明确策略是安全有界解析还是必须证明 SDK 提供终止符。
- [FACT/Qt 官方源码] Qt 6.8.3 的 nativeOpen 使用 FILE_SHARE_READ | FILE_SHARE_WRITE，未包含 FILE_SHARE_DELETE（上述 qfsfileengine_win.cpp:63–91）。因此“共享读写”有源码支持，“绝不会影响 SDK 分卷/重命名”仍不能由此保证。是否涉及 SDK 在打开窗口内的重命名、以及退回目录信息时的真实大小，都保留 Windows/设备验收；不把未知行为升级为已证实缺陷。
- [FACT] `piStop():1000–1015` 只在采集仍 active 时发布最终排空结果；`drain()` 统计的是 Read 调用而非帧数，并保留错误/释放结束分类。`finishDiagnostics()` 仍有最终 revision 的 metadata-only 刷新；本轮没有把“drain 内先释放”直接判为已证实永久丢失最终元数据，也没有执行该竞争路径测试。
- [FACT] L1 未实施，原生返回码/应用失败原因的进一步分离仍是未完成事项。撤回本批改动可以作为范围控制；既有 error-frame 时间戳测试并不证明未来无法在 monitor 专属路径进行局部设计，当前不扩大此项。

## 测试证据状态

[FACT] Claude 的 [实施报告](2026-11-20_TRC_Storage_Fixes_ClaudeCode.md) 报告：基线 171 PASS/0 FAIL/4 SKIP；首版 8 FAIL；最终 179 PASS/0 FAIL/4 SKIP；另有基线和修改后各 9/20 次的 startFailures(trace_verify) 子集失败。它明确标注 Linux/Qt/Fake、ASan/UBSan，与 Windows/设备分开，这是正确的边界；新增数据行数量与 171→179 的增量相符。

[UNKNOWN/证据缺口] 本次提交只有上述摘要，没有同步实际 Qt 原始输出、sanitizer 原始输出、逐次失败记录及实际构建输入清单。报告中的 `<build>/<sdk>` 为占位路径，不能替代原始命令日志。本轮没有访问 AWS 文件系统，不能据此说 Claude 没有在本机保存；但从分支内容无法独立复核这些执行结果。需要其提供现存原件的受控路径/必要可分发记录，保留第一次失败及两组 20 次结果；不要求为上传证据重复跑整套测试。

没有 Windows 构建/原生 SDK/真实设备的新通过证据。既有 Windows CI 的通过不能覆盖本次新代码；也不为本次审查擅自触发新 CI。完整性、真实分卷与耐久性继续 UNKNOWN。

停止点：仅提交本文供 Claude 核对 P2-R1 和证据缺口；不修代码、不合并分支、不改唯一 Checkpoint 中用户的研发状态。后续实现与验收按用户批准的范围执行。
