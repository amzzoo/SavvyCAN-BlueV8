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

## D2实跑增量（2026-11-07T01:06:16.766848+08:00）

- T-D2-MAC：完整应用配置、编译、链接PASS；[最终输出](D2/build-app-final.log)。
- T-D1-QT-D2：此前9项NOT RUN在本轮实际编译执行，9功能PASS、0FAIL、0未运行（QtTest总11含生命周期）；[最终输出](D2/test-d1-qt-final.log)。旧行是原时点状态。
- T-D2-FAKE：40功能PASS、0FAIL、1Windows事件NOT RUN/SKIP（QtTest总42PASS）；[最终输出](D2/test-fake-trc-validity.log)。真实Qt线程+注入API，非Windows/PCAN。
- T-D1-RERUN-D2：42变体项首轮41PASS/1FAIL，原SPSC同二进制定向重跑PASS；5旧基线预期失败复现。[原结果](D2/d1-standalone-results.json)、[重跑](D2/test-d1-spsc-retry.log)。
- Windows构建、原生DLL/事件、官方Trace写盘及PCAN-USB/一小时硬件测试全部NOT RUN。统一[计数/限制](D2/results.json)、[逐命令/输入](D2/commands.jsonl)、[阶段报告](../BlueV8_Phase2_D2.md)。

## T-D2-WINPREP（2026-11-07T10:39:29.622027+08:00）

真实分支worktree应用后Mac全量构建PASS；D2 Fake 40功能PASS（Qt总42）、0FAIL、2Windows SKIP。D1真实Qt首轮8功能PASS/1SPSC超时FAIL，编译结束后定向及整组重跑9功能PASS；首次失败保留。SDK正/负输入、actionlint修正后、PowerShell语法解析与Mac平台拒绝检查均在对应限定范围满足预期；Windows应用/事件/DLL和硬件全NOT RUN。[本轮原始命令](D2/Windows_Preparation/commands.jsonl)、[准确计数](D2/Windows_Preparation/results.json)、[SPSC首轮失败](D2/Windows_Preparation/test-d1-qt.log)、[报告](../BlueV8_Phase2_D2.md)。上轮D2/旧standalone原件未覆盖。

## T-D2-WIN-CI（2026-11-07T13:41:27+08:00）

首次run42341771664应用max宏冲突构建FAIL，原始日志保留；一行修复9cc730f后[run42342696162](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42342696162)完整Windows应用/Fake/D1构建PASS，两个CTest可执行目标各1/1PASS（JUnit无失败/目标跳过）。逐Qt用例统计未输出，记UNKNOWN；无Windows sanitizer/硬件/原生Trace写盘结论。必要[原始日志/JUnit/哈希和两次结果](D2/Windows_CI/results.json)已随D2分支同步，完整环境job日志与旧Mac原件保留本机。未重跑旧测试/审计。

## T-D2-B2（2026-11-07T15:11:30+08:00）

64032fc run42346420737真实Qt71/11 PASS；b0981e7 run42348094247应用PASS、GUI测试链接FAIL，Qt未执行；db0a076 [run42349055085](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42349055085)完整应用/Fake/D1构建及CTest PASS，真实Qt PCAN76/D1 11 PASS，均0FAIL/0SKIP。计数含生命周期、数据行、反例；实际ReceiveEvent/DLL加载、真实窗口/Reset/释放未知保护等单项PASS。百万/30秒生产消费1M、timeout/order/tail0、248ms，历史根因UNKNOWN。见[原始Qt/JUnit/诊断/失败修复结果](D2/B2/results.json)，无Mac重测或硬件结论。
