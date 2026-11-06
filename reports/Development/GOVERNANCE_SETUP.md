# BlueV8 工程规范与研发证据体系建立记录

本轮日期2026-11-06；任务来源U-GOV-001。结果：仅建立管理文档/档案，停止在D1，不进入D2。具体完成时刻与哈希见本轮完整性JSON。

## 起点核查

- 读取Phase1、D0、D1及结果/环境/完整性、现有版权许可；D1 final_manifest422项内容和权限全部吻合，原7项生产修复与7个测试文件保留。
- 根五个管理/notice/changelog文件此前均不存在，独占新建，不覆盖旧用户文件；报告子目录按用户指定布局建立。
- `git --version`实际为2.37.1(Apple Git-137.1)；`git -C /Users/yuzhang/SavvyCAN-BlueV8 rev-parse --show-toplevel` exit128，stderr为not a git repository。无分支/HEAD/remote可报告；未init、commit、push或访问私有GitHub。
- 未安装软件、未重跑D1、未修改源码/测试/既有结果、未联系外部机构。全体原文件哈希/权限起止核对另见JSON，不把其称Git clean。

## 建立的文件结构

```text
AGENTS.md
PROJECT_REQUIREMENTS.md
PROJECT_STATUS.md
BLUEV8_CHANGELOG.md
THIRD_PARTY_NOTICES.md
reports/
  Development/
    ENGINEERING_PROTOCOL.md
    SESSION_HANDOFF.md
    TASK_AND_SESSION_RECORD.md
    DECISION_LOG.md
    D1_REVIEW_INDEX.md
    GOVERNANCE_SETUP.md
    2026-11-06_Governance_Integrity.json
  IP_Evidence/
    DEVELOPMENT_HISTORY.md
    CONTRIBUTION_LEDGER.md
    UPSTREAM_PROVENANCE.md
    THIRD_PARTY_COMPONENTS.md
    RIGHTS_AND_CONTRACTS_CHECKLIST.md
    EVIDENCE_INDEX.md
    OFFICIAL_SOURCE_REGISTER.md
    EVIDENCE_MANIFEST.json
  Compliance/
    China_Copyright/
      SOFTWARE_REGISTRATION_PLAN.md
      ORIGINAL_CONTRIBUTIONS.md
      SOURCE_CODE_EVIDENCE.md
      DOCUMENTATION_EVIDENCE.md
      OWNERSHIP_CHECKLIST.md
    US_Copyright/
      COPYRIGHT_REGISTRATION_PLAN.md
      DERIVATIVE_WORK_DISCLOSURE.md
      ORIGINAL_AUTHORSHIP.md
      DEPOSIT_MATERIALS_PLAN.md
      OWNERSHIP_CHECKLIST.md
    EPA_CARB/
      REGULATORY_REQUIREMENTS.md
      PRODUCT_SCOPE.md
      EMISSIONS_TEST_PLAN.md
      LAB_COMMUNICATION_LOG.md
      VEHICLE_COVERAGE_MATRIX.md
      APPROVAL_STATUS.md
  Product_Versions/
    PRODUCT_VERSION_REGISTER.md
    SOFTWARE_FIRMWARE_HARDWARE_MATRIX.md
    BUILD_PROVENANCE.md
  Test_Evidence/
    TEST_INDEX.md
    TEST_ENVIRONMENTS.md
    TEST_RESULT_REGISTER.md
    Phase1_raw/
      ARCHIVE_MANIFEST.json
      （7份存活的历史原始记录，见清单）
```

共40份新Markdown管理文档；另有3份JSON清单/完整性及7份原始记录归档，具体新增清单/哈希以核验JSON为准。旧Phase1/D0/D1报告、原始结果、既有ZIP/源码备份均保持原样。没有Documents/额外ZIP体系，也没有多份final。

## 归档和证据真实性

7份此前仅在/tmp存活的Phase1语义模型/结果、所有权模型、编译失败、目录定位、416文件基准与QA记录按字节迁入项目；3份相同C++输入/原子/日志替身复用现有D0文件。没有运行这些历史脚本。416基准原始字节SHA及规范SHA与历史报告吻合，未将其与415内容基准混算。

根AGENTS精简为规则入口；需求/状态/历史/证据分层，按需读取。40份文档不是40份状态报告；原始证据不被摘要替代。全新独立Codex会话加载未实际测试，按[SESSION_HANDOFF](SESSION_HANDOFF.md)从项目根只读核验；无Git根时从子目录启动可能不发现根AGENTS，不能承诺任意路径自动读取。

用户原文摘录、Codex参与与人工贡献未知分别记载，不伪造完整聊天、人类作者、签署、劳动关系或创作日期。哈希与本地时间不是产权证明/可信时间戳；本轮回填归档时间不冒充历史执行时间。D1早期一次夹具编译失败只有当前对话可见片段，完整原始失败包缺失，已记为缺口。

## 重要发现和未解决项

1. 当前代码D1两项已实施但未完成Qt/完整GUI/Windows/PCAN验收；现有42次替身C++通过与5次负对照和9Qt未执行保持准确。
2. 当前无Git元数据/BlueV8 commit/tag，私有仓库仅用户提供地址；保留上游历史的隔离检出/移植方案已写但未执行。
3. QCustomPlot文件头GPL-2.0-or-later、QMQTT顶层许可与源文件/README不一致、CommFrame复制Qt的来源待核；根MIT不能作全部产品许可结论。
4. 中国二次开发重要改进及许可证明、美国新表达/改编/AI披露/交存及权属均需具体证据；申请主体/人类作者/合同/完成及发表事实UNKNOWN。未申请、未获得证书的当前档案结论不推定外部历史不存在。
5. 原生SDK头/ABI/DLL/签名/许可缺口保持UNKNOWN。官方网页/PDF本轮仅已读来源索引，没有原始字节快照；官方直接法条访问403/404如实保存，不绕过限制。
6. PC工具与AFM OBD产品分开；无车辆/实验室/排放数据或批准文件，车型/PCB/固件与合规路线待确认。Reasonable Basis不能称EPA批准；EO只按实际范围。
7. 没有Global B或Range Output Control研究；没有对外发送消息/申请/合同动作。

## 收尾检查与接续

对本轮新文档做本地链接、必要文件、需求状态、测试数量、UNKNOWN/模板、版本/哈希一致性检查；对所有任务开始时已有文件及D1 422项做SHA-256/权限比较。实际结果写入[本轮核验](2026-11-06_Governance_Integrity.json)，它是文档治理核验，不是功能测试。

最新[PROJECT_STATUS](../../PROJECT_STATUS.md)记录停止点与下一步。建议顺序：用户复核D1/安排真实Qt验证 → 决定真实Git检出与首次push授权 → 核权属/第三方/SDK → 单独批准后续产品/合规阶段。本轮到此停止，无活动写入任务；下一会话先只读核查，未经授权不得开始代码修订或D2。


## 后续修订：长期规范与 Checkpoint（2026-11-06T12:28:43+08:00）

这是原建档后的用户授权文档维护，不改原建立记录、D1源码或测试证据。当前任务原文可见摘录：

> 已存在的规则不要重复，只补充缺失内容。
>
> 不要仅因 Context 达到阈值就突然中断文件修改或测试。
>
> 不得新建同功能的第二套 Checkpoint 文件。

### 原有覆盖与本次增量

| 原有规则（继续有效，未重复建立） | 原位置 |
|---|---|
| SavvyCAN来源/版权、开源及SDK许可、分发检查 | AGENTS的Git/许可与权属；IP_Evidence/UPSTREAM_PROVENANCE、THIRD_PARTY_COMPONENTS |
| BlueV8增量、Codex/AI、人类决策、合同/权属证据 | AGENTS；CONTRIBUTION_LEDGER、RIGHTS_AND_CONTRACTS_CHECKLIST |
| 不研究Global B/不采用或复现Range Output Control | AGENTS项目边界；R-GM；EPA_CARB/PRODUCT_SCOPE |
| 中美版权与EPA/CARB分档、版权不等产品认证、不得虚构结果/批准 | R-IP/R-REG；Compliance各计划/APPROVAL_STATUS及证据规范 |

新增缺口：全部研究/开发/测试/采购/合作/商业化遵守中美及其他适用法律；专利/商业秘密；主动CAN/OBD、发动机控制、排放和实车安全的执行前法律/技术风险评估；允许法规风险及合规替代方案分析，不因潜在风险就停止正常分析。只写管理原则，不新增法律个案结论/监管批准。

### Checkpoint 与恢复

AGENTS A–D要求里程碑、源码修改后测试完成、重大故障/阻碍/未决、结束/退出保存同一PROJECT_STATUS；E按可得占用约60%检查、75%安全节点准备、85%优先交接，未知时靠阶段/结束触发；F压缩后重新核对任务/代码/测试。阈值不触发突然中断，不保证精确主动检测，也没有安装后台服务。

状态已按固定栏目整理：时间/原因、阶段/任务/批准范围、已验证工作、实际测试、未测/未通过、文件变化、Git/哈希、问题、下一步/条件、禁止项、证据及最近交接。以文件/日志核验，不能仅凭聊天写PASS；中间Checkpoint A已保存，本轮结束再按D保存。

新会话从AGENTS→需求/状态→最近报告与本交接文件→实际文件/Git或哈希/未完测试，核对未记录变更。差异先说明并保护较新工作；意外停止的操作不假定成功、不盲目重跑副作用操作，只继续仍获授权的未完成任务。自动压缩不取消原任务。

### 本次范围与证据保存

沿用9项管理文件：AGENTS、PROJECT_REQUIREMENTS、PROJECT_STATUS、SESSION_HANDOFF、ENGINEERING_PROTOCOL、本GOVERNANCE_SETUP、EVIDENCE_INDEX、EVIDENCE_MANIFEST及BLUEV8_CHANGELOG。新增0、删除0；不新建报告副本/Checkpoint，不复制整套资料。文档原/新哈希和可逆差异追加到现有证据清单的revisions，旧entries与原2026-11-06_Governance_Integrity.json保持历史语义。

开始时914项项目文件已保存哈希/权限用于核对；D1 422项与最终清单吻合。重新读取D1原始JSON确认42次修复版PASS、5次基线预期失败；未重跑。9项Qt与Windows/PCAN/车辆仍NOT RUN。Git root检查exit128，仍非仓库，无branch/HEAD/未提交diff可报告，不称clean。本轮无源码/测试/旧结果修改、安装、Git写入/push或D2。

最终静态核验、差异清单及交接时间记录在本段后与证据清单最新revision；这是管理文档核验，不是Checkpoint准确占用率/新会话/意外恢复的实测。


收尾核验（2026-11-06T12:33:00+08:00）：914项开始清单仅授权的9项管理文件变化，其余905项内容/权限不变；新增0、删除0，D1 422项仍匹配。三核心文件的阶段、合规边界、触发规则和证据一致；修改文档的相对链接有效。状态保存Checkpoint D，详细旧新哈希和可逆差异追加同一EVIDENCE_MANIFEST，不覆盖原历史entries或完整性报告。没有准确Context占用/恢复自动化的实测结论；本轮停止。


## 后续修订：三层记忆与研究防重复（2026-11-06T12:53:38+08:00）

用户本轮边界：“不要迁移或复制已有大量研究报告；优先使用相对路径引用现有文件。”以及“不要求保存模型不可访问的内部推理过程，也不允许事后编造研究历史。”本轮仅管理/索引，不改生产或测试、不重跑D1、不D2、无安装/Git写入/push/ZIP/外联。

原来已存在：第一层PROJECT_STATUS及Checkpoint；第二层Phase1/D0/D1报告与DECISION_LOG中的研究/设计；第三层IP_Evidence/Test_Evidence、源码与415/422项清单/实际日志。缺统一按问题/版本检索及GM报文主题索引。

本次只新增Research/RESEARCH_INDEX.md和Research/GM_CAN_Protocols/MESSAGE_INDEX.md。PCAN_Basic、SavvyCAN_Architecture、Design_Decisions在同一入口分组并引用原资料；不再创建平行报告或第二套知识库。共25个Research ID（4组）、59个直接关联去重既有本地文件；不递归展开manifest、不把外部URL/新索引计入既有原件。GM实际报文0条，模板不计数据。

统一索引包含ID/主题/实际编目时间/产品版本/限定状态/结论文件/证据文件及类型/未决/重研条件。状态分级为CONFIRMED/PARTIAL/UNKNOWN/SUPERSEDED；两个历史SUPERSEDED只指上游内容身份和旧CLT阻碍已由后续证据更新，旧Git/Qt/SDK缺口仍保留。没有为了编目重复取证或重跑已完成实验。

原DECISION_LOG补5项可复核论证定位：连接所有权、队列合法提交、事件单owner、Writer ABC、SessionClock/Marker。逐项保留问题、证据、前提限制、备选、实际失败/工程排除区别、未验、可能反证和接续入口；本轮归纳时间不冒充原研究事件时间。新Delta附旧/新基准及替代关系，不静默覆盖旧判断。

原始证据链：源码/基线/JSON/归档模型可通过实体文件与哈希追溯；PCAN/法律官方资料部分只有来源URL/章节归纳，原SDK/官方网页PDF字节与原件哈希未留存，不能声称全链闭环。GM没有可归属公开资料/实车报文，无具体批准车型清单。无权限/未提供的聊天、合同/人工表达、实验室/批准等资料继续UNKNOWN，不擅自读取私有账号/凭据。

临时材料：按既有D0/D1结果中记录的路径只读检查，D0两测试可执行文件、D1四测试可执行文件与四个生成inc均仍在临时目录；不复制/执行。Phase1已归档/复用10项输入本轮哈希吻合，不能说这些模型仅在/tmp。D1早期夹具完整失败包仍缺。详细位置已在原结果JSON/BUILD_PROVENANCE，本次仅统一入口，不生成新副本。

AGENTS/需求/流程已加入研究前查询与防重复、Delta、阶段更新；SESSION_HANDOFF按Checkpoint→相关Research条目→原报告/决策→原件核验接续，不加载全部历史。PROJECT_STATUS保留12固定栏目与本轮数量/下一步/入口，不复制完整研究历史或原始数据。

预计改动：新增2索引、修订10现有管理文件，删除0；精确最终变化/旧新哈希及可逆差异追加现有EVIDENCE_MANIFEST最新revision。原历史entries/revisions与Phase1/D0/D1原始结果保持原样；本轮开始914文件与D1 422项未见冲突。最终链接/计数/范围核验在收尾记录补充，结束后停止。


收尾核验（2026-11-06T12:58:27+08:00）：25个唯一Research ID，4组，CONFIRMED 3 / PARTIAL 17 / UNKNOWN 3 / SUPERSEDED 2；59个去重既有本地文件的资料表与条目直接引用集合完全一致，路径存在并可关联已有manifest（本轮管理文档取最新revision）。GM实际报文0，不将模板计作数据。相对链接/三核心状态及范围一致；914项开始清单仅10项现有管理文件变化，新增2索引、删除0，其他904项内容/权限与D1 422项未变。原阶段报告/结果/原始模型/源码备份及既有EVIDENCE初始entries/历史revisions保留。本轮没有功能测试/官方新查证/实物或车辆结果，保存Checkpoint D后停止。
