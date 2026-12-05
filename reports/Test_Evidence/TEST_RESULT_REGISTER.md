# 实际测试结果登记

按现存原件回填，未重跑。D0/D1日期为报告日期；各进程精确起始时刻未在JSON保存时为UNKNOWN，不能用归档/mtime替代。wall_seconds按原件。

| 记录ID | 环境/阶段 | 预期与实际 | 判定及不覆盖范围 |
|---|---|---|---|
| TR-P1-PY | ENV-P1 /9语义模型 | 原始JSON9项完成，部分为错误复现oracle | 模型预期满足，不表示生产代码修好；非Qt并发/PCAN。 |
| TR-P1-OWN | ENV-P1 /Python符号所有权 | 模型说明两次销毁型replace后的悬空别名 | 仅模型，不是真实QObject析构/ASan。 |
| TR-P1-CC | ENV-P1 /C++尝试 | 编译阶段失败，developer tools缺失，原始txt保留 | 编译FAIL、运行NOT RUN。 |
| TR-D0-A/U | ENV-D0 /4例ASan+UBSan | compile/run exit0，stdout含两缺陷复现及正常用例 | 符合各oracle；不是全产品PASS。 |
| TR-D0-T | ENV-D0 /同4例TSan | compile/run exit0，stderr空 | 仅替身与该执行路径。 |
| TR-D1-A/U | ENV-D1 /14例ASan+UBSan | 编译0，14运行exit0且stderr空 | PASS（独立C++替身）。 |
| TR-D1-DEBUG | ENV-D1 /同14例QT_DEBUG ASan+UBSan | 编译0，14运行exit0且stderr空 | PASS，日志Qt实现未测试。 |
| TR-D1-T | ENV-D1 /同14例TSan | 编译0，14运行exit0且stderr空 | PASS，仅该SPSC路径，不证明并发flush安全。 |
| TR-D1-BASE | ENV-D1 /5例原始基线 | 三逻辑失败exit1；queue_boundaries和move_two_connections exit-6，分别UBSan/ASan除零/UAF | 实际FAIL，负对照预期满足；不能称5产品通过。 |
| TR-D1-QT | 待Qt /9例 | 尚未配置/编译/运行 | NOT RUN。 |
| TR-WIN/HW/EMISSIONS | 待实物环境 | 无实际运行/车辆数据 | NOT RUN，不按计划填PASS。 |

D1总计47次=42修复版通过+5预期失败；Phase1矩阵48条为另一集合。D1早期夹具缺getConnections编译失败在当前对话可见、未形成完整长期原始失败包，参见[会话记录](../Development/TASK_AND_SESSION_RECORD.md)；不能把最终成功JSON当作完整无失败历史。

未来原始run模板（待填写）：run ID/任务/版本；输入与环境；命令/工具/配置；原始stdout/stderr/exit/超时；预期/实际/判定；异常与重跑关联；文件位置/SHA；设备/车辆需求与限制；审查人/时间。不为未发生的测试制造run时间或签名。

## 2026-11-07 D2第一批（2026-11-07T01:06:16.766848+08:00）

D2 Mac应用构建PASS；D2 Fake 40功能PASS/0FAIL/1Windows SKIP，D1真实Qt9功能PASS/0FAIL/0SKIP。D1替身首轮41/42PASS，保留1次SPSC失败，同二进制重跑PASS；另5基线预期失败复现。编译中1次const调用错误已修复，未把失败删去。Windows x64/DLL/Qt事件和PCAN实物/一小时全部NOT RUN。详见[D2结果原件](D2/results.json)、[命令原件](D2/commands.jsonl)及[报告](../BlueV8_Phase2_D2.md)。

## D2 Windows准备续跑（2026-11-07T10:39:29.622027+08:00）

Mac构建PASS；Fake Qt总42PASS/0FAIL/2SKIP（40功能PASS，两个Windows用例未运行）。D1真实Qt新首轮总10PASS/1FAIL，明确命中SPSC30秒期限；编译结束后定向总3PASS及整组总11PASS，测试/期限未改。根因UNKNOWN，不删失败、不从重跑推出所有环境可靠。Windows/Actions实跑仍NOT RUN。详见[独立新run记录](D2/Windows_Preparation/results.json)，既有两批SPSC证据各保留。

## D2 Windows实际CI（2026-11-07T13:41:27+08:00）

fdbaa76输入run42341771664：应用配置exit0、构建exit1，Fake/D1未执行；9cc730f输入run42342696162：应用/Fake/D1配置及编译链接全部exit0，CTest Fake1/1和D1 1/1PASS，JUnit各0失败/0目标跳过。无逐Qt功能输出，功能级计数UNKNOWN，不能借用Mac计数。首轮原件、修复关联、命令/版本/二进制哈希见[结果及原始产物](D2/Windows_CI/results.json)。DLL签名观察Valid，设备/Trace/一小时仍NOT RUN；历史SPSC根因UNKNOWN。

## D2-B2实际Windows结果（2026-11-07T15:11:30+08:00）

最终输入db0a076，run42349055085 SUCCESS；Qt文件记录PCAN76 PASS/0FAIL/0SKIP、D1 11 PASS/0FAIL/0SKIP，包含生命周期、数据行及确定性旧flush反例。窗口创建/Reset与释放UNKNOWN阻止替换、接收门及读回拒绝、Trace边界/尾队列/events故障、ReceiveEvent/实际六导出均单项PASS。1M/30秒诊断无超时/顺序错/尾残留，248ms；历史根因仍UNKNOWN。此前b0981e7测试链接FAIL原件保留，仅补既有源码链接后运行新输入，不跳测试/改期限。原始结果与三个run关联见[B2](D2/B2/results.json)；真实Trace/设备/一小时仍NOT RUN。
