# D1 需求、设计、修改、缺陷、测试和复核索引

本轮仅索引，所有阶段原件保持不动。

| 环节 | 可核查记录 | 结论范围 |
|---|---|---|
| 阶段需求/批准 | [U-D1-001摘录](TASK_AND_SESSION_RECORD.md)；[长期需求验收门](../../PROJECT_REQUIREMENTS.md) | 两项最小修复，不含PCAN/Writer或D2。 |
| 设计 | [D0 §5](../BlueV8_Phase2_D0.md)；[D1 §2–3](../BlueV8_Phase2_D1.md) | D0的C/D是后续提议，不是已实施。 |
| 原始基线 | [415项manifest](../D1_baseline_b085b6f6379f/manifest.json)、[恢复说明](../D1_baseline_b085b6f6379f/README.md) | 固定内容及执行位；未构造Git提交。 |
| 修改记录 | [生产与测试补丁](../BlueV8_D1_Changes.patch)、[完整性](../BlueV8_D1_Integrity.json) | 7生产文件+7测试支持文件；+57/-21为生产差异。 |
| BUG-D1-A | D1 §2、原始结果baseline move_two_connections | 源码销毁路径明确；C++替身ASan UAF复现；真实Qt表现待测。 |
| BUG-D1-B | D1 §3、baseline queue_full_commit/send_full | 满队列误提交复现；修复版边界与受控交错通过，Qt路径待测。 |
| 测试报告/原始结果 | [D1报告](../BlueV8_Phase2_D1.md)、[结果JSON](../BlueV8_D1_Test_Results.json)、[环境](../BlueV8_D1_Environment.json) | 42次修复版PASS+5次预期失败；9项Qt未执行。 |
| 阶段复核 | D1 §7–8；[本轮完整性](2026-11-06_Governance_Integrity.json) | 原报告列出剩余风险；本轮422项未变。用户正式验收意见仍待填写。 |

完整历史由这些原件支持，不另外生成一份D1“final报告”。测试源码在unit_tests/d1/；本轮未改动。
