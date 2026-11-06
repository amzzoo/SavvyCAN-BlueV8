# 测试证据入口

| 证据ID | 输入/报告/原始记录 | 实际状态与范围 |
|---|---|---|
| T-P1-MODEL | [Phase1](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)§11.9；[永久归档映射](Phase1_raw/ARCHIVE_MANIFEST.json) | 9个Python语义模型、1个Python所有权模型；不是生产Qt/PCAN。本轮只归档未重跑。 |
| T-P1-COMPILE | [原失败记录](Phase1_raw/BlueV8_Queue_Test_Result.txt)；源码复用[D0输入](../D0_tests/README.md) | 编译尝试因developer tools失败，运行NOT RUN；不能因D0后来可编译删此历史失败。 |
| T-D0 | [D0原始JSON](../BlueV8_D0_Queue_Test_Results.json)、[输入/复现](../D0_tests/README.md) | 4用例在两构建执行，含正常和缺陷复现；原子替身，不是修复/Qt/硬件通过。 |
| T-D1 | [D1原始JSON](../BlueV8_D1_Test_Results.json)、[报告](../BlueV8_Phase2_D1.md)、[源码说明](../../unit_tests/d1/README.md) | 14项×3=42修复版通过，5基线预期失败；真实C++但Qt/对象/UI是替身。 |
| T-D1-QT | [真实Qt测试源](../../unit_tests/d1/tst_d1_qt.cpp)及独立CMake | 9项NOT RUN，尚未配置/编译；完整窗口也未纳入该目标。 |
| T-P1-MATRIX | Phase1 §11，48条未来矩阵 | 计划不是结果，D1局部逻辑覆盖不能让完整矩阵变PASS。 |
| T-REG | [排放计划](../Compliance/EPA_CARB/EMISSIONS_TEST_PLAN.md) | NOT RUN，当前无产品实物/车辆/实验室试验。 |
| T-GOV | [治理核验](../Development/2026-11-06_Governance_Integrity.json) | 本轮文档/哈希/链接核验；不是D1功能测试。 |

按[环境](TEST_ENVIRONMENTS.md)与[结果登记](TEST_RESULT_REGISTER.md)区分NOT RUN/PASS/FAIL/PARTIAL/INCONCLUSIVE。原始记录不因摘要删除；结果更正/重跑新增run并关联旧run，不覆盖原件。
