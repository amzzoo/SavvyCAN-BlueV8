# BlueV8 长期需求与验收基线

维护方式：需求 ID 稳定；变更须记录来源、理由、人工决定及版本。当前依据本项目用户指令与 Phase 1/D0/D1 已存材料；不是一份已发布产品说明。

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
| R-PC | CONFIRMED：Windows x64 PC 产品，保留 SavvyCAN 分析/导入导出/过滤功能 | 上游功能存在；BlueV8 Windows 构建/兼容验收 TEST REQUIRED，安装包 PLANNED。 |
| R-API | CONFIRMED：新增 PCAN 后端直接接原生 PCAN-Basic，不以 Qt PeakCAN 插件作为新后端 | PLANNED；5.1.0 原生 SDK/ABI/许可仍 UNKNOWN；D0 文档证据不能代替 SDK 文件或设备测试。 |
| R-PASSIVE | CONFIRMED：采集模式 listen-only、fail-closed；参数不支持/设置或初始化失败时不得降级为主动模式 | PLANNED；需按 SDK 核对安全初始化/状态核验，软件能力边界也要拒绝 TX、主动诊断及回放；实物监听/ACK/错误行为 TEST REQUIRED。原分析/发送功能与采集模式的隔离设计待审。 |
| R-RAW | CONFIRMED：以原始字段可恢复保存为目标 | PLANNED；保存接收序号、设备/通道/Session、11/29-bit ID、帧类型、方向、字节长度、原始 DLC（可得时）、payload、FD/BRS/ESI/RTR/Error/Status、原始时间及状态码；不可得字段明确标注，不能从 CSV 反推硬件事实。无损承诺以实际硬件/API可提供字段和格式为界。 |
| R-THREAD | CONFIRMED：持续接收与独立 Writer，GUI 卡顿不停止原始存盘 | PLANNED；RawQueue、独立采集管理器等为 Phase 1 候选设计，类名/所有权/事件方案尚未批准实现。验收需实测阻塞 GUI 时采集、存盘和计数仍推进。 |
| R-CLOCK | CONFIRMED：SessionClock、硬件时间原值、会话单调时间、UTC 锚点及校准记录 | PLANNED；64 位换算、回绕/重连 generation、睡眠唤醒、多设备时域、误差预算 TEST REQUIRED。微秒单位不等于 1µs 精度；D0 的 PCAN-USB 约 42µs 是文档规格，不是本机实测。 |
| R-LOSS | CONFIRMED：硬件 Controller overrun、驱动 queue overrun、连接 LFQueue、RawQueue、Writer 队列分层监控 | LFQueue 索引损坏修复 IMPLEMENTED（D1，未完成 Qt 验收）；应用丢帧计数/Health PLANNED。PCAN 状态位不冒称精确硬件丢帧数，无法测出的数量为 UNKNOWN。 |
| R-HEALTH | CONFIRMED：独立 Health Log，显示连接/总线/队列/Writer/磁盘健康 | PLANNED；健康退化、已知丢失/未知缺口必须显式记录，不允许继续显示“可靠/无丢帧”。记录原码、时间域、级别、episode/累计统计及恢复事件；持续状态重复采样不等于多次硬件事件。 |
| R-MARKER | CONFIRMED：GUI/快捷键 Marker 与 CAN 会话时间关联；外部 USB HID 按钮、未来本地语音接口 | 上游 Marker/LogNotes 已有功能；BlueV8 时钟/立即持久化/按钮/语音 PLANNED。记录触发时刻、时间不确定度和 CAN 邻接，不把最后一帧时间冒称按键时间；语音当前仅接口研究。 |
| R-WRITER | CONFIRMED：连续记录、按规则分卷、磁盘异常、强制退出与断电恢复 | PLANNED；需验证写入/flush 错误传播、停止屏障、索引/校验/可恢复前缀、跨卷时间连续和失败可见性。QFile::flush 不直接等同断电 durable；保存格式兼容策略待审。 |
| R-COMPAT | CONFIRMED：保留已有分析与日志兼容 | D1 保留真正 replace 的销毁和 piSendFrame 返回语义；完整 Qt/GUI、CSV/native/Save Filtered Log 回归 TEST REQUIRED。新 raw 格式必须通过导出/适配证明兼容，不能只改扩展名。 |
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
