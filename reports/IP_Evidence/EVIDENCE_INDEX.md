# 研发、权属与合规证据总索引

本索引于2026-11-06建立；优先复用既有原件，不复制Phase1/D0/D1“final”报告。文件SHA-256、实际归档时间及范围在[EVIDENCE_MANIFEST.json](EVIDENCE_MANIFEST.json)；治理前后完整性另在[核验记录](../Development/2026-11-06_Governance_Integrity.json)。哈希不证明作者或原始时间，索引不是版权/合规证书。

后续管理文档修订追加在同一 EVIDENCE_MANIFEST.json 的 revisions：保留初始 entries 和历史完整性记录，按修订顺序应用各文件的新哈希与差异；不得将历史哈希不再匹配当前文档误认成未记录源码变化。恢复时逐项核对最新适用修订，本状态入口仍只有 PROJECT_STATUS.md。

| 证据ID | 原件/入口 | 用途与证据层级 |
|---|---|---|
| E-USER | [用户摘录与会话记录](../Development/TASK_AND_SESSION_RECORD.md) | 原始可见消息局部摘录，本地ID；不是完整聊天或身份认证。 |
| E-REQ | [长期需求](../../PROJECT_REQUIREMENTS.md)、[当前状态](../../PROJECT_STATUS.md) | 需求/实现/验证分开；状态可更新，不替代原件。 |
| E-RESEARCH | [统一研究索引](../Research/RESEARCH_INDEX.md)、[GM报文索引](../Research/GM_CAN_Protocols/MESSAGE_INDEX.md)、[既有技术论证](../Development/DECISION_LOG.md) | 第二层知识入口，25个问题/59份既有文件；不替代本索引第三层原件，不把资料缺口写成已取证。 |
| E-P1 | [Phase1主报告](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md) | 研究/三轮复核/48计划/23FMEA；其中UNKNOWN按当时状态理解。 |
| E-P1-RAW | [原始归档映射](../Test_Evidence/Phase1_raw/ARCHIVE_MANIFEST.json) | 存活/tmp的原模型/失败/416基准/QA按字节保存；源码相同者复用D0文件；未重跑。原归档时间与执行时间分开。 |
| E-P1-BASE | [416原始基准](../Test_Evidence/Phase1_raw/BlueV8_Audit_Baseline_2026-11-05.json) | 字节SHA332c775754ac2e12e843b08859ec59a9329d3065dd37bb5ef227de180a40921d、规范清单SHAcfd5e80b0aad62adf665c909a64ac15c1f63e0b63210aa302fc0594afa032e8b，均与原报告吻合；不同于D0排除元数据415口径。 |
| E-UPSTREAM | [D0原始branch](../D0_evidence/QT6WIP_branch.json)/[tree](../D0_evidence/QT6WIP_tree.json)、[逐文件比较](../BlueV8_D0_Upstream_Comparison.json) | 固定commit内容来源；本地无Git元数据，不能推断祖先历史。 |
| E-D0 | [D0报告](../BlueV8_Phase2_D0.md)、[完整性](../BlueV8_D0_Integrity.json) | 研究与版本事实；保留SDK/Qt缺口。 |
| E-PEAK | [D0 PEAK索引](../BlueV8_D0_PEAK_Evidence.json) | 官方文档层，不是SDK原件或实物测试。 |
| E-D0-TEST | [D0结果](../BlueV8_D0_Queue_Test_Results.json)、[原始输入](../D0_tests/README.md) | 4个独立C++oracle×2构建，含缺陷复现，原子替身。 |
| E-D1-BASE | [基线manifest](../D1_baseline_b085b6f6379f/manifest.json)/[恢复说明](../D1_baseline_b085b6f6379f/README.md) | 415文件完整备份；复用，不覆盖或新建副本。 |
| E-D1-CODE | [D1补丁](../BlueV8_D1_Changes.patch)、[D1完整性](../BlueV8_D1_Integrity.json) | 代码/测试差异及422项最终内容身份，不是Git commit。 |
| E-D1-TEST | [D1原始结果](../BlueV8_D1_Test_Results.json)/[环境](../BlueV8_D1_Environment.json)、[报告](../BlueV8_Phase2_D1.md) | 42次通过+5预期失败，9Qt未执行；旧结果不改写。 |
| E-CONTRIB | [贡献账](CONTRIBUTION_LEDGER.md)/[决策](../Development/DECISION_LOG.md) | 需求→设计→决定→代码/差异→测试→版本；原创/权属待审。 |
| E-RIGHTS | [上游](UPSTREAM_PROVENANCE.md)、[第三方](THIRD_PARTY_COMPONENTS.md)、[合同清单](RIGHTS_AND_CONTRACTS_CHECKLIST.md) | 第三方、AI、人类和BlueV8增量区分；无真实合同。 |
| E-OFFICIAL | [官方来源登记](OFFICIAL_SOURCE_REGISTER.md) | 中美版权、EPA/CARB、Codex官网访问日期/条款/缺口；没有冒称保存原网页/PDF字节。 |
| E-CN | [中国登记计划](../Compliance/China_Copyright/SOFTWARE_REGISTRATION_PLAN.md) | 计划/待审，非申请包或证书。 |
| E-US | [美国登记计划](../Compliance/US_Copyright/COPYRIGHT_REGISTRATION_PLAN.md) | 改编/AI/交存/归属计划，不是资格判断。 |
| E-REG | [产品边界](../Compliance/EPA_CARB/PRODUCT_SCOPE.md)/[批准状态](../Compliance/EPA_CARB/APPROVAL_STATUS.md) | PC与OBD分开；无可核实批准或车辆试验。 |
| E-VERSION | [版本](../Product_Versions/PRODUCT_VERSION_REGISTER.md)/[构建身份](../Product_Versions/BUILD_PROVENANCE.md) | 未发布工程快照；临时测试产物哈希是本轮观察，不是历史运行前封存。 |
| E-GOV | [建立记录](../Development/GOVERNANCE_SETUP.md)/[会话接续](../Development/SESSION_HANDOFF.md) | 本轮文档与归档核验；新Codex会话自动加载未实测。 |

旧reports/BlueV8_Audit_2026-11-05/与历史ZIP已存在，按用户要求保留而未再次复制/删除。原/tmp引用通过E-P1-RAW映射到永久项目路径，旧报告字节保持不变。未取得的完整聊天、原生SDK、法律身份/合同、官方网页原件、实物/车辆/实验室证据仍是缺口。

大日志/受限附件未来仅索引ID、受控项目内路径、原始与脱敏哈希、权限、归档时间与关联run；未发生时不制造记录。后续新增证据先确认来源与版本，更新索引/manifest并保留真实修订历史，不能靠覆盖旧记录制造历史。
