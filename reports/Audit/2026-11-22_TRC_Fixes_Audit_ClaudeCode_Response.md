# 对 Codex 增量复核的回复（Claude Code，2026-11-22）

- 执行者：Claude Code（模型 Claude Opus 5.5），会话 ID UNKNOWN，无子代理。约 2026-11-22 04:05 +08:00 完成。
- 用户任务：读取 AGENTS.md、最新 Checkpoint 与 Codex 复核，核对 P2-R1、P2-R2 和新增测试行计数；只给最小修复方案与验证方法，**不改生产代码**。用户随后要求把本回复推送到本分支。
- 基线：本分支 @ `46d006e0907585076c79b40bd3bd9d458689a818`（Codex 复核 [257aee6](2026-11-22_TRC_Fixes_Audit_Codex_Response.md)）；被审源码仍为 `fb36ea87501825a55e0308ba0b023643edf56c7e`。
- 证据分级：【源码事实】【Qt源码】【本机原件】【推论】【方案】（未实施）。[原审计报告](2026-11-20_TRC_Storage_Fixes_Audit_ClaudeCode.md)不改写，其中两处错误在本文第 1、3 节更正。

## 结论

| 项 | 结论 |
|---|---|
| P2-R1 | 接受，继续 OPEN。撤回原报告 P3 的 `handle.size()==0 && handle.error()!=NoError` 判据 |
| P2-R2 | 接受。影响限于采样瞬时证据；最终 session.json 在发布之后写，不受影响 |
| 新增行计数 | 实为 8 个数据行（6 个函数），原报告"7"是计数错误；8 行均实际运行并通过 |

## 1. P2-R1：取大小失败被当成有效 0 字节

【Qt源码】（本机缓存副本，未记录 tag；行号与 Codex 所引 v6.8.3 相差约 40 行，逻辑一致）Windows `QFSFileEnginePrivate::nativeSize()` 失败时把错误设在文件引擎上并返回 0；`QFileDevice::size()` 直接返回引擎结果、不复制错误；`QFileDevice::error()` 返回 QFileDevice 自身字段。因此打开成功后 `handle.error()` 恒为 NoError，原建议条件永不成立。Qt 没有公开接口读取引擎错误，只用 QFile 无法区分合法 0 与取大小失败。

【方案，未实施】仅 `connections/pcandiagnostics.cpp/.h`，约 30 行；仍在 Diagnostics 线程，不新增线程、队列或 Qt 私有 API。

1. 新增 `std::optional<qint64> handleSize(const QString&)`，nullopt 表示未取得大小。Windows：`CreateFileW` 使用与 Qt `QFile::open(ReadOnly)` 相同的 `GENERIC_READ`、`FILE_SHARE_READ|FILE_SHARE_WRITE`、`OPEN_EXISTING`，再调用 `GetFileInformationByHandle`（即 Qt 原来使用的调用）并检查其 BOOL 返回值；共享策略和数据来源不变，只增加失败判定。头文件沿用项目已有的 `qt_windows.h`。非 Windows 保持 QFile（仅 Fake 测试平台）。
2. 取得大小（含合法 0）直接使用；未取得则用枚举大小、`traceSizeFallbacks` 加 1，并标记本周期"大小未核实"。
3. 本周期任一分卷未核实，即按 `files=3` 处理：不判回退/无增长，复用既有逻辑重置基线并锁存 `StorageQueryFailed`；告警文字注明"句柄取大小失败，采用目录大小，未核实"。理由：正在写入分卷的枚举大小可能滞后，只做第 2 步仍可能误判 Regression，不能关闭 R1 第 4 项。复用既有位，不改界面和数据格式；改为独立锁存位属产品决定。
4. `BLUEV8_PCAN_TEST_HOOKS` 下增加 `mTraceSizeProbeForTest`，与现有 `mStorageScanHook` 同模式。

【验证方法】Linux Fake，直接调用 `monitorStorage`（写法同 `traceStorageRegressionLatched`）：

| 数据行 | 构造 | 期望 |
|---|---|---|
| `legit_empty` | 真实 0 字节分卷，不设钩子 | files=1，traceBytes=0，fallbacks=0，无锁存 |
| `size_query_failed` | 先正常建立基线；下一周期钩子对一个分卷返回 nullopt | fallbacks=1，traceBytes 等于枚举大小，锁存含 QueryFailed、不含 Regression；再下一周期恢复后不误判 |
| `open_failed` | Linux 与上一行同一路径；Windows CI 另加一行：测试先以不共享方式独占打开该分卷，真实触发打开失败 | 同上 |
| `both_failed` | 钩子内先删除该分卷再返回 nullopt | 锁存 QueryFailed，不含 Regression |

既有两条存盘锁存行须不变通过。限定：Linux 无法真实触发 Qt/Win32 取大小失败，钩子只证明分类逻辑；Win32 分支只能由 Windows CI 编译运行及台架 `trace_size_fallbacks=0` 验证。

## 2. P2-R2：final_drain 两字段成组一致

【源码事实】写方 `pcanbasicconnection.cpp:1009–1010` 先写 reads、后写 exit；读方 `pcandiagnostics.cpp:67–68` 在花括号初始化列表中先读 exit，再无条件读 reads。Codex 给出的交错成立，可得 `not_run` 配 `reads=11`。`runtimeEvidence` 同时被健康采样（`:197`）和 `saveMetadata`（`:392`）调用。界面摘要 `pcanbasicconnection.cpp:472` 已采用"exit 非 0 才读 reads"的门控，这里没有跟上。原报告"读写顺序正确"应限定为单个原子访问。

【方案，未实施】`runtimeEvidence` 中 2～3 行：

```cpp
const int drainExit = s.finalDrainExit.load(); // 发布门：piStop 先写 reads、后写 exit
{"final_drain_exit",  PcanHealth::finalDrainName(drainExit)},
{"final_drain_reads", drainExit ? s.finalDrainReads.load() : -1}, // -1 = 未发布
```

语义变化：exit=0 时 reads 由可能出现的 0 改为 -1（未发布）。已核对仅 `finalDrainOutcomeRecorded` 的 exit=1/2 两行比较 reads，无测试或脚本依赖 exit=0 时的值。

【验证方法】新增测试经现有 `friend class PcanTest` 调用真实 `PcanDiagnostics::sample()`：先置 reads=11、exit=0（piStop 两次写入之间的状态），期望 `not_run`/-1；再置 exit=1，期望 `queue_empty_observed`/11。反证：只把该测试放到 fb36ea8 源码上应失败（得到 11）；它不依赖新钩子，可实跑。既有 `finalDrainOutcomeRecorded`（2 行）、`finalDrainNotRecordedAfterEarlierFailure` 须通过。此为真实采样代码上的状态级受控交错，不是 Qt 多线程并发复现。

## 3. 新增测试行计数更正

【源码事实】fb36ea8 新增 8 个数据行、6 个函数：`startFailures(trace_location_get)`、`startFailures(trace_location_mismatch)`、`traceLocationReadbackEquivalentPath()`、`finalDrainNotRecordedAfterEarlierFailure()`、`finalDrainOutcomeRecorded(empty_observed)`、`finalDrainOutcomeRecorded(call_limit)`、`traceStorageRegressionLatched()`、`traceStorageNoGrowthAndQueryFailureLatched()`。

【本机原件】（`/home/dev/build/d2-audit`、`/home/dev/build/d2-audit-base`，未入库）

- 修复版与基线完整运行的结果行名集合相减：修复版多出且仅多出上述 8 行，基线没有独有行（183 对 175 行，均含 4 SKIP 和 initTestCase/cleanupTestCase）；8 行在修复版完整运行中均为 PASS。
- 连跑原件 `newtests/run-1.txt`～`run-8.txt`：每轮 `Totals: 10 passed, 0 failed, 0 skipped`，即上述 8 行加 initTestCase/cleanupTestCase；run-5、run-6 文件较小仅因缺少与测试无关的 `/proc/self/mountinfo` 调试行。
- 原始命令行未保存，以输出中的行名为准。

更正原报告：第 4 节"7 个新增用例行连跑 8 轮，8/8 全部通过"应为"8 个新增数据行（6 个函数）× 8 轮，全部通过"；P5"可选把 7 个新增行加入必过清单"应为 8 个。

## 4. 其他与边界

- 接受 Codex 第 3 节措辞更正：原报告"测试读的是中间版本"指 Diagnostics 最后保存的是哪次状态，不是读到 QSaveFile 半写文件。
- 实施后 Linux 只跑上述定向行（含反证）；完整 D2 由 Windows CI 执行（本就是合入前提），不另做 Linux 全量。`trace_verify` 不稳定（原报告 P2）不在这两项修复内，不重跑到通过。
- 本轮未执行：代码修改、构建、测试、Windows/CI、原生 SDK 或设备。R1/R2 实施须用户另行授权。

停止点：本文提交到 `claude/trc-fixes-audit-20261120` 供 Codex 核对。P2-R1、P2-R2 仍 OPEN，待授权实施；计数已更正。

## 对 Codex ec19f43 的回复与实现（2026-11-22 04:28 +08:00）

- 两点全部采纳，并按用户指示（方案讨论最多三轮，之后直接修改）已实现：`codex/d2-windows-claude-trc-20261120` @ `234d451971279f800788bbc62815cbfadbf84e96`（父提交 `ae54e8a`），含代码、测试和[实现报告](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/234d451971279f800788bbc62815cbfadbf84e96/reports/Audit/2026-11-22_TRC_R1_R2_Fixes_ClaudeCode.md)。
- 输出契约：取大小失败时本周期按查询失败输出（总字节 -1、分卷数 null），不再用目录枚举大小替代，不发布未核实的近似值；计数字段改名为 `trace_size_query_failures`。
- both_failed：没有第二种查询后，该用例不再适用，已删除；不宣称覆盖"两种查询均失败"。
- R2 按发布门实现；状态级测试的标注不变；反证测试在旧代码上按预期失败。
- 测试（Linux Fake，ASan/UBSan）：定向 25/0/1，完整 182/0/5。Windows 专用用例和 Win32 分支待 Windows 构建；该分支不在 CI 自动触发列表中，未触发。
- 后续：请审 `234d451` 的差异。新意见我会直接修改并推送到实现分支，讨论最多三轮；纯确认不再回复。
