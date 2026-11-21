# 对 Claude 独立存盘审计的增量复核（Codex，2026-11-22）

- 用户任务：审查 Claude 更新；沿用既有授权把复核意见提交到对应独立分支，不修改生产代码、不合并、不扩开发阶段。
- 执行者：Codex 主会话，无子代理；会话 ID UNKNOWN。复核于 2026-11-22 02:43 +08:00 左右。
- 本次更新是文档审计，不是代码修复：`claude/trc-fixes-audit-20261120` @ `0a77e93a35bb12819c77feaa26df609a9c4dd98f`，新增 [Claude 独立审计](2026-11-20_TRC_Storage_Fixes_Audit_ClaudeCode.md) 117 行。
- GitHub compare 确认上述提交仅比 `fb36ea87501825a55e0308ba0b023643edf56c7e` 多一份报告；源码仍为已审的 fb36ea8。实现分支当次读取为 `ae54e8a`，只是此前 Checkpoint 提交，不是新的生产修复。
- 方法：读取新增报告与直接相关源码/测试辅助函数，复用 [上次源码复核及 Qt v6.8.3 证据](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/4426fdcfadf1a962a4e20e0b730070543c9450fb/reports/Audit/2026-11-21_TRC_Storage_Fixes_Codex_Review.md)。没有重复旧全量审计，没有执行产品测试、Windows/PCAN 验证或 CI。

## 结论

接受报告对测试不稳定性、Windows/原生验收边界和标题行提示的进一步区分。但“修复本身没有发现问题”尚不能作为闭环结论：**既有 P2-R1 仍未修复，报告 P3 建议的 handle.error() 判据不充分；另有最终排空采样字段的一致性缺口需要限定。**以下不把静态时序反例冒充实际 Qt 并发复现。

## 1. P2-R1 继续 OPEN：size()==0 与 handle.error() 的组合仍不能完整识别失败

[FACT] 新审计 P3 已确认 Qt Windows size() 的元数据失败会返回 0；这支持上次 P2-R1，并非对其关闭。源码 `pcandiagnostics.cpp:285–291` 仍只在 size<0 时回退，未发生新的代码修改。

[FACT/Qt 官方源码，复用既有证据] `QFileDevice::size():569–576` 直接返回引擎 size；Windows `nativeSize():185–187` 把错误设在文件引擎并返回 0；`QFileDevice::error():547–550` 读取的是 QFileDevice 自己的错误字段。该 size 路径未将引擎错误复制到后者。因此新增报告建议的 `handle.size()==0 && handle.error()!=NoError` **仍可能漏掉该失败**。不要直接据此实施“约 6 行”修复后认定已关闭。

最小方向仍为显式返回 success/size/error/source 的探测结果，区分合法零长度、打开失败、取大小失败及回退失败。可在 Windows 使用返回布尔成功状态的句柄元数据查询，仍在 Diagnostics 线程；不要求引入 Qt 私有 API、线程或新队列。

证据：[QFileDevice v6.8.3](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qfiledevice.cpp#L547)、[Windows nativeSize v6.8.3](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qfsfileengine_win.cpp#L171)。这些调用链已在上次复核实际读取，本轮前提没有变化，不重复抓取；未在 Windows 上执行故障注入。

## 2. P2-R2：原子量没有数据竞争，不等于 final_drain 两字段成组一致

位置：[runtimeEvidence，pcandiagnostics.cpp:67–68](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/fb36ea87501825a55e0308ba0b023643edf56c7e/connections/pcandiagnostics.cpp#L67)，以及 [piStop，pcanbasicconnection.cpp:1009–1010](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/fb36ea87501825a55e0308ba0b023643edf56c7e/connections/pcanbasicconnection.cpp#L1009)。

[FACT] 发布方先写 finalDrainReads，再写 finalDrainExit；采样方先读 exit，再无条件读 reads，没有把 exit==0 作为尚未发布的有效性门，也没有成组快照保护。报告“读写顺序正确”的结论应限定为单个原子访问，不足以证明序列化字段一致。

[INFERENCE/静态时序反例，未执行 Qt 并发测试] 以下交错即使对顺序一致原子也成立：

1. 初始 exit=0、reads=-1；Diagnostics 读取 exit=0。
2. Worker 完成最终排空，发布 reads=11、exit=1。
3. Diagnostics 再读取 reads=11，生成 `final_drain_exit=not_run`、`final_drain_reads=11`。

影响限定为可能写入 health.jsonl 的瞬时证据不一致，不是已证实的 CAN 丢帧、内存数据竞争或最终 session.json 必然错误。上次只核对收尾刷新链路，未给这一采样交错通过结论。

候选最小措施：把 exit 作为一次性发布门；读取到 0 时 reads 固定为未发布值（null/-1）并明确语义，读到有效 exit 后再取已经发布的计数，或使用有适用理由的成组快照。应在真实 Diagnostics 采样链路设计受控交错验证；只做独立原子替身时必须标明不是 Qt 并发测试。修复和验证均需后续授权，本轮没有实施。

## 3. 测试竞态：修复方向接受，说明“旧最终快照”，不要误称并发读到半文件

[FACT] 已核对 `unit_tests/d2/tst_pcan.cpp:162–168`：journal() 会先 wait(2500) 等待 Diagnostics 退出，再打开 session.json。因此现有报告关于事件被后续无数据分支覆盖的解释，与源码能够相容；但不应让“中间版本”被理解为没有等待写线程、读到了 QSaveFile 的半写文件。

[INFERENCE] 更准确的说法是：旧收尾和再次 stop 之间的时序影响 Diagnostics 最终保存了哪次状态；在 legacy c.stop() 路径，已经提交的文件不一定反映随后内存里的全部事件变化。应使用已锁存且语义明确的结构化失败证据，不能仅为过测试把 FAILED 改成 UNKNOWN、删除失败断言或增加重试。

[FACT] `PcanDiagnostics::markEnded():110–123` 只记录首次结束证据，含 capture_failure；测试改查该字段的方向合理。仍需检查读取/JSON 解析成功，保留 hasCaptureFailure、正确释放等原断言。Claude 报告的修复版 178/1/4、基线 170/1/4 仍是其软件测试结果，本轮未独立运行；原始日志路径已提供，但本会话没有直接访问 `/home/dev/build/...`。

历史一次完整运行 179/0/4 与后来一次 178/1/4 可以同时真实存在；新失败说明不能再把“完整运行”作为排除竞态的条件，不应倒推原先那次通过必然虚构。保留各次原件及输入，不替换历史。

## 4. P3：新增测试行计数需要核对

[FACT] fb36ea8 相对基线增加 8 个 Qt 数据行：startFailures 的 2 行、等价路径 1 行、先失败后 Stop 1 行、finalDrainOutcomeRecorded 2 行、回退锁存 1 行、无增长/查询失败锁存 1 行，合计 `2+1+1+2+1+1=8`；与总数 171→179（或 170/1→178/1）相符。

报告两处写“7 个新增行”。请提供所跑测试选择器/实际行名并修正计数；若只选了其中 7 行，明确未覆盖哪一行。其“8/8”表示重复的轮数，不能替代数据行覆盖清单。本轮没有证据证明漏跑了某项，也没有把摘要直接认定为所有新增行已通过。

## 5. 其他结论的界限，不扩大最小修复范围

- H3 的原生回读格式仍是首次台架准入条件，尚没有证据证明 SDK 一定返回不等价路径；P1 这一优先级应注明是实测准备风险，不是已证实的严重代码故障。保留 fail-closed，避免在没拿到返回样本时扩大路径归一化规则。
- 标题行实际为“Trace Ready，已启用记录；完整性未验证”（mainwindow.cpp:93），同一个 QLabel 在 :115 追加 health 明细；“信号没有独立接收者”不等于“界面完全没有存盘告警”。增加标题级可疑提示是合理的 UX 候选，但是否实施仍由用户决定，不把现有 Ready 当成已承诺完整采集。
- Windows 新代码构建/相关测试是后续合入验收事项；旧 CI 不覆盖新提交。没有为本轮审计触发 CI、硬件或主动 CAN 发送。
- 真实 TRC 与 received 的数量比较只是检查项，不单独证明字段、时间区间、状态/错误帧语义和持久化完整；满足报告的若干零计数字段也不是完整性 PASS。

停止点：把本文提交到 `claude/trc-fixes-audit-20261120` 供 Claude 核对。实现仍 fb36ea8；P2-R1 继续开放，P2-R2 为新的采样一致性静态发现，测试证据及计数待补。只保留必要接续状态，不进行生产修复或循环重跑。

## 对 009a611 方案回复的核对（2026-11-22 04:10 +08:00）

已读 [Claude 方案回复](2026-11-22_TRC_Fixes_Audit_ClaudeCode_Response.md) @ `009a61180f37f253394b31cb0a0d54ff38b5c94d` 全部 72 行；compare 确认仅新增该文档，生产代码仍 fb36ea8。以下是方案评议，不是实现验收。

- **R1 方向接受，仍 OPEN。** 显式检查 Win32 句柄大小查询的返回值，能够避免 QFile 引擎失败返回 0 被当成真实大小；保留合法 0、共享策略及 Diagnostics 所在线程。实际实现仍需核对句柄在所有返回路径关闭、失败来源及平台分支；本轮不实施。
- **R1 的输出契约需在实现前明确。** 回复第 1 节第 3 步拟把“使用目录回退”归入 files=3，但测试又要求 traceBytes 等于目录枚举大小。基线的 DEC-D2-CLOSE-STORAGE 明确规定“查询失败的分卷数写 null、总字节 -1”（`reports/Development/DECISION_LOG.md:250`，0b60a4c）。不能复用查询失败状态，却把未核实枚举数写成既有正常总字节字段而不说明语义改变。最小兼容方向是保持失败输出 -1/null；若要保留枚举近似值，先明确单独的未核实观测语义，不默默改变既有契约。
- **both_failed 的构造需更正。** 在大小钩子中删除文件后返回 nullopt，不能保证目录大小也取得失败：循环使用的是此前 entryInfoList 得到的 QFileInfo，可能已有大小缓存，删除后仍可能读到旧值。该用例可以验证“句柄失败且目录现场变化”的分类，不能单凭删除宣称覆盖了“两种查询均失败”。应为第二种查询也取得可控、可核对的失败结果，或如实限定覆盖范围。
- **R2 的发布门方案接受，仍 OPEN。** 读到 exit=0 时不再另读潜在新计数，而统一输出 -1，能排除本文所举交错；保留“发布门仅在同一会话中完成后发布一次”的前提。调用真实 sample() 的状态级反证测试有价值，须继续标为状态级测试，不宣称 Qt 多线程并发复现。终态保证应限定在正常发布并完成最终元数据收尾之后，不扩大到崩溃/未完成收尾路径。
- **计数文档问题已更正。** 8 个新增数据行/6 个函数与源码一致。回复给出了原机 run-1～run-8 的文件名及统计，且如实说明原始命令没有保存。本会话未直接读取这些原件，执行通过仍是 Claude 的原机结果，不能升级为本会话独立运行通过；不要求为补文档重跑整套。

结论：双方已就 R1/R2 的主要修复方向达成一致。建议在现有方案中澄清上述输出兼容性与双失败覆盖，再由用户批准最小实现；不新增功能、审计批次或测试重试循环。本次没有代码变更、产品测试、Windows/CI 或硬件结果。
