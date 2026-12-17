# BlueV8 统一研究索引

最近编目/复核：2026-11-06T12:50:02+08:00。新增索引元数据，不伪造原研究时间，不表示本轮重新研究或重跑测试。

本轮R-DES-05复核：2026-11-06T19:24:31.875611+08:00；新增真实历史/逐文件及官方许可证据，旧发行缺口不再笼统作为私有源码归档的禁令。详细Delta在既有组件报告/DECISION_LOG；不重跑网络、Git对象或D1测试。

## 三层分工与查询

1. 第一层：[PROJECT_STATUS](../../PROJECT_STATUS.md)只管当前Checkpoint、未完/下一步和入口。
2. 第二层：本索引按问题定位既有Phase1/D0/D1报告及[DECISION_LOG](../Development/DECISION_LOG.md)；它们继续是长期结论/论证所在地，不迁移、不复制第二份报告。PCAN_Basic、SavvyCAN_Architecture、Design_Decisions在下表分组；只有GM需要新增主题索引。
3. 第三层：复用[证据索引](../IP_Evidence/EVIDENCE_INDEX.md)及源码/版本清单/原始JSON/日志；它不是技术结论替身。官方资料可能仅有URL，原件不可得要单独标明。

研究前按Research ID/关键词、产品/版本/车型检查旧结论；充分验证、适用前提未变且无新证据则复用。新SDK/源码/车型/反例只打开受影响问题并记录Delta（旧新基准、证据、影响、理由、替代ID），不得静默覆盖旧报告。阶段结束更新本索引/既有决策记录；状态文件只留入口。

CONFIRMED=限定事实已有足够证据；PARTIAL=部分证据或设计已有，验收未闭环；UNKNOWN=缺可归属证据；SUPERSEDED=旧状态被指定后续证据取代，历史不删除。这与需求的IMPLEMENTED/测试PASS不是同一维度。最近更新时间是本次编目时间，原事件日期以原件为准。

## 覆盖统计

共25个Research ID、4个主题分组；直接关联59个去重的既有本地资料文件（见末尾清单）。不递归展开415/422项manifest，不把外部URL/本轮两新索引计作已归档原件。GM实际报文记录0条。

## PCAN_Basic

| Research ID | 研究主题 | 最近更新时间 | 适用产品/平台/版本 | 状态 | 结论所在文件 | 原始证据所在文件/类型 | 未解决问题 | 何时重研/Delta |
|---|---|---|---|---|---|---|---|---|
| R-PCAN-01 | PCAN-Basic 5.1.0文档语义与版本范围 | 2026-11-06T12:50:02+08:00 | BV-PC / 5.1.0托管兼容参考，非native ABI | PARTIAL | [§2–3 文档与原包边界](../BlueV8_Phase2_D0.md) | [22个官方URL/归纳，非原件快照](../BlueV8_D0_PEAK_Evidence.json) | 原生SDK包、PDF/网页原始字节未取得；文档事实不等于设备支持。 | SDK/官方资料版本改变，取得原包或发现原文冲突时，只复核受影响语义。 |
| R-PCAN-02 | PCANBasic.h / x64 DLL / .lib / ABI与再分发 | 2026-11-06T12:50:02+08:00 | BV-PC / 拟用Windows x64 | UNKNOWN | [§2、§6 未闭环的SDK锁定](../BlueV8_Phase2_D0.md) | [仅下载入口及UNKNOWN索引](../BlueV8_D0_PEAK_Evidence.json) | 缺原生头/二进制/签名/packing/calling convention/许可；没有可替代的本地原件。 | 取得明确版本的官方SDK及许可时开始文件级取证，禁止把.NET声明当C ABI。 |
| R-PCAN-03 | listen-only、占用/枚举与重连边界 | 2026-11-06T12:50:02+08:00 | BV-PC / classic PCAN-USB候选 | PARTIAL | [§3.2、3.6](../BlueV8_Phase2_D0.md)<br>[§6.3 拟议状态机](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [官方来源索引，非硬件调用记录](../BlueV8_D0_PEAK_Evidence.json) | 具体实物身份/共享模式/不ACK与错误行为待台架；原生后端未实现。 | 设备/驱动/API/共享配置改变或出现模式回读反例时，补相应台架证据。 |
| R-PCAN-04 | PCAN_RECEIVE_EVENT、排空与单owner方案 | 2026-11-06T12:50:02+08:00 | BV-PC / Windows Qt候选设计 | PARTIAL | [§3.3](../BlueV8_Phase2_D0.md)<br>[§6.4 接收方案比较](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[技术论证 R-PCAN-04](../Development/DECISION_LOG.md) | [ReceiveEvent/Read/Parameters URL索引](../BlueV8_D0_PEAK_Evidence.json) | 32768为文档上限；续排空、事件竞态、HANDLE/Qt生命周期和native接口仍待验证。 | SDK/Qt/驱动或接收方案改变，取得事件边界测试时，记录Delta；不是重写旧方案。 |
| R-PCAN-05 | 时间域、64位换算与约42µs分辨率 | 2026-11-06T12:50:02+08:00 | BV-PC / IPEH-002022候选，文档层 | PARTIAL | [§3.5 单位/时间域/分辨率](../BlueV8_Phase2_D0.md)<br>[§7 时钟方案](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [官方时间戳/规格来源索引](../BlueV8_D0_PEAK_Evidence.json)<br>[CommFrame::TimeStamp源码](../../can_structs.h)<br>[仅公式算术模型](../Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json) | 原生ABI、目标实物量化/漂移/唤醒行为和同步误差未实测。 | 型号/固件/驱动/时钟映射变化或实测反例；保留原始字段，不再泛查已确认公式。 |
| R-PCAN-06 | OVERRUN/QOVERRUN、状态帧与分层丢帧 | 2026-11-06T12:50:02+08:00 | BV-PC / 官方5.1.0参考与应用设计 | PARTIAL | [§3.3–3.4](../BlueV8_Phase2_D0.md)<br>[§8 Health设计](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [状态定义/Read/Error/Status来源索引](../BlueV8_D0_PEAK_Evidence.json) | 状态表存在数值冲突；非OK返回的buffer有效性须逐码核；状态次数不是硬件精确丢帧数。 | 官方更正/SDK头/原始API trace/硬件数据到达时，只更新相应状态与能力。 |

## SavvyCAN_Architecture

| Research ID | 研究主题 | 最近更新时间 | 适用产品/平台/版本 | 状态 | 结论所在文件 | 原始证据所在文件/类型 | 未解决问题 | 何时重研/Delta |
|---|---|---|---|---|---|---|---|---|
| R-BASE-01 | 固定上游commit与本地内容来源 | 2026-11-06T12:50:02+08:00 | b085b6f6379f69052a66c6e2d2db6f6cd46af249 / D0 | CONFIRMED | [§1 内容与Git历史的区别](../BlueV8_Phase2_D0.md) | [原始GitHub分支响应](../D0_evidence/QT6WIP_branch.json)<br>[原始tree响应](../D0_evidence/QT6WIP_tree.json)<br>[415 blob/mode/tree比较](../BlueV8_D0_Upstream_Comparison.json)<br>[原始内容清单](../BlueV8_D0_Integrity.json) | 本地无Git元数据；内容吻合不证明clone来源/祖先/ahead-behind。 | 源码或基准commit变化、建立真实检出时核对Delta，不再重复猜测已取证内容身份。 |
| R-ARCH-01 | 线程启动/关闭、无报文重连与退出风险 | 2026-11-06T12:50:02+08:00 | 固定上游 / D1仅两项修复 | PARTIAL | [§2.2–2.3 线程/静默路径](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [start/stop/destructor](../../connections/canconnection.cpp)<br>[testConnection/autoReconnect](../../connections/serialbusconnection.cpp)<br>[timer/autoReconnectCheck](../../connections/canconmanager.cpp) | 静态路径已定位；Qt实际调度、阻塞API/退出与静默台架未验证。 | 生命周期/定时器/驱动实现改变，或得到真实Qt/设备反例。 |
| R-ARCH-02 | 连接上下移的销毁型replace与D1修复 | 2026-11-06T12:50:02+08:00 | 上游原始路径 → D1-batch1-unreleased | PARTIAL | [§2 事实/推断/Qt边界](../BlueV8_Phase2_D1.md)<br>[技术论证 R-ARCH-02](../Development/DECISION_LOG.md) | [原始moveConnUp/down](../D1_baseline_b085b6f6379f/source/connections/connectionwindow.cpp)<br>[原始replace显式delete](../D1_baseline_b085b6f6379f/source/connections/canconmanager.cpp)<br>[当前moveConnection](../../connections/canconmanager.cpp)<br>[模型移动](../../connections/canconnectionmodel.cpp)<br>[当前UI槽](../../connections/connectionwindow.cpp)<br>[baseline UAF与修复版替身结果](../BlueV8_D1_Test_Results.json)<br>[代码/测试哈希](../BlueV8_D1_Integrity.json) | 源码与C++替身证据充分，真实QObject/完整窗口验收未完成。 | 移动/所有权/模型重入或线程逻辑变化，取得真实Qt生命周期测试时更新。 |
| R-ARCH-03 | LFQueue N−1容量、满/空提交、SPSC与flush | 2026-11-06T12:50:02+08:00 | 上游 → D1队列；不是通用MPMC | PARTIAL | [§3、§5](../BlueV8_Phase2_D1.md)<br>[§4 缺陷复现](../BlueV8_Phase2_D0.md)<br>[技术论证 R-ARCH-03](../Development/DECISION_LOG.md) | [真实队列头](../../utils/lfqueue.h)<br>[sendFrame条件commit](../../connections/canconnection.cpp)<br>[原C++输入](../D0_tests/test.cpp)<br>[回归输入/受控交错](../../unit_tests/d1/standalone.cpp)<br>[D0原始输出](../BlueV8_D0_Queue_Test_Results.json)<br>[D1原始输出](../BlueV8_D1_Test_Results.json) | 真实Qt原子/负载未测；并发flush/resize、多生产者不支持；未增丢失计数。 | 队列协议/容量/生产者或消费者模型变化、Qt实测或竞态反例到达。 |
| R-ARCH-04 | Manager 20ms、排空/GUI信号链与Bus累计（源码事实） | 2026-11-06T12:50:02+08:00 | 固定源码 / D1 | CONFIRMED | [§2.2 设备→队列→Manager→model/GUI](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [refreshCanList/refreshConnection/getBusBase](../../connections/canconmanager.cpp)<br>[framesReceived签名](../../connections/canconmanager.h)<br>[Manager信号接收/日志](../../mainwindow.cpp)<br>[MainWindow创建路径](../../main.cpp) | 此状态仅确认源码结构；实际性能/排队/长时公平性未测。 | Manager线程、批次信号、Bus分配或GUI路径发生变化时审查受影响调用链。 |
| R-ARCH-05 | CommFrame字段、秒字段丢失与CSV边界 | 2026-11-06T12:50:02+08:00 | 固定源码 / D1未修时间及CSV | PARTIAL | [§3、§4.1](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[§5.2 仅后续提议](../BlueV8_Phase2_D0.md) | [字段与时间结构](../../can_structs.h)<br>[模型时基读取](../../canframemodel.cpp)<br>[nativeCSVRow/loadNativeCSVFile](../../framefileio.cpp)<br>[硬件时间替换](../../connections/serialbusconnection.cpp)<br>[仅时间/CSV分支语义模型](../Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json) | 原始DLC/Status不能全靠CommFrame保存；loader/时间修复未开发、Qt未执行。 | 相关结构/格式/读取链修改，或新增边界/回读实测时更新。 |
| R-ARCH-06 | Continuous Logging线程、错误传播与恢复缺口 | 2026-11-06T12:50:02+08:00 | 现有GUI日志 / D1未改Writer | PARTIAL | [§4、§9](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[§5.2 写错传播候选](../BlueV8_Phase2_D0.md) | [logReceivedFrame/flush/stop](../../mainwindow.cpp)<br>[writeContinuousNative/QFile写入](../../framefileio.cpp)<br>[日志接口](../../framefileio.h) | 磁盘故障/坏尾/退出恢复未实测；独立Writer/分卷未实现。 | 写盘路径/文件格式/生命周期变化或取得真实故障注入结果时更新。 |
| R-ARCH-07 | Marker、LogNotes与Sidecar实际语义 | 2026-11-06T12:50:02+08:00 | 现有SavvyCAN Marker / D1未改 | PARTIAL | [§5 当前行为与兼容方案](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [markerTime/addMarker/saveMarkersBack](../../mainwindow.cpp)<br>[addMarker/Sidecar/尾块](../../lognotes.cpp)<br>[LogMarker结构](../../lognotes.h)<br>[预设与快捷行为](../../markerpresets.cpp) | 当前时间常取最新CAN帧；live立即持久化/外部HID/语音均未完成验证。 | Marker时钟/保存/快捷键/外部输入变更或取得真实触发延迟数据时更新。 |
| R-ARCH-08 | Windows x64构建、部署和安装规划 | 2026-11-06T12:50:02+08:00 | 固定QT6WIP配置 / 未来BV-PC | PARTIAL | [§10](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[§6 缺Qt/CMake的边界](../BlueV8_Phase2_D1.md) | [主构建](../../CMakeLists.txt)<br>[qmake配置](../../SavvyCAN.pro)<br>[现有工作流](../../.github/workflows/build.yml)<br>[现有工作流](../../.github/workflows/fork-build.yml)<br>[历史环境检查](../BlueV8_D1_Environment.json) | 没有BlueV8 Windows应用/安装器/PCAN DLL部署实测，不保证当前Runner或工具链兼容。 | 实际Qt/MSVC/SDK/Runner/构建脚本变更、首次Windows run时作Delta验证。 |

## GM_CAN_Protocols

| Research ID | 研究主题 | 最近更新时间 | 适用产品/平台/版本 | 状态 | 结论所在文件 | 原始证据所在文件/类型 | 未解决问题 | 何时重研/Delta |
|---|---|---|---|---|---|---|---|---|
| R-GM-01 | 已批准GM V8目标范围与车辆条件 | 2026-11-06T12:50:02+08:00 | BV-OBD目标类别；具体平台UNKNOWN | UNKNOWN | [R-GM](../../PROJECT_REQUIREMENTS.md)<br>[产品边界](../Compliance/EPA_CARB/PRODUCT_SCOPE.md) | [只有待填模板，非试验车](../Compliance/EPA_CARB/VEHICLE_COVERAGE_MATRIX.md)<br>[需求摘录，非车型批准原件](../Development/TASK_AND_SESSION_RECORD.md) | 无具体车型/年份/发动机/网络/校准批准清单，无实车。 | 用户明确具体目标并提供条件/来源后登记；Global B与Range边界不变。 |
| R-GM-02 | GM报文持续索引、假设与资料冲突 | 2026-11-06T12:50:02+08:00 | 仅限未来获准具体平台；当前0条报文 | UNKNOWN | [字段/证据/冲突/接续规则](GM_CAN_Protocols/MESSAGE_INDEX.md) | [范围模板；原始CAN证据尚无](../Compliance/EPA_CARB/VEHICLE_COVERAGE_MATRIX.md) | CAN ID/DLC/payload/周期/计数/校验/状态均未取得可归属证据，不填猜测值。 | 取得获准平台的可核公开资料或原始采集后，仅新增对应研究/假设，不外推车型。 |
| R-GM-03 | Range 专利 Output Control 与闭缸器的 GMLAN `$AE` 做法（只做分析，DEC-RANGE-RESEARCH） | 2026-12-17T22:40Z | GM V8 AFM 闭缸器：Boost、MaxCylinder、Carbyte、「BlueV8」；Range（128 Combustion → Powerteq/Holley） | PARTIAL | [专利权利要求原文、GMW3110 §8.20、技术异同](GM_CAN_Protocols/RANGE_PATENT_GMLAN_AE_2026-12-17.md)<br>[闭缸器行为](../../scripts/README.md)「录闭缸器」 | USPTO 专利 PDF（链接）；GMW3110-2010 公开副本（链接，不入库）；台架录音在 R2 bluev8-capture（savvycan-cap#5） | CPID $10 / $31 含义、专利法律状态和 RA003 标注、各闭缸器是否真改变排量都没查到 | USPTO 审查档案或专利状态有新信息、拿到 GM CPID 定义、维护者批准上车时 |

## Design_Decisions

| Research ID | 研究主题 | 最近更新时间 | 适用产品/平台/版本 | 状态 | 结论所在文件 | 原始证据所在文件/类型 | 未解决问题 | 何时重研/Delta |
|---|---|---|---|---|---|---|---|---|
| R-DES-01 | 日志A/B/C替代方案与GUI独立存盘 | 2026-11-06T12:50:02+08:00 | 未来BV-PC / 未开发 | PARTIAL | [§4.2、§9 原论证](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[技术论证 R-DES-01](../Development/DECISION_LOG.md) | [当前GUI供数事实](../../mainwindow.cpp)<br>[当前写盘事实](../../framefileio.cpp) | C内部采用B为候选，不是已完成架构；容量、停机屏障、故障策略待验收。 | 新压力/故障数据、约束/所有权改变时重评，不因已有推荐就当实现。 |
| R-DES-02 | SessionClock、原始时间与Marker journal方案 | 2026-11-06T12:50:02+08:00 | 未来BV-PC / 未开发 | PARTIAL | [§5、§7、§9](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[技术论证 R-DES-02](../Development/DECISION_LOG.md) | [当前时间字段](../../can_structs.h)<br>[现有持久化接口](../../lognotes.cpp)<br>[仅换算/截断模型](../Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json) | 尚无端到端时钟校准/分卷/Marker恢复结果；设计参数待定。 | 时域/误差预算、硬件时间证据或持久化测试变化时重评。 |
| R-DES-03 | 实际测试、负对照与替身证据分级 | 2026-11-06T12:50:02+08:00 | Phase1/D0/D1已存测试范围 | CONFIRMED | [§5–6](../BlueV8_Phase2_D1.md)<br>[§4](../BlueV8_Phase2_D0.md) | [原始D0命令/输出](../BlueV8_D0_Queue_Test_Results.json)<br>[原始D1命令/输出](../BlueV8_D1_Test_Results.json)<br>[夹具与范围](../../unit_tests/d1/README.md)<br>[9Qt仅测试源](../../unit_tests/d1/tst_d1_qt.cpp)<br>[历史模型/失败原件映射](../Test_Evidence/Phase1_raw/ARCHIVE_MANIFEST.json) | 42修复版PASS+5基线预期失败；9Qt未执行，不能当硬件/Windows通过。 | 新增真实run/修改输入或发现结果归属冲突；旧run保留，不为编目重跑D1。 |
| R-DES-04 | 48条未来矩阵、23项FMEA与故障注入入口 | 2026-11-06T12:50:02+08:00 | Phase1设计，非验收结果 | PARTIAL | [§11、§13](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | [历史报告QA，不是产品测试](../Test_Evidence/Phase1_raw/BlueV8_Report_Validation_2026-11-05.json)<br>[实际结果分级登记](../Test_Evidence/TEST_RESULT_REGISTER.md) | 规划不代表48项已跑；FMEA措施尚未全部实现。 | 产品/故障模型/验证结果改变时更新受影响案例和风险，保留原计划。 |
| R-DES-05 | 上游/BlueV8/第三方来源与私有归档许可 | 2026-11-06T19:24:31.875611+08:00 | 固定b085b6f / 511文件输入tree / 私有源码归档 | PARTIAL（限定归档可准备，发行未清算） | [逐项结论](../IP_Evidence/THIRD_PARTY_COMPONENTS.md)<br>[决策Delta](../Development/DECISION_LOG.md) | [511逐文件/blob/引入commit/条件](../IP_Evidence/THIRD_PARTY_FILE_REVIEW.json)<br>[补充notice](../../THIRD_PARTY_NOTICES.md)<br>[原始结果](../Development/backup-runtime/license-review-004/) | Qt原复制版本、Noun单项授权页及8toolbar来源仍有边界；公开/二进制与权属主张未批准。 | 本轮因完整Git历史可用和用户要求区分私有/发行而复核；新增证据/公开分发/组件升级才重研。 |
| R-DES-06 | 中美版权与PC/AFM OBD合规分档 | 2026-11-06T12:50:02+08:00 | BV-PC与BV-OBD分别管理 | PARTIAL | [官方条款/访问日期及访问失败](../IP_Evidence/OFFICIAL_SOURCE_REGISTER.md)<br>[中国计划](../Compliance/China_Copyright/SOFTWARE_REGISTRATION_PLAN.md)<br>[美国计划](../Compliance/US_Copyright/COPYRIGHT_REGISTRATION_PLAN.md)<br>[法规缺口](../Compliance/EPA_CARB/REGULATORY_REQUIREMENTS.md) | [仅来源索引，非完整网页/PDF快照](../IP_Evidence/OFFICIAL_SOURCE_REGISTER.md)<br>[无可核批准记录](../Compliance/EPA_CARB/APPROVAL_STATUS.md) | 无主体/申请包/车辆实验室/批准原件；本索引不补做法律个案结论。 | 法规/程序/主体/产品/车型/新官方证据变化，按对应现有合规档案更新。 |
| R-HIST-01 | Phase1本地上游版本未知的历史结论 | 2026-11-06T12:50:02+08:00 | Phase1旧状态 → R-BASE-01 | SUPERSEDED | [§1 当时UNKNOWN](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[§1 后续补证](../BlueV8_Phase2_D0.md) | [后续原始版本证据](../D0_evidence/QT6WIP_branch.json)<br>[后续内容比较](../BlueV8_D0_Upstream_Comparison.json) | 仅内容基准未知已被取代；本地Git历史仍未知。旧报告不回写。 | 仅基准/内容或Git证据变化时研究Delta；引用R-BASE-01，勿重新猜版本。 |
| R-HIST-02 | Phase1 C++缺工具阻碍的历史状态 | 2026-11-06T12:50:02+08:00 | Phase1旧失败 → D0执行成功 | SUPERSEDED | [§11.9 当时编译失败](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)<br>[§4 CLT实际执行](../BlueV8_Phase2_D0.md) | [原失败原文](../Test_Evidence/Phase1_raw/BlueV8_Queue_Test_Result.txt)<br>[后续编译/运行原文](../BlueV8_D0_Queue_Test_Results.json) | 旧失败真实保留，D0已越过该阻碍；不代表Qt工具链齐备。 | 换主机/工具链或出现新失败才核新环境，不因旧记录重复安装/排障。 |

## 临时资料、来源与追溯缺口

- Phase1已归档的7份原始记录和复用3份输入，10项哈希本轮均吻合；旧/tmp引用由[ARCHIVE_MANIFEST](../Test_Evidence/Phase1_raw/ARCHIVE_MANIFEST.json)映射，不能说这些模型仍只在/tmp。模型不是Qt/硬件测试。
- D0两份macOS测试可执行文件、D1四份测试可执行文件及四份production_methods.inc仍只在各结果JSON记录的临时目录；本轮按这些已知路径检查均存在，没有复制或执行。临时目录可能清理，原运行前二进制哈希并非已封存；仓内的源/提取方法哈希/命令/输出可复核，不能冒称二进制长期留存。参见[已记录产物身份边界](../Product_Versions/BUILD_PROVENANCE.md)。
- PCAN-Basic原生SDK/头/DLL/.lib、完整官方网页/PDF字节与哈希尚缺；D0 PEAK JSON及法律来源登记是索引/归纳，不是原文快照。官方资料链可到URL/章节，未达全部原件闭环。部分法律直接访问曾403/404，见原来源登记；本轮未重新访问。
- 完整历史Codex聊天、D1早期夹具编译失败完整原始包、合同/人类表达/实车/实验室/批准原件尚缺。仅知历史发生但无原件时记录缺口，不事后生成伪原始记录。
- GM没有可归属的原始报文/具体平台批准。上游示例或DBC不能自动作为BlueV8 GM实测数据；公开来源必须标PUBLIC_DOCUMENT，车辆采集须有实物/条件证据。
- 本轮是已存资料整理，未新增互联网查证、SDK/硬件操作或测试；不要把本次编目时间当原研究时间。

## 直接关联的既有资料清单

计数规则：25条记录的“结论/原始证据”列中本地既有路径去重，合计59；可变文档按最新证据revision，冻结证据按原manifest。

| Material ID | 既有文件 |
|---|---|
| M01 | [.github/workflows/build.yml](../../.github/workflows/build.yml) |
| M02 | [.github/workflows/fork-build.yml](../../.github/workflows/fork-build.yml) |
| M03 | [CMakeLists.txt](../../CMakeLists.txt) |
| M04 | [LICENSE](../../LICENSE) |
| M05 | [PROJECT_REQUIREMENTS.md](../../PROJECT_REQUIREMENTS.md) |
| M06 | [SavvyCAN.pro](../../SavvyCAN.pro) |
| M07 | [can_structs.h](../../can_structs.h) |
| M08 | [canframemodel.cpp](../../canframemodel.cpp) |
| M09 | [connections/canconmanager.cpp](../../connections/canconmanager.cpp) |
| M10 | [connections/canconmanager.h](../../connections/canconmanager.h) |
| M11 | [connections/canconnection.cpp](../../connections/canconnection.cpp) |
| M12 | [connections/canconnectionmodel.cpp](../../connections/canconnectionmodel.cpp) |
| M13 | [connections/connectionwindow.cpp](../../connections/connectionwindow.cpp) |
| M14 | [connections/serialbusconnection.cpp](../../connections/serialbusconnection.cpp) |
| M15 | [framefileio.cpp](../../framefileio.cpp) |
| M16 | [framefileio.h](../../framefileio.h) |
| M17 | [lognotes.cpp](../../lognotes.cpp) |
| M18 | [lognotes.h](../../lognotes.h) |
| M19 | [main.cpp](../../main.cpp) |
| M20 | [mainwindow.cpp](../../mainwindow.cpp) |
| M21 | [markerpresets.cpp](../../markerpresets.cpp) |
| M22 | [mqtt/LICENSE](../../mqtt/LICENSE) |
| M23 | [mqtt/qmqtt.h](../../mqtt/qmqtt.h) |
| M24 | [qcustomplot.h](../../qcustomplot.h) |
| M25 | [reports/BlueV8_D0_Integrity.json](../BlueV8_D0_Integrity.json) |
| M26 | [reports/BlueV8_D0_PEAK_Evidence.json](../BlueV8_D0_PEAK_Evidence.json) |
| M27 | [reports/BlueV8_D0_Queue_Test_Results.json](../BlueV8_D0_Queue_Test_Results.json) |
| M28 | [reports/BlueV8_D0_Upstream_Comparison.json](../BlueV8_D0_Upstream_Comparison.json) |
| M29 | [reports/BlueV8_D1_Environment.json](../BlueV8_D1_Environment.json) |
| M30 | [reports/BlueV8_D1_Integrity.json](../BlueV8_D1_Integrity.json) |
| M31 | [reports/BlueV8_D1_Test_Results.json](../BlueV8_D1_Test_Results.json) |
| M32 | [reports/BlueV8_Phase2_D0.md](../BlueV8_Phase2_D0.md) |
| M33 | [reports/BlueV8_Phase2_D1.md](../BlueV8_Phase2_D1.md) |
| M34 | [reports/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) |
| M35 | [reports/Compliance/China_Copyright/SOFTWARE_REGISTRATION_PLAN.md](../Compliance/China_Copyright/SOFTWARE_REGISTRATION_PLAN.md) |
| M36 | [reports/Compliance/EPA_CARB/APPROVAL_STATUS.md](../Compliance/EPA_CARB/APPROVAL_STATUS.md) |
| M37 | [reports/Compliance/EPA_CARB/PRODUCT_SCOPE.md](../Compliance/EPA_CARB/PRODUCT_SCOPE.md) |
| M38 | [reports/Compliance/EPA_CARB/REGULATORY_REQUIREMENTS.md](../Compliance/EPA_CARB/REGULATORY_REQUIREMENTS.md) |
| M39 | [reports/Compliance/EPA_CARB/VEHICLE_COVERAGE_MATRIX.md](../Compliance/EPA_CARB/VEHICLE_COVERAGE_MATRIX.md) |
| M40 | [reports/Compliance/US_Copyright/COPYRIGHT_REGISTRATION_PLAN.md](../Compliance/US_Copyright/COPYRIGHT_REGISTRATION_PLAN.md) |
| M41 | [reports/D0_evidence/QT6WIP_branch.json](../D0_evidence/QT6WIP_branch.json) |
| M42 | [reports/D0_evidence/QT6WIP_tree.json](../D0_evidence/QT6WIP_tree.json) |
| M43 | [reports/D0_tests/test.cpp](../D0_tests/test.cpp) |
| M44 | [reports/D1_baseline_b085b6f6379f/source/connections/canconmanager.cpp](../D1_baseline_b085b6f6379f/source/connections/canconmanager.cpp) |
| M45 | [reports/D1_baseline_b085b6f6379f/source/connections/connectionwindow.cpp](../D1_baseline_b085b6f6379f/source/connections/connectionwindow.cpp) |
| M46 | [reports/Development/DECISION_LOG.md](../Development/DECISION_LOG.md) |
| M47 | [reports/Development/TASK_AND_SESSION_RECORD.md](../Development/TASK_AND_SESSION_RECORD.md) |
| M48 | [reports/IP_Evidence/CONTRIBUTION_LEDGER.md](../IP_Evidence/CONTRIBUTION_LEDGER.md) |
| M49 | [reports/IP_Evidence/OFFICIAL_SOURCE_REGISTER.md](../IP_Evidence/OFFICIAL_SOURCE_REGISTER.md) |
| M50 | [reports/IP_Evidence/THIRD_PARTY_COMPONENTS.md](../IP_Evidence/THIRD_PARTY_COMPONENTS.md) |
| M51 | [reports/Test_Evidence/Phase1_raw/ARCHIVE_MANIFEST.json](../Test_Evidence/Phase1_raw/ARCHIVE_MANIFEST.json) |
| M52 | [reports/Test_Evidence/Phase1_raw/BlueV8_Queue_Test_Result.txt](../Test_Evidence/Phase1_raw/BlueV8_Queue_Test_Result.txt) |
| M53 | [reports/Test_Evidence/Phase1_raw/BlueV8_Report_Validation_2026-11-05.json](../Test_Evidence/Phase1_raw/BlueV8_Report_Validation_2026-11-05.json) |
| M54 | [reports/Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json](../Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json) |
| M55 | [reports/Test_Evidence/TEST_RESULT_REGISTER.md](../Test_Evidence/TEST_RESULT_REGISTER.md) |
| M56 | [unit_tests/d1/README.md](../../unit_tests/d1/README.md) |
| M57 | [unit_tests/d1/standalone.cpp](../../unit_tests/d1/standalone.cpp) |
| M58 | [unit_tests/d1/tst_d1_qt.cpp](../../unit_tests/d1/tst_d1_qt.cpp) |
| M59 | [utils/lfqueue.h](../../utils/lfqueue.h) |

更新记录：首次建立，来源为已存在Phase1/D0/D1及现有档案；未修改历史研究正文。以后在原索引保留Delta/替代链接，证据差异和修订时间由现有EVIDENCE_MANIFEST revisions记录。

## D2编码输入Delta（2026-11-07T01:06:16.766848+08:00；不是重复D0研究）

R-PCAN-02：旧基准为D0仅有URL、原生SDK文件UNKNOWN；本批为实现原生接口下载官方PCAN-Basic V5.1.0.1194，取得头、x64 DLL/.lib及参数文档字节，见[新哈希清单](../Test_Evidence/D2/sdk_manifest.json)。该子项变为PARTIAL：头已用于Mac Fake编译，DLL被识别为PE32+ x86-64；签名、Windows ABI/运行和分发审查仍UNKNOWN。旧D0原件不覆盖。

R-PCAN-03/04/06：新增最小后端及真实Qt/Fake测试证据，见[D2](../BlueV8_Phase2_D2.md)。PCAN/Windows硬件结论仍PARTIAL；Mac scalar shim不是Windows ABI，Fake Trace参数不是官方Trace实际写盘。R-DES-01长期Writer仍未实施，本批按用户明确范围使用官方Trace1.1，无RawQueue/自定义Writer。仅官方SDK/必要格式输入及源码发生变化，未重开Git/上游/完整技术审计。

## R-CI-01：D2 Windows最小验证投递（2026-11-07T10:39:29.622027+08:00，PARTIAL）

本轮新增1个Research ID；前文25项为历史统计。适用：C4+既有16文件D2补丁，Windows2022/MSVC x64、Qt6.8.3、PCAN-Basic5.1.0.1194。旧基准有fork-build.yml手动入口但无PCAN SDK参数/Fake目标；Delta为独立分支真实worktree应用、6文件CI测试增量及本地实际检查，不重做D0/D1研究。

选择复用已有默认分支workflow_dispatch，以D2分支选择单Windowsjob；官方依据及只读远程入口事实见[来源记录](../Test_Evidence/D2/Windows_Preparation/sources.json)，论据/替代/未验证见[DEC-D2-WIN-01](../Development/DECISION_LOG.md)，实现/结果见[D2报告后续节](../BlueV8_Phase2_D2.md)。SDK/hash沿用R-PCAN-02，不新增ABI猜测；下载漂移拒绝，.lib不链接。Mac重建/Fake与配置检查已执行，Windows实际编译/DLL/事件/签名仍NOT RUN。若SDK/runner/Qt或首次run有新失败，按受影响输入复核。无Commit/Push/调度，不把PARTIAL当Windows通过。

R-CI-01证据Delta（2026-11-07T13:41:27+08:00，非新研究）：原Windows NOT RUN前提由真实run42341771664构建FAIL和一行修复后run42342696162 SUCCESS替代。完整应用/Fake/D1构建及两个CTest目标通过，DLL签名观察Valid；逐Qt功能计数仍UNKNOWN，设备/原生Trace/许可仍未验收。输入/失败/修复/原始产物见[D2报告最新节](../BlueV8_Phase2_D2.md)和[CI结果](../Test_Evidence/D2/Windows_CI/results.json)；旧Mac/SPSC记录保持，不重开D0/D1或全仓研究。

D2-B2受影响证据Delta（2026-11-07T15:11:30+08:00，非重复D0/D1研究）：R-PCAN-03/04/06及R-CI-01新增真实GUI/Fake、Windows HANDLE/DLL和逐Qt文件证据；锁定SDK参数PDF/头字节不变，仅读RECEIVE_STATUS/RTR/Error/Status相关82–90页，补总接收/RTR的设置读回契约。manager活动flush有独立确定性反例，修复消费者快照；不能归因历史独立SPSC超时。最终run42349055085 Qt76/11 PASS（均0FAIL/SKIP），百万/30秒当前无超时/顺序错/尾残留248ms，历史根因UNKNOWN。输入/论据/原件见[DEC-D2-B2](../Development/DECISION_LOG.md)、[B2输入](../Test_Evidence/D2/B2/inputs.json)、[结果](../Test_Evidence/D2/B2/results.json)；硬件/Trace/许可结论不升级。
