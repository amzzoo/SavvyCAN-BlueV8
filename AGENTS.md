# BlueV8 项目工作指令

## 接续与授权
- 新会话先读本文件和 PROJECT_STATUS.md 的 Checkpoint，再按任务读取 PROJECT_REQUIREMENTS.md 相关章节及 SESSION_HANDOFF.md 最新交接；研究任务通过 reports/Research/RESEARCH_INDEX.md 定位相关报告，避免加载全部历史。说明当前阶段与授权边界。
- 先检查现有文件、Git 状态和用户改动；无 Git 时使用已保存哈希清单，不把内容一致称为 Git clean。发现冲突先报告，不覆盖较新结果。
- 当前授权与停止点以 PROJECT_STATUS.md 和用户最新明确指令为准；没有明确授权不得进入下一批或下一阶段。阶段状态不长期硬编码到本文件。
- 多会话先在状态文件登记任务、负责人/会话标识和编辑范围；同一工作区禁止未经协调的重叠写入。标识不明填 UNKNOWN，不抢占或清除其他会话工作。

## GitHub API 远程修改（统一规则）
- 通用规则唯一维护位置：`codex/bluev8-dev-lite-20261107` 的 `AGENTS.md`；其他分支只同步本摘要，不独立修改通用规则。
- 纯 GitHub API 远程写入不使用本机共享锁；同一目标分支实行单写入者登记，其他会话只读等待。登记仅是协作约定，不是 GitHub 强制锁。
- 多文件修改必须采用 Blob → Tree → Commit → Update Ref：一个 Tree、一个 Commit、一次分支引用更新；Commit parent 必须是读取到的最新 HEAD，Update Ref 使用 `expected_sha` 校验且 `force=false`；禁止逐文件 Contents API 发布。
- HEAD/expected_sha 冲突、409/non-fast-forward 或回读不一致时立即停止，重新读取最新 HEAD 和文件内容，重新构建 Tree/Commit；禁止覆盖、Force Push 或盲目重试。
- 提交后回读分支 HEAD、Commit parent、目标文件内容和 SHA；确认成功后释放远程操作权。
- 不使用 GitHub Branch Protection 的 Lock branch 作为协作锁；当前连接没有仓库 Administration 写权限，无法自动加锁/解锁。

## 合法合规原则
- 所有研究、开发、测试、采购、合作及商业化活动遵守中国、美国及其他适用法律法规；尊重专利、商业秘密，并执行下文既有版权、开源协议、第三方 SDK 许可和软件分发限制。详细要求见 PROJECT_REQUIREMENTS.md 的 R-LEGAL。
- 涉及 CAN/OBD 主动通信、发动机控制、排放影响或实车安全的活动，实际执行前先完成适用的法律与技术风险评估，记录范围、证据、风险、措施和必要批准。
- 允许继续开展法规风险分析和合规替代方案研究；不得仅因研究对象可能有违规风险就停止正常合规分析。分析与实际执行的授权范围分别记录。

## 项目与技术边界
- BlueV8 基于 SavvyCAN，面向 Windows x64 CAN/OBD 分析与采集；新增后端采用原生 PEAK PCAN-Basic，保留原分析功能。
- 目标包括被动采集、独立接收/Writer、完整原始字段、时钟、Health Log、Marker、故障处理和自动测试；需求成立不等于代码已完成。
- 当前无实车，先用官方资料、软件模拟、硬件台架分级验证；不研究 Global B，不采用、研究或复现 Range 专利 Output Control 方案。
- 未知 CAN ID/信号/字段不得猜成事实。研究须保存原始报文、采集条件、解析假设、证据、可信度，以及周期、计数器、校验、唤醒、状态变化和跨车型差异。
- 区分官方资料、源码事实、工程推论、软件模拟与硬件实测。Fake API/原子替身不能称 PCAN/Qt 通过；计划不能写成结果；状态使用未执行/通过/失败/部分通过。
- 被动模式必须 fail-closed；不得静默丢帧后继续显示可靠采集。优先小改并保留旧功能；重大架构变更记录理由、替代方案及兼容性影响。

## 开发、测试与归档
- 修改前建立可恢复基线，不覆盖原始备份；优先自动回归。保存命令、工具版本、环境、原始结果、失败及重跑之间的关联。
- 按下列 Checkpoint 规则更新 PROJECT_STATUS.md；完整历史留在阶段报告与真实 Git 历史中。证据记录流程见 reports/Development/ENGINEERING_PROTOCOL.md。
- 项目材料统一在 ~/SavvyCAN-BlueV8/；正式报告在 reports/。不写 Documents，/tmp 仅临时使用，不制造无用 ZIP、重复报告或多份 final。
- 原始证据不被摘要替代、不删失败结果；修订标明实际时间、来源和哈希。文件名用稳定主题名；阶段记录用 YYYY-MM-DD_主题，不回填未知日期。

## 三层记忆与研究防重复
- PROJECT_STATUS.md 只记当前状态、Checkpoint、未完事项、下一步和证据/研究入口；不复制完整研究历史或原始数据。
- 研究开始前先查 reports/Research/RESEARCH_INDEX.md，按 Research ID、问题、版本/车型范围读取相关历史报告及 DECISION_LOG；已充分验证且适用范围未变、无新证据时直接复用，不重复同一研究。
- 官方版本、源码、车型、证据或前提变化时记录 Delta：旧/新基准、变化与证据、受影响结论及再研究理由；保留旧记录，必要时标 SUPERSEDED 并链接替代项，不静默覆盖。
- 重要结论关联可核查源码/版本/哈希、原始日志或官方来源；推断标明前提、限制及可信度。证据缺失/无权限为 UNKNOWN，不补造历史；公开资料不冒称实车数据。
- 重要技术论证复用 reports/Development/DECISION_LOG.md，保存问题、证据、可复核论据、备选/失败及排除原因、未验证项、推翻条件、接续入口；不要求模型内部推理，也不事后编造过程。
- 研究阶段结束更新统一研究索引及重要决策记录，状态只留入口；所有研究/开发/测试/商业化继续遵守既定合规原则，不另建同功能知识库或 Checkpoint。

## Checkpoint 与中断恢复
- 必须更新 PROJECT_STATUS.md：A. 每个重要开发里程碑完成后；B. 每次源码修改并完成测试后（如失败或阻碍也如实记录）；C. 出现重大故障、阻碍或未解决问题时；D. 任务结束或会话准备退出前。
- E. 能获知 Context 占用时，约 60% 检查状态、75% 在安全节点准备交接、85% 优先完成交接。这些是建议阈值，不保证能主动读取准确数值；不可读取时记录 UNKNOWN，以阶段节点和结束/退出触发。不得仅为阈值突然中断文件修改或测试，先到安全节点并记清仍在运行的操作。
- F. Context 自动压缩后，重新核对当前任务、批准范围、实际代码变更与测试/后台进程状态，继续仍获授权的未完成工作；不假定上次操作成功，不盲目重跑有破坏性或外部副作用的操作。
- Checkpoint 仅使用 PROJECT_STATUS.md，按其固定栏目记录时间/原因、已验证工作、实际测试和未执行项、文件变化、Git/哈希、问题、下一步/前置条件、禁做项、证据与交接。不能仅凭聊天宣布 PASS；证据不足为 UNKNOWN/待核验，运行中不称已完成。
- 这是会话工作流程，不是已部署的后台定时服务。恢复时按 SESSION_HANDOFF.md 检查真实文件/未提交改动、未完成测试和未记录变更；记录不符先说明差异，不覆盖较新结果。不得新建第二套 Checkpoint 文件。

## Git、许可与权属
- 保留 SavvyCAN 上游来源、真实历史、许可证和版权声明；区分上游、BlueV8 修改、新代码及第三方贡献。当前上游基准见 PROJECT_STATUS.md。
- 不伪造作者、开发日期或 Git 历史；小粒度提交并说明目的。提交/推送须在任务授权范围；首次 push、任何 force push、破坏性操作需用户明确确认。
- 提交前检查差异、许可证、敏感材料和 SDK 再分发权限；不得输出/提交 Token、密码、私钥。合同、个人资料和实验室商业资料不得默认上传。
- 保存需求→设计→人工决策→文件/差异/commit→测试→版本的证据链；记录 Codex 参与，不称 AI 内容均为人工原创，不以 commit 自动认定版权归属。
- 不虚构劳动关系、作者、转让或合同；分别核对中国/美国申请主体、作者和权属。根 MIT 不代表所有组件许可一致，详见 THIRD_PARTY_NOTICES.md 与 reports/IP_Evidence/。

## Git 备份协作锁
- 备份是否启用、首次 push 和定时安装的批准状态仍以 PROJECT_STATUS.md 及用户最新指令为准；存在脚本或 plist 不代表获准启用。
- 进行文件修改、测试或 Git 写入前，除状态登记外，使用 `python3 tools/bluev8_backup.py guard-acquire --owner 'Codex UNKNOWN'` 取得共享操作锁，保存返回的 token；完成安全交接后用 `guard-release --token <本会话token>` 释放。只读查看不必加锁。锁位于已忽略的 reports/Development/backup-runtime/operation.lock/。
- 已有锁时停止相关写入，不抢占；异常退出遗留锁由用户核实归属后处理，不自动按时间/PID删除。普通手工 Git/其他工具也须遵守同一协调规则。备份使用独立 ref 和临时索引，不能移动开发 HEAD 或暂存用户修改。

## 美国汽车合规
- PC 被动采集工具与最终 GM V8 AFM OBD 产品分开立项/归档；CAN 研究可通过索引关联。法规证据独立保存在 reports/Compliance/EPA_CARB/。
- 软件/台架测试不能冒称车辆排放试验；Reasonable Basis 不是 EPA 批准；CARB EO 仅按实际批准产品、配置和车型范围表述，未取得不得称认证。
- 正式测试对应确切 PCB/硬件、固件、构建配置/哈希、车型/年份/发动机/ECU 校准和条件；设计变更重新评估证据适用性。
- 软件著作权/版权不等于专利权、不等于排放合规批准。法律资料需官方来源、访问日期、条款和适用性缺口，不能推测为批准。

会话加载核验与只读接续示例：reports/Development/SESSION_HANDOFF.md。详细需求和状态按需读取，不每次加载全部档案。
