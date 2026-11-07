# BlueV8 当前状态

## 最后更新时间和更新原因

2026-11-07T14:56:40+08:00；D2-B2首轮64032fc真实Qt71/11 PASS；最新GUI增量b0981e7应用构建PASS、Fake目标漏链接静态发现函数FAIL（未执行测试），原件已保留。仅修正测试CMake链接已有源的db0a076已Push，run42349055085运行中。负责人Codex UNKNOWN，会话UNKNOWN；持自有共享锁。

## 当前阶段、任务和批准范围

D2-B2 Windows无硬件可靠性补验，用户明确授权基线7b4613b84afde4e96a443756a0923f3e5ed441b3。SPSC/释放所有权/被动安全按重大变更深度只查受影响链路；编辑限D2 worktree必要manager/LFQueue/PCAN/连接GUI、D1/D2测试、CI及必要报告/根Checkpoint/交接。无Writer/RawQueue/新架构、D3或真实CAN执行。

DEV-SYNC-AUTH：已批准任务中的源码、修复、测试/CI、结果与必要PROJECT_STATUS/SESSION_HANDOFF可持续正常Commit/Push到对应独立分支，收尾新结果/交接也须同步；旧Push不能代替本批更新。本批唯一对应分支 `codex/d2-windows-validation-20261107`；根文件为唯一可编辑Checkpoint，worktree副本仅Git快照。main引用/暂存和根生产源码不得修改，其他本地改动保留。

## 已完成且经过验证的工作

- 根最新规则/状态/交接及D2干净worktree已读取；起点本地/远程均7b4613b，状态/交接字节一致；取得自有锁后登记，未apply补丁。
- 实际Bug：GUI manager resetTimeBasis用flush重置活动生产者的mWIdx。确定性交错复现发布旧槽；改为消费者discardPending快照，不动生产者保留槽/索引、不重启Trace；真实PCAN线程保留槽与后续环绕用例首轮PASS。
- 实际Bug：PCAN启动失败后getBusSettings=false，使GUI Reset丢失250k请求并落回500k，模型速度也显示默认值。requestedBitrate保留请求而不改变“已配置”契约；状态仍依据设备/Trace，不依据对象非空。
- 接收契约缺口：锁定SDK允许总接收预置OFF、RTR可关闭；补RECEIVE_STATUS/RTR ON设置和读回，保留Error/Status检查，失败拒绝启动。关闭初值及参数失败/错读Fake首轮PASS；SDK/头/参数PDF字节未变，无真实漏帧推断。
- 基线已修正的max宏、提前拒发、QAtomicInt状态、失败NOT_CONNECTED及UNKNOWN不重改。保留Trace前间隙、4096停止上界/剩余尾队列、异常释放/events写失败等边界。
- 最新释放风险修正b0981e7：stop释放UNKNOWN时保留旧对象、阻止GUI先create再delete导致析构清理影响新会话；原子release-UNKNOWN且状态显示Reset blocked。真实ConnectionWindow/生产模型和工作线程只注入SDK工厂边界，隔离QSettings并关闭UDP发现监听；其CI仍待结果。

## 已执行测试及准确结果

| 范围 | 实际结果 | 证据/限制 |
|---|---|---|
| 64032fc / run42346420737 | Windows完整应用、Fake、D1构建及CTest PASS | 是首个补验源码，不能代替最新b0981e7 |
| 首轮QtTest文件/JUnit | Fake71 PASS/0FAIL/0SKIP；D1 11 PASS/0FAIL/0SKIP | 实际记录含生命周期、数据行和反例，不推算功能数 |
| 首轮关键Windows用例 | ReceiveEvent、DLL六导出装载均独立PASS | 真实HANDLE/QLibrary；无原生Initialize/Read、无设备 |
| 首轮SPSC百万条/30秒 | 生产/消费各1M，timeout0/order_error0/tail0，184ms | 原样诊断先输出再断言；不证明历史根因 |
| Python结果解析器 | 合成PASS可通过；required SKIP/FAIL及空XML按预期拒绝 | 仅解析器验证，不是Mac产品测试 |
| PowerShell修改 | 实际语法解析PASS | 不冒称本机Windows执行 |
| b0981e7 / run42348094247 | 应用构建PASS、Fake链接FAIL | 漏PicoFlexRay两处静态发现符号，Qt/D1尚未执行；失败原件保留 |
| db0a076 / run42349055085 | RUNNING | 只补链接已有源码，HAVE_LIBUSB保持关闭，未改变生产/断言 |

脚本输出逐个QtTest真实PASS/FAIL/SKIP，并保留txt/原始Qt JUnit/解析summary；Windows ReceiveEvent、DllLoader和queueSpsc缺失/SKIP即失败。CTest自身“一程序一条”JUnit另存，不混用计数。

## 尚未执行或尚未通过的测试

- 最新b0981e7的实际GUI创建/Reset、释放阻止替换与HANDLE故障验证等待当前CI，不用64032fc替代。
- 历史Qt首轮仅证明30秒超时；旧替身20.385秒失败合并断言不能分离布尔值。编译时段重叠是相关，根因仍UNKNOWN；独立SPSC无manager/reset，不能把新Reset Bug当旧根因。原失败/后续重跑原件全部保留，本批不循环重跑。
- Fake前Trace到达、停止5000条仅读4096/剩904都维持completeness UNKNOWN；持续驱动释放失败的所有权仍UNKNOWN。不引入完整性架构或复杂恢复。
- 原生驱动/设备Initialize/Read、官方Trace实际写盘/分卷/磁盘故障、不ACK/拔出/负载/一小时、全GUI和无关分析导入均NOT RUN。DLL/Windows/Fake不替代硬件、分发许可或监管批准。

## 本次新增、修改和删除的文件

64032fc改12个必要源码/测试/CI路径；b0981e7对7路径增量含真实窗口测试及释放保护，并集13源码路径。根仅更新既有Checkpoint、SESSION_HANDOFF、必要D2报告/决定/结果，生产源码未动。原始证据在reports/Test_Evidence/D2/B2；仅逐项复核的必要托管Windows输出和技术结果随分支提交，不整批上传旧历史/全环境、SDK/Qt/应用二进制、个人/实验室材料或实采数据。

## Git 分支、commit 和未提交改动

D2指定分支：基线7b4613b → `64032fc4978c085bda086cbdc59537055805c3b0`（首轮通过）→ `b0981e7b3e56b728467fb38cd4d46e853435fa0e`（最新源码，已普通Push并回读一致，首个GUI版本CI链接失败，仅测试CMake修复db0a076已普通Push，修复后CI运行中）。本次运行中报告/状态及首轮必要原件作后继文档提交，准确SHA以分支HEAD/Push回执为准；最终新结果仍须再同步。

主工作区仍main/C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`，未提交/合并或改暂存；所有既有未提交文档/报告/原件、缺失“试试看”和空main保留。其他worktree/旧备份不动；自动备份未启用。流程分支4ab26d8保持。

## 已发现但尚未解决的问题

最新GUI/释放版本先发生测试链接FAIL并保留；仅修复链接后CI待定；历史SPSC根因UNKNOWN；设备/Trace/完整性仍未验。不把被动对象创建或Fake状态当真实设备成功，不把一次当前PASS洗掉历史失败。

## 下一步具体操作及前置条件

等待当前run42349055085，保存真实输出/逐Qt/JUnit/源码及产物哈希；失败只定向修复并关联原件。测试通过且无新增疑点即停止。更新必要结果/根Checkpoint/SESSION_HANDOFF并正常Commit/单ref Push，核对远程及文档blob后释放本会话锁，不自动进入D3。

## 禁止重复或尚未授权的操作

不修改main或根生产源码、不Force Push/删分支/破坏性Git、不启用备份、不重新apply、不重做D0/D1/旧审计/许可或无理由Mac产品测试。百万条/30秒不改，不跳用例/放宽门槛/循环重跑取绿。无实车主动通信、Global B/Range或未授权功能。

## 详细报告和原始证据

- [D2报告B2节](reports/BlueV8_Phase2_D2.md)、[B2原始结果](reports/Test_Evidence/D2/B2/results.json)、[锁定输入与历史SPSC证据](reports/Test_Evidence/D2/B2/inputs.json)、[重要决定](reports/Development/DECISION_LOG.md)。
- [首轮run](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42346420737)、[最新GUI/释放run](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42348094247)、[交接](reports/Development/SESSION_HANDOFF.md)。完整job环境日志/ZIP/CMakeCache和旧Mac原件只在主工作区/忽略runtime保留，不假定远程含全部历史集合。

## 最近一次会话交接

2026-11-07T14:49:54+08:00，Codex UNKNOWN：D2-B2继续，首个源码64032fc的真实Windows Qt71/11 PASS，关键Windows用例单项PASS，SPSC 1M/30秒无超时/顺序错/尾残留184ms；历史根因仍UNKNOWN。最新b0981e7释放保护和真实窗口用例等待run42349055085，不重复启动。持自有锁，最终结果与必要状态/交接正常Commit/Push并回读后释放；main和根其他用户改动不动。
