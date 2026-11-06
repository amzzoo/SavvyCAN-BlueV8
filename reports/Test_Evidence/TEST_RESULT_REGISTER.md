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
