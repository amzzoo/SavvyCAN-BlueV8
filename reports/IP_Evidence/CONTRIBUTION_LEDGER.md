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
