# BlueV8 贡献与追溯账本

下列“增量”仅表示相对固定上游的工程差异，**不自动表示可登记原创表达、完整版权归属或独占权**。账于2026-11-06从现存原件回填；人类作者法律姓名、合同、原创表达范围和精确创作日期均UNKNOWN。Codex参与应如实披露。

| ID | 需求→方案→决定 | 代码/材料差异 | Git证据 | 测试→版本 | 参与/状态 |
|---|---|---|---|---|---|
| BV-D1-A | U-D1-001所有权缺陷→D0 §5.1→DEC-D1-A | connections/canconmanager.h/.cpp、canconnectionmodel.h/.cpp、connectionwindow.cpp；move替代排序replace | [文本补丁](../BlueV8_D1_Changes.patch)；commit=N/A（非仓库） | move相关C++替身通过；真实Qt未执行→D1-batch1-unreleased | 用户需求与批准，Codex实现；人工具体表达/验收UNKNOWN。 |
| BV-D1-B | U-D1-001队列缺陷→D0 §5.1→DEC-D1-B | utils/lfqueue.h、connections/canconnection.cpp；边界/索引/条件commit | 同上，逐文件SHA见[D1](../BlueV8_D1_Integrity.json) | queue/send相关C++通过；并发flush/设备未验→同一内部快照 | IMPLEMENTED，非发布；无软件丢失计数，不夸大成果。 |
| BV-D1-T | U-D1-001回归要求→独立sanitizer+原生Qt测试目标 | unit_tests/d1/7个新增文件 | 补丁/最终清单，commit=N/A | 14×3=42通过；5基线预期失败；9Qt NOT RUN | Codex编写/执行；完整Qt类未由standalone构建。 |
| BV-P1-D0 | 用户审计要求→三轮审计/官方版本证据 | Phase1/D0设计、来源索引、独立原始测试 | 原报告/原始JSON，无commit | 是研究与证据，不是PCAN/Writer代码实现 | 报告日期/摘要可核；完整历史聊天未取得。 |
| BV-GOV-001 | U-GOV-001→DEC-GOV/IP/REG | 本轮管理文档和档案，清单见治理完整性 | 本轮无commit | 文档/链接/原件完整性核验，非产品测试 | Codex执行；用户法律权属与版权原创性待审。 |

排除：固定上游已有全部功能/代码、QCustomPlot/QMQTT/Qt等第三方、尚未实现的PCAN/Writer/Health/时钟、尚未进行的车辆测试。不得把整个SavvyCAN、原Marker/LogNotes或上游分析器标为BlueV8独立原创。

后续行（待填写）：贡献ID；需求来源原件；设计/人工决定原件；具体作者与人类改动/选编范围；AI工具/模型及输出参与；文件/行/基线/差异哈希；真实commit；原始测试；版本；权利来源合同ID；不主张范围；审查/修订记录。

## D2 第一批增量（2026-11-07T01:06:16.766848+08:00）

BV-D2-B1：用户“D2第一批实际开发”及Mac补充要求 → DEC-D2-B1 → [16文件补丁](../BlueV8_D2_Changes.patch)及[源码哈希](../Test_Evidence/D2/source_manifest.json) → [实际构建/测试](../BlueV8_Phase2_D2.md) → D2-batch1-unreleased，PARTIAL。Codex编写/执行，用户批准范围与100µs Trace折中；人类法律作者、合同、权属及审查仍UNKNOWN。真实commit=N/A（基于C4的隔离未提交修改），未Push。上文2026-11-06的“PCAN尚未实现”仅为当时状态；本批已实现最小后端，但Windows与设备验收未完成，不主张第三方SDK、上游或未实现Writer等为BlueV8原创。

BV-D2-CI-PREP（2026-11-07T10:39:29.622027+08:00）：本轮用户Windows验证准备指令→DEC-D2-WIN-01→已有16文件补丁实际应用到独立Git worktree，加6文件CI/测试增量（20候选路径）。生产功能未扩大，Codex编写CI辅助脚本/锁定输入/测试并执行Mac检查，具体人类法律作者/权属仍UNKNOWN。候选SHA见[本轮manifest](../Test_Evidence/D2/Windows_Preparation/source_manifest.json)，无新Commit；Windows实跑未授权/未执行，非发布。实际失败与通过分别见[结果](../Test_Evidence/D2/Windows_Preparation/results.json)。SDK不入候选提交/产物分发，不将第三方声明或旧源作为新原创主张。

BV-D2-GIT-SYNC（2026-11-07T13:14:22+08:00）：原16文件实现精确匹配已交付SHA，正常Commit `5c5cba8`；6文件CI增量与20路径最终manifest精确匹配，Commit `6253fe1`；因现有令牌Actions API403而作最小分支Push触发增量 `fdbaa76`。三个提交均普通Push到用户指定D2独立分支；没有改写作者/历史或提交SDK。Codex执行提交/CI辅助增量；人类法律作者/权属保持UNKNOWN，Git提交不证明权属。后续Windows结果见D2报告最新节。

BV-D2-WIN-RESULT（2026-11-07T13:41:27+08:00）：Codex按Windows首次编译输出将framefileio.cpp max成员调用加括号（9cc730f），无功能/期限扩展；修复后Windows应用与两个测试目标构建/CTest通过，见[真实CI输入/原始结果](../Test_Evidence/D2/Windows_CI/results.json)。用户批准范围，Codex执行/记录；人类法律作者/权属仍UNKNOWN。SDK只作锁定构建输入，无SDK/Qt/应用二进制分发，不把模拟或目标级PASS当硬件/监管验收。

BV-D2-B2（2026-11-07T15:11:30+08:00）：用户明确B2无硬件可靠性补验 → DEC-D2-B2 → 64032fc（12路径）/b0981e7（GUI/释放7路径）/db0a076（一个测试CMake补链接），源码并集13路径及必要文档/结果。Codex编写/执行，真实Windows Qt76/11 PASS，失败与未知根因如实保留，见[输入/原始结果](../Test_Evidence/D2/B2/results.json)。既有Pico/Qt/SDK源码与字节不主张为新原创，无SDK/应用二进制分发；具体人类法律作者/权属仍UNKNOWN，提交不证明权属。
