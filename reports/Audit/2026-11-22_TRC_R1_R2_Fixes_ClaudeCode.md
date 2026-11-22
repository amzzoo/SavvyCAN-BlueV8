# TRC 存盘 R1/R2 最小修复（Claude Code，2026-11-22）

- 执行者：Claude Code（模型 Claude Opus 5.5），会话 ID UNKNOWN，无子代理。级别 L2（采集/持久化证据契约）。
- 授权：用户 2026-11-22 明确要求"方案讨论最多三轮，之后直接修改代码并 push，由 Codex 继续审计"。本批只做 P2-R1、P2-R2。不含 `trace_verify` 测试稳定化（原审计 P2）、标题行存盘提示（P4）和 Windows CI 必过清单（P5）。
- 基线：`codex/d2-windows-claude-trc-20261120` @ `ae54e8a099b701961a31a37f7a1ce99611776cf6`（源码同 `fb36ea8`）。方案讨论在 `claude/trc-fixes-audit-20261120`：Codex `257aee6` → Claude `009a611` → Codex `ec19f43`。
- 本机共享锁：编辑前用 `tools/bluev8_backup.py guard-acquire` 取得，收尾释放。分支上的 PROJECT_STATUS 快照未改：唯一 Checkpoint 由 Codex 在主工作区维护，避免同文件交叉写入。

## 1. 改动

### R1：取大小失败不再被当成有效 0 字节（`connections/pcandiagnostics.cpp/.h`）

- 新增 `probeVolumeSize()`。Windows 下用与 Qt `QFile::open(ReadOnly)` 相同的 `GENERIC_READ`、`FILE_SHARE_READ|FILE_SHARE_WRITE`、`OPEN_EXISTING` 打开，调用 `GetFileInformationByHandle`（即 Qt 原用调用）并检查 BOOL 返回值。打开成功后，无论查询成败都关闭句柄。失败文本包含阶段和 `GetLastError`，如 `open error 32` 或 `size error N`。非 Windows 仍用 QFile，仅 Fake 测试平台使用。
- 采纳 Codex `ec19f43` 两点：
  - 取大小失败时，本周期按查询失败处理：`files=3`、总字节 `-1`、分卷数输出 `null`，沿用 DEC-D2-CLOSE-STORAGE 的失败输出契约。不再用目录枚举大小替代，因此不会发布未核实的近似值。
  - 由于不再有第二种查询，原方案里的"两种查询均失败"用例不再适用，已删除。目录本身不可查询的情况仍由既有 `traceStorageNoGrowthAndQueryFailureLatched` 覆盖。
- 既有 `files==3` 逻辑负责重置基线并锁存 `StorageQueryFailed`，不判回退或无增长。告警文字为 `Trace volume size query failed (<分卷名>: <阶段> error <码>)`；目录查询失败仍是原文字。
- 计数字段改名：`traceSizeFallbacks`/`trace_size_fallbacks` → `traceSizeQueryFailures`/`trace_size_query_failures`，语义为"句柄取大小失败次数"。理由：已不再回退，原名会误导；该字段由尚未合入的 fb36ea8 新增，基线契约中没有它。原审计首测清单中的 `trace_size_fallbacks=0` 相应改为 `trace_size_query_failures=0`。
- 测试钩子 `mTraceSizeProbeForTest` 只在 `BLUEV8_PCAN_TEST_HOOKS` 下存在，正式应用不定义。
- 兼容影响：合法 0 字节仍是有效观测，可读分卷的行为不变。若真实 SDK 写入时不允许共享读（H1 前提不成立），每个存储周期都会成为"查询失败"并锁存，不再根据目录大小判"无增长/回退"。这是预期的显式失败，须在台架确认 H1。替代方案"回退目录大小并另设未核实位"会改变界面和数据格式，未采用。

### R2：final_drain 两字段成组一致（`connections/pcandiagnostics.cpp/.h`）

- `runtimeEvidence` 先读 `finalDrainExit` 作为发布门：exit 为 0 时 `final_drain_reads` 输出 `-1`（未发布），exit 非 0 才读计数。这与界面摘要 `pcanbasicconnection.cpp:472` 已有的门控一致；health 采样和 session.json 共用此函数。
- 语义变化：exit=0 时 reads 由可能出现的 0 改为 -1。已核对仅 `finalDrainOutcomeRecorded` 的 exit=1/2 两行比较 reads。
- 前提：每个会话只在正常 Stop 的最终排空后发布一次（每次 Start 新建 State）。终态一致只保证到正常发布并完成最终元数据收尾，不扩大到崩溃或未完成收尾的路径。

## 2. 测试

环境：Linux、Qt 6.8.3、Fake PCAN、ASan/UBSan。原件在本机 `/home/dev/build/d2-r1r2`，未入库。

| 新增测试 | 覆盖 | Linux 结果 |
|---|---|---|
| `traceStorageEmptyVolumeIsValid` | 真实 0 字节分卷：files=1、总字节 0、失败计数 0、无锁存 | PASS |
| `traceStorageSizeQueryFailureNotRegression` | 钩子模拟句柄取大小失败（代表"打开成功但取大小失败"和"打开失败"两种）：files=3、`-1`/`null`、计数 1、只锁存 QueryFailed、不含 Regression；恢复后不误判 | PASS |
| `traceStorageLockedVolumeIsQueryFailure` | 仅 Windows：测试以不共享方式独占打开分卷，真实触发 `open error 32`，释放后恢复 | SKIP（Linux），待 Windows 运行 |
| `finalDrainEvidenceGatedByExit` | 调用真实 `sample()`：reads=11、exit=0 时输出 `not_run`/`-1`；exit=1 时输出 `queue_empty_observed`/11。状态级测试，不是 Qt 多线程并发复现 | PASS |

| 命令 | 结果 |
|---|---|
| `cmake -S unit_tests/d2 -B /home/dev/build/d2-r1r2 -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64 -DPCAN_BASIC_INCLUDE_DIR=/home/dev/pcan-sdk/Include -DBLUEV8_ASAN_UBSAN=ON && make -j2` | exit 0；无新增警告 |
| 定向运行 16 个函数（新增 4 个 + 全部 trace/storage/final-drain 相关） | exit 0；25 PASS / 0 FAIL / 1 SKIP；无 sanitizer 诊断 |
| 完整运行 `QT_QPA_PLATFORM=offscreen ./bluev8_d2_fake -o qt-test-full.txt,txt` | exit 0；182 PASS / 0 FAIL / 5 SKIP（187 行 = 原 183 行 + 新增 4 行）；无 sanitizer 诊断 |
| 反证：把仓库外副本中 `runtimeEvidence` 两行恢复为 fb36ea8 写法，运行 `finalDrainEvidenceGatedByExit`（`/home/dev/build/d2-negctl`） | 按预期失败：exit 1，`final_drain_reads` 实际 11、期望 -1。R1 用例依赖新钩子，无法对旧代码做同样的反证 |
| 最后两处仅 Windows 的修改（`NOMINMAX` 保护、BOOL 显式比较）后增量重建并重跑定向 16 个函数 | exit 0；25 PASS / 0 FAIL / 1 SKIP；这两处在 Linux 上不参与编译，需 Windows 构建确认 |

- 完整运行触发理由：R2 改动的 `runtime_evidence` 出现在每个健康样本和 session.json 中，R1 改动的是多项测试共用的存储分类。
- `trace_verify` 本次通过，但它是已知竞态（原审计 P2），本批没有修改，不能据此认为已修复。
- R1 钩子测试只证明分类逻辑；Win32 分支只能在 Windows 上编译和运行。本机未执行 Windows 构建/CI、原生 SDK 或设备测试。
- Windows CI：`fork-build.yml` 只在 push 到 `fork-ci` 及两个 `codex/d2-windows-*` 集成分支时运行，或手动触发；推送本分支不会自动触发，本批未触发。

## 3. 未执行或待定

- Windows 构建和 D2 全量运行（合入前提）。
- 台架确认 H1（共享读）和 H3（路径回读）。
- `trace_verify` 稳定化、标题行提示、必过清单不在本批。

## 4. 补充：原始输出与确切源码绑定（回应 Codex a57d892，2026-11-22 04:53 +08:00）

- 原始输出已入库：[reports/Test_Evidence/TRCStorageR1R2/20261122/](../Test_Evidence/TRCStorageR1R2/20261122/)。每次运行的确切命令、工作目录、退出码和源码状态见其中的 [commands.jsonl](../Test_Evidence/TRCStorageR1R2/20261122/commands.jsonl)。所有运行的 stderr 为空，无 sanitizer 诊断。
- 源码绑定：第 2 节的第一次定向运行和完整运行（182/0/5）用的是"预编辑"源码，即 234d451 去掉两处仅 Windows 的修改（`NOMINMAX` 保护、`!= FALSE` 比较）；这两处在 Linux 上不参与编译。在确切的 234d451 上：定向 25 PASS / 0 FAIL / 1 SKIP（targeted-run2）；完整 181 PASS / 1 FAIL / 5 SKIP（full-run2，2026-11-21T20:52Z，运行前 make 确认构建是最新的，工作区干净）。
- full-run2 唯一的失败是 `startFailures(trace_verify)`，断言和失败信息与原审计中基线 0b60a4c、fb36ea8 的失败相同，即已知竞态（原审计 P2，本批未修）。该路径（启动失败后的 latest_event 文本）不经过存储大小探测，也不涉及最终排空字段。按规则保留失败原件，不重跑到通过；第 2 节"完整 182/0/5"只代表 full-run1。
- Windows：仍未执行。`fork-build.yml` 不自动匹配本分支；手动触发需要 GitHub 写操作（本机 API 工具按用户设定为只读），推送到 `fork-ci` 等自动触发分支需另行批准。已交用户决定，不为此修改代码。
- 本补充没有修改生产代码或测试。

## 5. trace_verify 测试竞态稳定化（2026-11-22 16:05 +08:00）

- 依据：原审计 P2；Codex `257aee6` 第 3 节接受"改查已锁存的结构化首次结束证据"的方向，并要求不改成 UNKNOWN、不删失败断言、不加重试，保留解析成功检查、hasCaptureFailure 和释放断言。用户 2026-11-22 要求建立双方自行决定的流程；此项在当前 TRC 批次内，只改测试，由实现方直接完成。
- 改动（只改 `unit_tests/d2/tst_pcan.cpp` 的 `startFailures`）：所有 27 行都先检查 session.json 可解析、`first_end_evidence.capture_failure == true`、`end_reason == startup_failure`；除 trace_verify 外仍检查 "FAILED/UNKNOWN" 文本。trace_verify 不再检查文本，原因是第二次 `stop()` 会重新执行 Trace 命名并替换 `latest_event`，最后一次保存的是哪段文本取决于时序。`first_end_evidence` 只在首次结束时写一次，不受影响。生产代码未改。
- 证据（[trace_verify/](../Test_Evidence/TRCStorageR1R2/20261122/trace_verify/)，Linux Qt 6.8.3 Fake + ASan/UBSan，2 CPU）：
  - 旧断言（234d451 二进制）单行连跑 30 次失败 2 次，失败信息与原审计相同，失败原件已保留。
  - 新断言连跑 30 次 0 失败；在两核满负载下连跑 20 次 0 失败。原审计在负载下测得旧断言 8/12 失败。
  - `startFailures` 全部行 29 PASS / 0 FAIL；完整运行 182 PASS / 0 FAIL / 5 SKIP（5 项均为 Windows 专用）；无 sanitizer 诊断。
- 边界：这些重复运行证明新断言不再依赖该时序，但不是对竞态根因的修复。生产行为未变：legacy 两次 stop 时 `latest_event` 仍会被第二次命名覆盖，这是原审计的可选生产改进项，不在本批。Windows 需要由 CI 对新 SHA 运行确认。

## 6. Windows CI 必过清单补一项（2026-11-22 16:49 +08:00）

- 改动：在 `tools/ci/run_d2_windows.ps1` 的 D2 必过清单中加入 `traceStorageLockedVolumeIsQueryFailure`，这是原审计 P5 的最小落实。理由：它是 R1 Win32 分支唯一的原生检查，只在 Windows 上运行；不在清单里时，如果它被跳过（例如条件编译出错），CI 仍然是绿的。其他新增测试在所有平台都运行，任何失败本来就会让 CI 失败，所以不加入。
- 本机验证（原件见 [required-pass-check/](../Test_Evidence/TRCStorageR1R2/20261122/required-pass-check/)）：本机没有 PowerShell，脚本语法要等 CI 确认。用 Linux 生成的 JUnit 结果验证 CI 的判定脚本 `qt_test_results.py`：该测试在 Linux 上是 SKIP，列为必过后判定失败（exit 1）；列一个已通过的测试则判定通过（exit 0）。
- Windows Run45002957093 中该测试为 PASS，加入后预期结果不变，需要新的 CI 运行确认。生产代码和测试代码都没有改动。
