# 产品与工程快照版本登记

当前没有BlueV8正式发布版本、安装包或固件。内部阶段ID不是公开产品版本号；不改上游版本字段制造发布历史。

| ID | 时间证据/产品 | 源码身份 | 构建/验证状态 |
|---|---|---|---|
| UP-B085 | D0于2026-11-06核验；SavvyCAN上游 | commit b085b6f6379f69052a66c6e2d2db6f6cd46af249；tree 0dbf466f2a11e1c701da683a9fbf13aaa78e641d；415文件规范SHA a3bf362744c751bfefe8b6bfe9414dbc6d3c8d91d29a1f8ac270c0f32b6215d8 | 上游VERSION242/CMake1.0不当BlueV8版本；本地非Git。 |
| D1-batch1-unreleased | D1报告2026-11-06；BV-PC工程快照，非发布 | 422文件规范SHA 6ce4bb818aa53004cc88d91ec93b8ce6b14d2cb23cdf61b5d113fdd5179491be；完整清单见D1完整性 | 42独立C++通过+5预期失败；9Qt及Windows应用未构建；tag/BlueV8 commit N/A。 |
| BV-OBD（待建版本） | 仅产品目标 | PCB/硬件/固件/源码/配置 UNKNOWN | 无构建、无实物、无车辆测试。 |

未来正式记录模板：产品版本/名称、真实commit/tree/tag、源码/构建脚本/依赖/产物SHA-256、工具链/工作流run、硬件固件矩阵、变更/风险、测试及审查、实际完成/发布/首次发表事实、许可与覆盖、批准人。版本升级/回滚保护用户日志与配置；未验收不得标正式发布。

本轮管理文档的哈希由[治理完整性](../Development/2026-11-06_Governance_Integrity.json)及[证据清单](../IP_Evidence/EVIDENCE_MANIFEST.json)登记，不改变D1代码快照身份。
