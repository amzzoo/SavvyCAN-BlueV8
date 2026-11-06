# BlueV8 变更记录

日期表示可查阶段记录，不由此认定软件开发完成/首次发表或登记资格。无Git时链接真实补丁/哈希，不编造提交。

## 未发布 · D1第一批 · 2026-11-06

- 连接上下移改用不销毁对象的移动通道；真正replace语义保留。
- LFQueue满/空/禁用边界保护及停止状态resize复位；sendFrame仅成功取得槽后提交回显，仍保留底层发送。
- 7生产文件+57/-21行、7新增测试文件。14项独立C++在3种sanitizer构建42次通过，5次原始基线预期失败；9项真实Qt未执行。不是Windows/PCAN实物通过。
- [D1报告](reports/BlueV8_Phase2_D1.md)、[补丁](reports/BlueV8_D1_Changes.patch)、[结果](reports/BlueV8_D1_Test_Results.json)。commit/tag/正式产品版本：N/A。

## D0研究 · 2026-11-06

- 固定上游415文件/tree；PEAK官方文档证据；CLT独立C++两构建运行，含缺陷复现。
- 原生SDK文件/ABI/许可和Qt/硬件验证未完成。见[D0报告](reports/BlueV8_Phase2_D0.md)。

## Phase1历史

文件名标签2026-11-05；精确原事件时间未全面核实。完成源码研究、三轮复核、48条未来矩阵与23项FMEA；未实施生产修复。见[原审计](reports/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)。

## 工程与证据体系 · 2026-11-06

新增AGENTS、需求/状态、贡献与上游/许可/中美版权/EPA-CARB/版本/测试档案；归档存活的Phase1原始记录，复用相同文件。本轮仅文档和档案，没有重跑D1、修改源码、提交或发布。见[治理记录](reports/Development/GOVERNANCE_SETUP.md)。


## 长期规范补充与 Checkpoint · 2026-11-06

补充全活动合法合规原则、专利/商业秘密及主动通信等风险预评估、继续正常法规/替代方案分析；已有上游/权属/分档/排除范围保留。AGENTS新增A–F状态触发，Context阈值仅建议，不中断未到安全节点的工作；PROJECT_STATUS固定栏目，SESSION_HANDOFF补中断/压缩恢复。沿用现有9项管理文件，无新Checkpoint文件、代码变更、产品测试或Git写入。详细修订见GOVERNANCE_SETUP后续记录及EVIDENCE_MANIFEST revisions。


## 三层记忆与研究防重复 · 2026-11-06

新增统一Research索引及GM主题索引两文件；4组25个研究问题引用59份去重既有文件，原报告/原始资料未迁移或复制。复用原DECISION_LOG补5项工程论证、Delta/反证/接续入口；AGENTS增加研究前查询、防重复和三层分工。GM无具体批准平台或可归属原报文，实际记录0。仅管理整理，不重跑D1、不改代码、不进入D2；证据缺口及临时产物如实登记。

## 2026-11-06T14:34:00+08:00 — Git与备份准备（未push/未启用）

新增真实历史恢复准备脚本、独立ref/临时index的禁用备份工具、共享锁、文件审核规则、21项本地安全测试及09:00/21:00 plist草案。实际.git初始化/本机GitHub连接受执行器权限与DNS限制，未配置成功身份/remotes、未commit/push、未安装launchd。D1源码/原测试及研究档案保持；本轮.gitignore是对历史D1清单的明确增量。详见reports/Development/GIT_BACKUP_PLAN.md；Codex参与，非产品验收或人工审核通过证明。
