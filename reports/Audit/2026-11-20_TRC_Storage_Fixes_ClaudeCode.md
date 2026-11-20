# TRC 存盘最小修复与软件验证（Claude Code，2026-11-20）

- 执行者：Claude Code（模型 Claude Opus 5.5），会话 UNKNOWN；用户 amzzoo 授权"先改"，范围按审计共识取最小集合
- 基线：`codex/d2-windows-integration-20261110` @ `0b60a4c`；本地分支 `claude/trc-storage-fixes-20261120`
- 依据：`claude/trc-storage-audit-20261120` 分支上的 Claude 审计、Codex 复核、Claude 回应，以及 Codex 增量复核（`423a6ec`）
- 级别：L2（改动涉及采集/持久化的证据契约）；主会话完成，无子代理
- 状态：**仅软件（Linux/Fake）验证**；没有 Windows 原生 SDK、没有设备、没有触发 CI；capture completeness 仍为 UNKNOWN

## 目标与原则
目标：在承诺的记录区间内，TRC 持续、稳定、不丢帧地写盘；任何异常都要被记录或显示出来。没有硬件，首次实测成本高，所以优先修两类问题：会让首次实测**误判**的，以及会让首次实测**缺少判读证据**的。不改变已批准的契约（例如 Stop 时最多 4096 次读取的排空上限），不新增线程、Writer 或队列。

## 改动（对应审计编号）

| 编号 | 改动 | 位置 |
|---|---|---|
| H1 | 分卷大小优先用短暂打开的只读句柄取得（共享读写，不阻塞写入方）；打不开时退回目录信息，并累计 `trace_size_fallbacks`，让真机证据能看出大小是用哪种方法得到的 | `pcandiagnostics.cpp` `monitorStorage()` |
| M1 | TRC 总字节数或分卷数比上次**减少**时，立即置为 SUSPECT，告警文字为 "total bytes or volume count decreased" | 同上 |
| H2 | 新增只增不减的 `storage_alert_latched`（位：1 空间不足、2 查询失败、4 接收增长但 TRC 未增长、8 回退）和 `storage_alert_first_ms`；写入每秒的 health.jsonl 和 session.json 的 `final_state`；界面健康摘要中一直显示"存盘可疑(已锁存，不自动清除)"并列出原因。**不设置** captureFailure 或 incomplete，语义与两者分开（是可疑，不是已证实丢帧）；不因此停止采集 | `pcandiagnostics.h/.cpp`，`pcanbasicconnection.cpp` `healthSummary()` |
| H3 | 设置 `PCAN_TRACE_LOCATION` 后用 4096 字节缓冲回读，要求有结束符，按 Windows 路径语义比较（不区分大小写，规范分隔符和末尾分隔符）；失败或不一致时拒绝启动，失败原因里写明 requested/actual；不硬编码 MAX_PATH | `pcanbasicconnection.cpp` `piStarted()` |
| 尾部证据 | 4096 次上限不变。只有 Stop 时采集仍在进行，才记录最后一次排空的结果：`final_drain_exit` = 读到空队列 / 用完读取次数（尾部可能未读入 Trace，未证实）/ 因错误或释放结束，以及 `final_drain_reads`；写入 runtime_evidence 并显示在界面上（采纳 Codex 的措辞：只记事实，不推断缺帧数量） | `pcanbasicconnection.cpp` `drain()`、`piStop()` |

**撤回 L1**：实现后发现 `diagnosticsAdditionalMetrics` 依赖"API 返回 OK 的 CAN 错误帧也刷新最后错误时间"这一既有契约。L1 收益低，按最小化原则不改，留待以后单独设计（按 Codex 的建议，把应用层原因和 SDK 返回码分开记录）。

**Fake 改动**：`fake_pcan_api.h` 支持以字符串形式 get `PCAN_TRACE_LOCATION`（检查缓冲大小、带结束符；`mismatch` 时返回 `locationReadback`）。

## 新增和扩展的测试
- `startFailures`：新增 `trace_location_get`、`trace_location_mismatch` 两行，断言拒绝启动、后续 Trace 参数不再设置、失败原因带 "Verify Trace location"
- `traceLocationReadbackEquivalentPath`：大小写、分隔符、末尾分隔符不同但路径等价时，正常启动
- `finalDrainOutcomeRecorded`（empty_observed / call_limit 两行）：结果、读取次数、界面摘要、session.json 的 runtime_evidence
- `finalDrainNotRecordedAfterEarlierFailure`：启动失败后再 Stop，不记录排空结果，也不覆盖会话最后一条事件
- `traceStorageRegressionLatched`：截断、恢复增长、分卷数减少（同时总字节增加）；锁存位和首次时间不被清除；正常可读文件不走退回路径；captureFailure 保持 false
- `traceStorageNoGrowthAndQueryFailureLatched`：无增长和查询失败的锁存位会累加

## 实际执行与结果
环境：Ubuntu 24.04 x86_64，GCC 13.3，Qt 6.8.3（`/opt/Qt/6.8.3/gcc_64`），PCAN-Basic SDK 5.1.0.1194 头文件（由 `tools/ci/prepare_pcan_sdk.py` 按锁定的 SHA-256 下载校验，放在仓库外，没有提交），Debug + `BLUEV8_ASAN_UBSAN=ON`，`QT_QPA_PLATFORM=offscreen`。

```
cmake -S unit_tests/d2 -B <build> -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64 \
      -DPCAN_BASIC_INCLUDE_DIR=<sdk>/Include -DBLUEV8_ASAN_UBSAN=ON
make -j2 && QT_QPA_PLATFORM=offscreen ./bluev8_d2_fake -o qt-test.txt,txt
```

| 运行 | 结果 |
|---|---|
| 基线 `0b60a4c`（未修改），完整 D2 | **171 PASS / 0 FAIL / 4 SKIP**，exit 0，无 sanitizer 诊断（4 个 SKIP 均为只能在 Windows 上运行的用例） |
| 第一版修改，完整 D2 | 171 PASS / **8 FAIL** / 4 SKIP。原因已定位：①Stop 在已失败的会话上仍写排空事件，覆盖了最后一条事件（我的 bug，已修复并补测试）；②L1 破坏既有契约（已撤回） |
| 最终修改，完整 D2 | **179 PASS / 0 FAIL / 4 SKIP**，exit 0，无 sanitizer 诊断 |
| 子集重复（startFailures 等，20 次） | 基线和修改后**都**有 9/20 次 `startFailures(trace_verify)` 失败（`journal` 中没有 "FAILED/UNKNOWN"）。这是 Linux 上单独运行子集时的**原有不稳定**，不是本次引入；完整运行时通过。没有调查或修复，留给后续 |

## 未执行和风险（首次实测前需要确认）
1. **H1 的句柄查询在 Windows 上的实际行为**：Qt 以只读方式打开时的共享模式；PCAN 若以不允许共享读的方式持有文件，会走退回路径（`trace_size_fallbacks` 增加）；短暂打开句柄是否会影响 SDK 写入、分卷切换（推论：不会，需真机验证）
2. **H3 回读的 SDK 契约**：PCAN_TRACE_LOCATION 用 get 返回的是目录还是含文件名、能否接受 4096 字节缓冲、格式是否和设置时一致。若不一致，**启动会被拒绝**（fail-closed，在台架上立刻可见，失败原因带两边的路径）
3. **M1 的前提**：SDK 正常运行时不会删除、截断或合并已写的分卷（推论）
4. 真实分卷文件名、编号规则（M2，未改）；满盘时 SDK 的行为；Stop 尾部；导入和内容完整性：沿用原验收计划
5. 没有更新 PROJECT_STATUS.md：该文件的 Checkpoint 由主工作区维护，本分支没有合并，是否同步由用户决定
