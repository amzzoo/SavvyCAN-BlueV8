# BlueV8 长期需求与验收基线

维护方式：需求 ID 稳定；变更须记录来源、理由、人工决定及版本。当前依据本项目用户指令与 Phase 1/D0/D1 已存材料；不是一份已发布产品说明。

## 当前MVP的最高产品目标（2026-11-10）

来源：用户2026-11-10明确要求“稳定持续存盘，出错尽量报告；除此之外的功能能不要就不要”，并明确普通CSV不用。理由：以原始采集可靠性为先，减少重复记录路径、组件和维护面。
本节是主工作区的当前产品约束，适用于所有开发worktree；分支旧副本及下方历史长期方案不能反向覆盖。具体任务授权、停止点仍由用户最新明确指令和主工作区[PROJECT_STATUS.md](PROJECT_STATUS.md)决定，本节不自动启动新开发或测试。

- **R-MVP-GOAL — CONFIRMED：首要目标是稳定、持续、可核对地保存原始报文；出现可观察的接收、写盘或关闭异常时尽可能发现并报告，保留已写入的部分文件。发生错误或无法确认完整性时，不得伪报完整、可靠或无丢帧。** 这是验收目标，不是“绝对不会出错”的现状承诺。
- **R-MVP-MIN — CONFIRMED：除此之外的功能能不要就不要。** 只保留或新增直接支撑上述目标的最小必要能力，优先复用已有SDK、接口和工具；不因旧功能存在、泛化风险或长期候选清单而默认必须保留、另建系统或持续扩测。最小化不取消被动安全、错误可见性、必要数据保护及受影响路径验证。
- **R-MVP-TRACE — CONFIRMED：当前主记录使用官方PCAN Trace（.trc）。** 接收持续调用CAN_Read，官方Trace不依赖应用显示队列；显示缺帧独立提示，不等同Trace缺帧，也不证明Trace完整。没有已证明缺口及明确任务授权，不增加自定义Writer、RawQueue、第二套记录格式或冗余双写链路。
- **R-MVP-CSV — CONFIRMED：普通CSV在当前采集流程及主链路持续验证中不启用、不双写，不作为后续优化目标或必需测试负载。** 既有CSV/分析等遗留能力不因此成为当前产品必须项；是否隐藏、裁剪或移除由后续最小必要变更处理，本次需求归档不启动大范围删除。仅当真实问题影响主采集/安全，或用户另有明确需求时，才进入相关修复/兼容验证；不为CSV支线单独扩建架构或测试矩阵。
- **R-MVP-SUPPORT — CONFIRMED：已批准的辅助能力是最小连接配置、真实开始/停止、实际状态与文件位置，以及轻量场景标签。** 场景默认巡航，含怠速/加速/减速和直接输入自定义文字（#16 起不限长度，维护者 2026-12-09；文件名超出实际长度上限时只缩短其中的 Vehicle State，session.json 保留全文），采集中固定并随会话保存；确认Trace OFF且设备释放后附加到文件名，保留分卷号/内容，不覆盖原文件。辅助能力服从主存盘目标，不据此扩展分析、过滤、复杂时钟/Marker/Health/恢复系统；具体故障是否停止/阻止采集须按主记录与被动安全风险区分，不能仅因其属于附加功能就盲目放行或停机。

下表R-RAW/R-CLOCK/R-LOSS/R-HEALTH/R-MARKER/R-WRITER等保留历史目标与候选，不是当前MVP的自动待办；组件名不是强制实现方案。需求归档不改变既有实现/测试事实，原生设备与Trace实际写盘/关闭/完整性证据不足时继续标明未验收。

## Issue #4 独立主动 CAN 收发（2026-12-06）

维护者通过 [Issue #4](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4) 明确批准独立主动收发能力。采集继续严格只听；已批准的主动模式通过 AFM 面板每次显式进入，与采集互斥，正常关闭须确认设备释放（2026-12-09 #4 7537201658：AFM 面板的 ACTIVE 台架已删，主动发送只走 PCAN 发送会话）。软件验证覆盖标准帧、扩展帧、停止、断开及采集回归。实物验收使用独立接收节点核对隔离非车辆台架报文、故障和停止后的总线行为。车辆诊断须另行确认授权、车辆、报文范围及风险措施。

## Issue #4 AFM 实车主动通信（2026-12-08）

**R-AFM-VEHICLE — CONFIRMED**（来源 [#4 7514459651](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7514459651)，维护者经 ChatGPT 转达）：AFM 实车主动通信是独立产品需求，不是只读诊断，也不是 Shadow；隔离台架发送完成不能代替它。经授权、风险评估及合规审查通过的 AFM 实车试验纳入正式需求和验收计划。复用现有 AFM 逻辑引擎、PCAN 收发、签名、会话互斥及停止保护；先完成离线/台架验证和车辆试验安全方案。保留默认被动、故障停止、显式授权；未经验证的发动机/排放控制逻辑不得用于车辆或公开道路，不得绕过排放控制。软件开发授权、实车试验授权与合规证据分开记录。

实现 PLANNED（未开始）；台架验收 NOT RUN；实车试验 NOT RUN、无试验授权；合规证据无。差距、最小方案与实车前置条件（G 门）见 [AFM_VEHICLE_TRIAL_GATES](reports/Compliance/EPA_CARB/AFM_VEHICLE_TRIAL_GATES.md)。待批准事项：车型/车辆、逻辑包版本、试验环境与条件，均 UNKNOWN。

## 长期需求与当前MVP的适用边界

本文件是长期需求与验收基线，不是当前任务清单，也不自动授权实现。当前任务范围由用户最新明确指令及主工作区PROJECT_STATUS的批准范围决定；未批准的长期项保留为路线图，不能因其列为CONFIRMED/TEST REQUIRED就补做、阻塞无关增量或启动完整回归。

用户2026-11-07重申的D2最小方案：Windows x64、原生PCAN-Basic、PCAN-USB单通道Classic CAN、监听fail-closed、既有队列/原始显示与displayDroppedFrames、官方Trace1.1（100µs文件分辨率、独立会话目录、可分卷）及简单events.txt、最小错误保护/发送拒绝、必要TRC1.1导入和实际分层验证。以已批准任务处理具体改动，不在本文件扩展功能。该范围声明不改变既有源码/测试/硬件验收状态。

自定义Writer、RawQueue、完整SessionClock/Health/Marker系统、过滤/分析/DBC、主动诊断、复杂恢复、TRC3.0、安装发布或其他后续批次均不因长期需求自动进入D2；现有功能照常保留。新增这些任务须另有明确授权。SDK/被动安全/证据真实性等适用约束继续执行，Mac/Fake通过不替代Windows或实机。

## 证据状态

CONFIRMED = 用户确认的目标/约束；IMPLEMENTED = 已有代码或文档，验收可仍未完成；PLANNED = 已规划未实现；UNKNOWN = 缺证据或未决定；TEST REQUIRED = 仍需相应测试。需求状态、实现状态和验证状态分列，不能以“确认需求”代替“实现通过”。事实另使用 FACT / INFERENCE，结果使用 NOT RUN / PASS / FAIL / PARTIAL。

## 长期合法合规要求

R-LEGAL — CONFIRMED：研究、开发、测试、采购、合作及商业化均遵守中国、美国及其他适用法律法规；尊重专利、版权、商业秘密、开源协议、第三方 SDK 许可及软件分发限制。既有上游/贡献/AI与人类决策/合同权属规则继续按 AGENTS.md、R-IP 及 IP_Evidence 执行，不将上游代码列作 BlueV8 原创。

CAN/OBD 主动通信、发动机控制、排放影响与实车安全活动在执行前先进行适用的法律和技术风险评估，明确产品/车辆/版本、证据缺口、风险措施及必要授权。允许法规风险和合规替代方案研究，不因对象存在潜在违规风险而停止正常合规分析；实际执行另受评估结果与任务授权约束。

实现/验证状态：本要求作为管理规范已写入，具体产品合法性、许可完备性、车辆安全与法规符合性仍 UNKNOWN / TEST REQUIRED；不改变 R-GM 的排除范围或 R-IP/R-REG 的独立工作流，也不构成版权登记、实验室结果或监管批准。本轮没有新增此类结果。

管理验收：按AGENTS.md的任务批次、重大阻碍/安全问题及交接条件更新唯一PROJECT_STATUS.md；不逐个小动作反复改写，占用率不可读为UNKNOWN。恢复与自动压缩后以实际文件、差异和原始结果核对，不能仅凭聊天认定完成。固定状态栏目及恢复步骤见 [SESSION_HANDOFF.md](reports/Development/SESSION_HANDOFF.md)，不建立第二套 Checkpoint。

## 三层记忆与研究复用

R-MEMORY — CONFIRMED：PROJECT_STATUS仅当前状态/Checkpoint/未完/下一步及链接；统一[研究索引](reports/Research/RESEARCH_INDEX.md)定位第二层的现有报告、技术论证/备选/失败/不确定性；第三层继续复用原始源码、官方资料、日志和哈希证据，不迁移或整套复制。

研究前按Research ID与适用版本/车型查旧结论；充分验证、前提未变且无新证据则复用。有Delta才重开受影响问题，保留旧基准/理由/证据和替代链接。按批次仅在新增研究Delta或重要决定时更新对应索引/决策记录；无相关变化不连带重写，无证据的推断/无访问权限标UNKNOWN。索引状态CONFIRMED/PARTIAL/UNKNOWN/SUPERSEDED描述限定结论，不代表代码已实现或测试全通过。

GM报文使用[同一主题索引](reports/Research/GM_CAN_Protocols/MESSAGE_INDEX.md)，仅限经批准的GM V8具体目标；当前具体平台及报文仍UNKNOWN，不研究Global B。保存字段/周期/计数校验/状态关联/跨车型冲突及原始来源，公开资料和假设不能成为实车结论。管理索引已建立不等于取得设备、车辆或批准。

## 产品边界

| ID | 确认的需求与验收目标 | 实现及验证现状 |
|---|---|---|
| R-PC | CONFIRMED：Windows x64被动原始报文采集工具，以R-MVP-GOAL的持续可靠存盘为首要目标 | 上游分析/导入导出/过滤功能存在，不自动成为当前MVP必须项；是否裁剪按后续具体任务确定。Windows兼容与安装发布的历史验收项不因此冒称完成。 |
| R-API | CONFIRMED：新增 PCAN 后端直接接原生 PCAN-Basic，不以 Qt PeakCAN 插件作为新后端 | PLANNED；5.1.0 原生 SDK/ABI/许可仍 UNKNOWN；D0 文档证据不能代替 SDK 文件或设备测试。 |
| R-PASSIVE | CONFIRMED：采集模式 listen-only、fail-closed；参数不支持/设置或初始化失败时不得降级为主动模式 | PLANNED；需按 SDK 核对安全初始化/状态核验，软件能力边界也要拒绝 TX、主动诊断及回放；实物监听/ACK/错误行为 TEST REQUIRED。原分析/发送功能与采集模式的隔离设计待审。 |
| R-RAW | CONFIRMED：以原始字段可恢复保存为目标 | PLANNED；保存接收序号、设备/通道/Session、11/29-bit ID、帧类型、方向、字节长度、原始 DLC（可得时）、payload、FD/BRS/ESI/RTR/Error/Status、原始时间及状态码；不可得字段明确标注，不能从 CSV 反推硬件事实。无损承诺以实际硬件/API可提供字段和格式为界。 |
| R-THREAD | CONFIRMED：持续接收，GUI卡顿不停止原始记录 | 目标验收仍需实际证据；独立Writer、RawQueue及完整采集管理器是Phase 1历史候选，非当前MVP必需架构。当前依R-MVP-TRACE复用官方Trace；验证GUI停顿时主接收/记录路径不被显示队列阻断，Fake不替代原生写盘证据。 |
| R-CLOCK | CONFIRMED：SessionClock、硬件时间原值、会话单调时间、UTC 锚点及校准记录 | PLANNED；64 位换算、回绕/重连 generation、睡眠唤醒、多设备时域、误差预算 TEST REQUIRED。微秒单位不等于 1µs 精度；D0 的 PCAN-USB 约 42µs 是文档规格，不是本机实测。 |
| R-LOSS | CONFIRMED：硬件 Controller overrun、驱动 queue overrun、连接 LFQueue、RawQueue、Writer 队列分层监控 | LFQueue 索引损坏修复 IMPLEMENTED（D1，未完成 Qt 验收）；应用丢帧计数/Health PLANNED。PCAN 状态位不冒称精确硬件丢帧数，无法测出的数量为 UNKNOWN。 |
| R-HEALTH | CONFIRMED：独立 Health Log，显示连接/总线/队列/Writer/磁盘健康 | PLANNED；健康退化、已知丢失/未知缺口必须显式记录，不允许继续显示“可靠/无丢帧”。记录原码、时间域、级别、episode/累计统计及恢复事件；持续状态重复采样不等于多次硬件事件。 |
| R-MARKER | CONFIRMED：GUI/快捷键 Marker 与 CAN 会话时间关联；外部 USB HID 按钮、未来本地语音接口 | 上游 Marker/LogNotes 已有功能；BlueV8 时钟/立即持久化/按钮/语音 PLANNED。记录触发时刻、时间不确定度和 CAN 邻接，不把最后一帧时间冒称按键时间；语音当前仅接口研究。 |
| R-WRITER | CONFIRMED：连续记录、按规则分卷、磁盘异常、强制退出与断电恢复 | PLANNED；需验证写入/flush 错误传播、停止屏障、索引/校验/可恢复前缀、跨卷时间连续和失败可见性。QFile::flush 不直接等同断电 durable；保存格式兼容策略待审。 |
| R-COMPAT | CONFIRMED：实际使用路径所需的格式与行为兼容，遵循R-MVP-MIN/CSV | D1真正replace的销毁和piSendFrame返回语义保留。原完整Qt/GUI、CSV/native/Save Filtered Log清单仍是历史TEST REQUIRED，不是每批强制回归；按实际受影响路径或已批准阶段验收触发，并复用有效证据。新raw格式若获批准，仍须证明导出/适配兼容。 |
| R-RELEASE | CONFIRMED：GitHub Actions Windows x64 构建、部署、安装和升级 | PLANNED；Qt/MSVC/依赖锁定、windeployqt、DLL/驱动缺失诊断、Inno Setup、升级保护日志/配置、SHA-256、commit/tree/构建关联 TEST REQUIRED。PCAN DLL/.lib 再分发 UNKNOWN。 |
| R-TEST | CONFIRMED：连接/接收/耐久/故障/Marker/兼容测试并保留证据 | Phase 1 48 条矩阵为计划；D1 14 项独立 C++ 用例×3构建=42 次修复版 PASS，5 次基线预期失败；9 项真实 Qt NOT RUN。不可互相替代。 |
| R-CAN-RESEARCH | CONFIRMED：未知 CAN 数据证据化研究 | 每组研究保存原始日志哈希、硬件/接线/终端电阻/波特率/采集模式、车型/状态、假设与置信度；周期、计数器、校验、唤醒、状态变化、跨车型差异分别建结论。无数据时字段为 UNKNOWN。 |
| R-GM | CONFIRMED：长期 GM V8 AFM OBD 产品研究边界 | 具体品牌/车型/平台/年份/发动机/RPO/ECU/CAL ID/CVN/固件和覆盖均 UNKNOWN；不得把“GM V8”当兼容性声明。当前无实车，不研究 Global B，不研究/复现 Range 专利 Output Control。 |
| R-IP | CONFIRMED：中美软件版权证据与真实贡献区分 | 管理档案 IMPLEMENTED；申请人/人类作者/劳动合同/权利链及可登记原创性 UNKNOWN。PCAN/Writer 等未来目标不能列作已完成原创功能。 |
| R-REG | CONFIRMED：最终 OBD 产品 EPA/CARB 合规独立评估 | 仅资料和计划；未测试、未申报、无批准证据。PC 采集工具与最终 OBD 产品不得混同；正式测试须锁定实物/固件/配置与车型。 |

## 验收门与性能指标

1. D1 第一批：源码与基线差异已存在，独立 C++ sanitizer 回归已通过；真实 Qt 核心 9 项、完整窗口上下移/删除/关闭仍 TEST REQUIRED。无用户复核不得自动扩批。
2. 接收范围：125/250/500 kbps、1 Mbps；Standard/Extended/RTR/Error/Status、不同负载及组合状态，具体硬件能力依 SDK/实物确认。1 Mbps 不是每秒 100 万帧。
3. 耐久：10 分钟、1/4/8/24 小时分级；CPU/内存/队列高水位/接收和持久化序号/磁盘增长/丢失与时间漂移均保存。目标零未说明缺口；若发生丢失必须退化并报告，不能仅以程序没崩溃判 PASS。
4. 故障：驱动/软件队列满、短写/满盘/拔盘、USB 拔插、bus-off/被占用、睡眠唤醒、强制终止/截断恢复、分卷与 Marker。每例记录目的、环境、步骤、期望、实际、判定及设备/车辆需求。
5. 性能数值未锁定：PC 硬件/Windows/Qt/驱动版本、目标总线数量、最坏帧率、允许 GUI 延迟、Writer 缓冲、可接受恢复尾损和校准误差均 UNKNOWN。由目标硬件与台架测量后批准，不以单一百万整数 SPSC 替代车辆性能指标。
6. 版本发布门：真实 Qt/Windows 回归、依赖/许可证/SDK 许可、敏感资料检查、原始证据完整、用户批准；OBD 上车/销售合规门另行审查，软件版本发布不等于车辆合规。

## 需求追溯

- Phase 1 架构/48 条计划/23 项 FMEA：[审计报告](reports/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)，均按当时证据层级理解。
- D0 版本/官方文档/SDK 缺口：[阶段报告](reports/BlueV8_Phase2_D0.md)、[上游比较](reports/BlueV8_D0_Upstream_Comparison.json)、[PEAK 索引](reports/BlueV8_D0_PEAK_Evidence.json)。D0 写“D1未开始”是历史状态。
- D1 实施/测试：[阶段报告](reports/BlueV8_Phase2_D1.md)、[原始运行结果](reports/BlueV8_D1_Test_Results.json)、[完整性](reports/BlueV8_D1_Integrity.json)。仅两项缺陷实现，不是 Phase 1 架构落地。
- 贡献逐项关联：[贡献账本](reports/IP_Evidence/CONTRIBUTION_LEDGER.md)；当前状态：[PROJECT_STATUS.md](PROJECT_STATUS.md)。
