# 技术与管理决策账

建档日期2026-11-06；历史决定从已有材料回填，原始精确决定时间未知时保留UNKNOWN。

| ID | 问题/决定 | 依据与批准 | 影响/未决 |
|---|---|---|---|
| DEC-BASE | 固定上游b085b6f6379f69052a66c6e2d2db6f6cd46af249，不用浮动QT6WIP充当版本 | D0报告/上游比较；U-D1-001 | 仅内容身份，本地无Git历史。 |
| DEC-D1-A | 连接排序走move接口；真正replace仍销毁 | D1报告§2；用户授权范围，具体实现由Codex执行 | 保留对象/计数/现有Bus规则，Qt/窗口验收未完成。 |
| DEC-D1-B | 满/空/禁用索引保护；sendFrame仅取得槽后commit，仍调用piSendFrame | D1报告§3；用户授权范围 | 不重写队列，不新增计数；并发flush仍有风险。 |
| DEC-GOV | 根AGENTS精简，状态/需求/详细证据分离；全部成果在项目内 | U-GOV-001 | 非所有档案自动注入，跨新会话加载仍待测试。 |
| DEC-IP | 区分上游、BlueV8增量、AI、人类表达及第三方；不预判可登记性 | 当前用户指令/官方来源 | 申请主体/合同/原创性审查待人工。 |
| DEC-REG | PC采集软件与最终AFM OBD产品分档，软件测试不作排放证据 | 当前用户指令；EPA/CARB官方资料 | 车型/实物/测试路线均待确认。 |
| DEC-GIT | 本轮不init/clone/commit/push，先留安全迁移方案 | 当前用户指令；rev-parse exit128 | origin/upstream尚未配置，首次push须批准。 |

| DEC-MEMORY | 状态→统一Research索引→既有证据的三层接续；原报告留原位 | 本轮用户研究防重复任务；索引与字段已建立 | 25问题/59既有文件；GM实际报文0；无新代码/实测结论。 |

后续模板（待填写，非已决定）：ID；需求/原问题；候选方案；证据及反例；用户批准原件；兼容性；受影响文件/版本/测试；决定与风险；实际时间/记录人；更正链接。


## 长期研究复用与技术论证定位（2026-11-06T12:52:00+08:00）

本节在本轮依据已存Phase1/D0/D1归纳，不声称这些段落在原阶段已存在；不重建完整聊天或模型内部推理。工程论据、前提与限制供复核，原报告/源码/实际失败输出仍是依据。统一入口为[RESEARCH_INDEX](../Research/RESEARCH_INDEX.md)，新Delta继续追加此处/对应研究记录，不新设平行决策库。

### R-ARCH-02：连接排序所有权

1. 问题/目的：排序调用销毁型replace，可能损坏连接对象，需保留身份/线程及真正替换语义。
2. 可复核证据：[原始manager](../D1_baseline_b085b6f6379f/source/connections/canconmanager.cpp)的replace显式delete；[D1 §2](../BlueV8_Phase2_D1.md)区分源码/推断；[原始JSON](../BlueV8_D1_Test_Results.json)记录基线heap-use-after-free与修复版结果。
3. 论据/前提：若两次replace及析构返回、无重入改表，列表可保留已删除指针；Qt观察者可能更早触发访问。新move仅重排原始指针、保持映射是源码事实；真实QObject行为未测。
4. 备选：[D0 §5.1](../BlueV8_Phase2_D0.md)提出独立move/swap通道；D1采用move并保留replace。没有swap性能比较或彻底所有权重构的历史测试，不补造。
5. 已失败/排除：原两次replace路径的C++替身负对照实际触发UAF；不是“Qt已复现”。把replace全改成不销毁会改变真正替换语义，未采用，也未作独立运行试验。
6. 未验证：9项真实Qt、完整窗口/退出、重入与设备线程关闭。
7. 可能推翻推断：真实Qt/观察者/所有权改变后仍有误析构、失效选择或线程问题；此时保留旧结果并记录新范围，不抹掉原源码事实。
8. 接续：从既有unit_tests/d1真实Qt目标及D1剩余风险开始，依授权和现成依赖执行；无需重审已确认的显式delete事实。

### R-ARCH-03：LFQueue与合法commit

1. 问题/目的：get失败仍queue会推进索引，满队列表观为空；需修正边界并保留底层发送返回。
2. 证据：[队列头](../../utils/lfqueue.h)、[基础发送](../../connections/canconnection.cpp)、[D0原始输出](../BlueV8_D0_Queue_Test_Results.json)、[D1输入](../../unit_tests/d1/standalone.cpp)/[原始结果](../BlueV8_D1_Test_Results.json)。
3. 论据/前提：N槽保留一空槽，容量N−1；只在get成功写槽后commit。满保护不是预约协议，消费者释放位置后无条件commit仍可能发布未写槽；D1受控交错专门检验这一点。前提是停止状态resize/flush及SPSC契约。
4. 备选：仅改发送点或仅加满队列保护都不能替代完整调用契约；当前两处小修，不引入新队列/多生产者/锁。没有宣称比较过新队列库的实测性能。
5. 失败：原误提交/空消费/模零在基线有逻辑或sanitizer失败；flush交错读旧槽在D0可复现，是仍未解决的问题，不能把D1满保护解释成并发flush已安全。
6. 未验证：Qt原子与CommFrame负载、并发flush/resize/退出、无丢帧计数与硬件负载。
7. 推翻条件：真实Qt反例、协议变为多生产者/重入、或新增测量显示顺序/生命周期问题；届时重开相应合同/实现，不重跑旧实验冒充新验收。
8. 接续：D1真实Qt目标与单独flush同步设计；参考R-DES-03的测试层级，不以百万整数交换当1Mbps/24h结果。

### R-PCAN-04：事件接收与单owner

1. 问题/目的：持续接收、GUI独立、可关闭/重连，避免事件丢唤醒或多个reader消费同一通道。
2. 证据：[D0 §3.3](../BlueV8_Phase2_D0.md)、[Phase1 §6.4](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)、[PEAK来源索引](../BlueV8_D0_PEAK_Evidence.json)。它们不是已下载SDK/原PDF字节。
3. 论据/前提：通知不是帧计数，需读至empty；若预算分批，队列未空要显式续排。单worker/event方案依赖匹配SDK/HANDLE/Qt语义，尚未运行验证。
4. 备选：固定轮询、PCAN_RECEIVE_EVENT+Windows Event、QWinEventNotifier或独立等待循环；原生新后端不用Qt PeakCAN是用户约束，非插件已在台架失败的结论。
5. 失败/排除：原SDK下载/头文件访问受工具/DNS/MIME限制，见D0 §2；这不是API或硬件失败。没有事件方案或轮询性能失败的实际记录，不能补造。
6. 未验证：native ABI/参数buffer、真实事件竞态、Uninitialize/CloseHandle时序、热插拔/睡眠。
7. 推翻条件：官方更正/新版SDK或真实驱动行为不符合既有前提、Qt notifier生命周期有反例。
8. 接续：先补匹配SDK及许可原件，再按批准阶段实现薄wrapper/确定性fake和真实台架；本轮不开发或下载。

### R-DES-01：GUI卡顿下的独立存盘

1. 问题/目的：现有连续日志由GUI/Manager供数，UI/磁盘慢可能积压或丢失且写错不传播。
2. 证据：[Phase1 §4/§9](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)、[mainwindow](../../mainwindow.cpp)、[framefileio](../../framefileio.cpp)。
3. 论据/前提：仅把QFile移线程而仍等GUI供帧，不能保证GUI卡顿时原始路径推进；接收处分流RawQueue→Writer是候选必要隔离。有限队列不能保证无限磁盘停顿下无损，故须真实计数/故障状态。
4. 备选：A复用Continuous，B接收处分流RawQueue+Writer，C采集Session管理器内部采用B。原报告比较改动/兼容性/生命周期，倾向C，并非已实现/已实测。
5. 排除/失败：A不适合作可靠原始主路径是工程判断，非本轮新压力结果；现有源码忽略写返回是事实，满盘/拔盘实际失败尚未注入。不宣称C已通过。
6. 未验证：队列容量/最坏帧率、写盘错误、停止屏障、分卷、断电/坏尾恢复、内存/24h。
7. 推翻条件：新约束/测量改变成本或吞吐，原始入口仍受GUI门控，或故障试验显示推荐协议不能满足验收。
8. 接续：从既有ABC论证/48条矩阵和FMEA选获准里程碑，先锁指标及单owner生命周期；不从重新泛查logger开始。

### R-DES-02：SessionClock、原始时间和Marker

1. 问题/目的：只读microSeconds丢秒、读取时刻替硬件时间、Marker取最新帧可能偏离触发时刻。
2. 证据：[Phase1 §3/§4.1/§5/§7](../BlueV8_SavvyCAN_Local_Audit_2026-11-05.md)、[CommFrame](../../can_structs.h)、[LogNotes](../../lognotes.cpp)、[模型原始结果](../Test_Evidence/Phase1_raw/BlueV8_Semantic_Test_Results.json)、D0 §3.5官方资料归纳。
3. 论据/前提：保留原字段及有版本的硬件/API→session映射；触发时刻与最近CAN序号关联，而非伪称最近帧等于按键时间。微秒单位不等于硬件1µs精度，约42µs为候选设备文档规格。
4. 备选：只用host读取时刻、直接覆盖原时间、保留原时间+session/UTC锚点；原报告推荐保留原值和独立marker journal并导出兼容LogNotes，仍为设计。
5. 失败/排除：秒字段/CSV早期时间替换的语义模型已复现；不是Qt loader完整回归。只用最新帧时间不符合精确触发需求是工程判断，没有外部按钮/语音误差实测。
6. 未验证：目标实物漂移/量化、睡眠/重连、校准误差、Marker journal/分卷/掉电恢复。
7. 推翻条件：原始API时域或设备实测与假设不同、校准误差超预算、持久化/兼容性试验反例。
8. 接续：从R-PCAN-05、R-ARCH-05/07及既有时钟/journal方案出发，锁误差和版本后进入获准开发；不把未来方案计入现有代码。

### Delta维护约定

后续真实新增证据/源码/版本/车型改变：记录Research ID、实际时间、旧/新基准、变化来源与哈希、前提/结论影响、保留/修正/SUPERSEDED关系、复测或接续入口。无新证据不重新执行已完成研究。本节只补充论证定位，不替代原始报告或把不可得的内部推理/历史对话补写出来。

## R-DES-05 / U-LICENSE-004：私有源码归档与产品发行审查分开（2026-11-06T19:24:31.875611+08:00）

- 问题：上轮把组件发行许可缺口笼统阻断首次私有Git归档。Delta前提是两端真实历史已可查询，用户本轮要求逐项实际许可/来源核对，不能把继承内容当BlueV8新问题。
- 可核证据：输入tree65bc6a81的511blob清单；固定基准407原样、8已知修改、95新增及origin1；QCP引入与Wireshark切换commit、QMQTT及Qt复制引入commit；官方Wireshark头、QMQTT同样的双许可/BSD结构、Qt5.15.2/6.9.0公开许可与比较块、原README六图标署名、Noun通用CC-BY条款。原始结果/哈希和失败记录见license-review-004，逐文件结果见IP_Evidence/THIRD_PARTY_FILE_REVIEW.json。
- 结论：保留原文件/历史、MIT和各组件版权/条款，并补GPL/LGPL全文、Qt/图标notice后，未发现当前私有源码/研发证据归档的确定禁止项，可以准备明确小commit方案；不以private自动豁免授权，不宣布整个包MIT或二进制发行许可齐全。QMQTT差异由官方相同结构支持，不能只因双许可说明不同就认定不能复制。
- 最小处理：只新增四个LICENSES文件及逐文件审查证据、修订notice与管理文档；不改生产/原测试，不删除/替换不明资源，不虚构商业Qt/QCP合同、图标付费凭证或作者。
- 未完全确认：Qt最初复制版本；Noun具体历史单项页/三signal作者映射；8个toolbar独立来源；图像/数据库完整权利链。原路径与建议逐项保留。3个上游VIN样式fixture和2个用户聊天链接证据仅以本次私人源码/证据用途保留，不宣称虚构/匿名。公开副本或对外数据销售另审。
- 备选与排除：强行删除/换库/改写祖先违反原件/历史保护且会扩大产品改动；商业许可缺乏实际合同不臆造；把所有第三方改成MIT无授权依据；为本轮重跑网络/fsck/D1没有新验证价值，未执行。
- 推翻条件：出现明确限制转载的原授权、真实敏感采集/秘密证据、错误作者归属、外部收件人/公开仓库/二进制发行、组件版本变化时，重新审查受影响项。当前不是对未知权利的保证，也不是版权注册/闭源商用放行。
- 接续：按M0双parent合并、C1 D1、C2历史证据、C3治理/许可、C4Git备份小提交顺序，先在隔离分支审查实际commit；最终SHA/tree/远程预期复核后单独取得首次push确认。候选516文件的实际SHA与字节由文档冻结后收据提供；本轮不创建commit、不push、不启用备份。

## DEC-D2-B1 / R-PCAN-02/03/04/06、R-DES-01（2026-11-07T01:06:16.766848+08:00）

- 决定来源：用户明确授权D2第一批编码及Mac实际编译，接受Classic官方Trace1.1的100µs文件分辨率，禁止自定义Writer/RawQueue/功能扩展。复用D0/D1结论，仅补取得编码所需官方SDK字节。
- 实现：原生PCANApi注入接口，Windows绝对DLL路径动态加载；工作线程单Read消费者+接收事件+有界续排空/watchdog；显示满只计数，存盘由官方Trace承担。基础发送在派发/回显前拒绝。最小模型提示是防止异常后继续显示可靠状态所需接入。
- 证据：[D2报告](../BlueV8_Phase2_D2.md)、[SDK字节哈希](../Test_Evidence/D2/sdk_manifest.json)、[命令/输入哈希](../Test_Evidence/D2/commands.jsonl)、[失败和最终结果](../Test_Evidence/D2/results.json)。官方Classic1.1与RTR/Warng/Error格式只核必要章节，没有重做D0历史审计。
- 取舍：QLibrary不需.lib链接且缺DLL/导出时拒绝连接；绝对应用目录要求另行提供官方x64 DLL。没有静态链接SDK、Qt PeakCAN替代、发送API、重置/自动恢复。旧R-DES-01的独立Writer长期设计未实施，本批官方Trace由用户明确选择，不据此改称长期目标已实现。
- 安全/完整性：监听前后回读，失败停止；仅解释文档确认有效的非OK状态帧输出；保留未知码。Trace/日志故障停止；溢出保持失败标记并继续接收。初始化至Trace启用及停止尾队列未经端到端证明，GUI/日志始终UNKNOWN或FAILED/UNKNOWN，不宣布完整成功。
- 实际修正：编译发现const状态调用错误并修复，原失败日志保留；TRC健康记录限制为八字节opaque ID/code+data，以满足现有CommFrame有效性。D1独立SPSC初次约20秒失败、同二进制重跑PASS；资源竞争只是推断，不删旧结果。
- 未验证/推翻条件：Windows ABI/编译/事件/DLL、真实Trace分卷与写错、监听不ACK及设备耐久仍NOT RUN；这些实测若与API/格式/生命周期假设不符，修正受影响实现及此记录。软件模拟不是PCAN实物/排放试验。接续入口为根Checkpoint和隔离workspace，不扩至D3或未经授权Push。

## DEC-D2-WIN-01 / R-CI-01：独立分支Windows验证准备（2026-11-07T10:39:29.622027+08:00）

- 新前提与范围：用户授权应用已交付16文件补丁到真实开发分支/worktree，准备Windows Actions方案，批准前不Push/合main/启用备份；不新增产品功能。分支codex/d2-windows-validation-20261107，基于C4，尚无新Commit。
- 证据：既有D2原报告/补丁与source_manifest；应用初始16哈希全部匹配；[本轮源码清单](../Test_Evidence/D2/Windows_Preparation/source_manifest.json)、[计数与失败](../Test_Evidence/D2/Windows_Preparation/results.json)、[窄范围官方来源](../Test_Evidence/D2/Windows_Preparation/sources.json)。原SPSC证据保持。
- 选择：复用默认分支已有fork-build.yml的workflow_dispatch和既有CMake目标、Windows2022 runner；为手动调度的D2分支选择单Windows验证job，跳过旧Linux/打包。新建仅存在于非默认分支的手动workflow有入口限制；先合main违背本轮边界，因此未选。只读远程已确认main既有入口，不修改远程。
- SDK/ABI：沿用5.1.0.1194官方ZIP及头/DLL/ReadMe哈希，输入漂移拒绝。使用官方Windows头与SDK decltype，不定义Mac ABI shim，不链接.lib。部署DLL于测试exe旁，实际NativeApi/QLibrary无连接装载测试待Windows执行；PE machine校验不是ABI/驱动通过。
- 实际故障与取舍：actionlint发现旧checkout@v3过旧，草案两处升级v4后通过；PowerShell实际解析通过，Mac平台guard按预期拒绝。新worktree Mac完整构建通过；Fake总42PASS/2WindowsSKIP。D1真实Qt首轮SPSC30秒超时，编译结束后原二进制定向及整组重跑通过。未改队列/测试期限，原始失败保留，根因UNKNOWN；资源竞争仅推断。Windows方案编译全部结束后串行一次测试，不自动重试洗掉失败。
- 未验证与推翻条件：Windows编译/链接、DLL依赖/签名/事件与Fake实跑均NOT RUN；Actions策略/额度/下载可达性以真实run为准。SDK版本变化、首次Windows编译或事件/加载失败时只修改受影响部分并保存失败。设备Trace、实物及耐久仍无证据，不扩功能或冒称认证。
- 接续：[D2报告新节](../BlueV8_Phase2_D2.md)、[6文件CI增量](../BlueV8_D2_Windows_CI_Changes.patch)。获批后才审查并创建16文件实现+6文件CI两次小提交、Push唯一独立分支并调度一次；不合main、不发Release。

## DEC-D2-WIN-02：在已授权分支以Push触发实际CI（2026-11-07T13:14:22+08:00）

- 输入Delta：原16文件实现已Commit `5c5cba8`，原6文件CI增量已Commit `6253fe1` 并普通Push。现有钥匙串凭据可Push workflow，但Actions API GET返回403 `Resource not accessible by personal access token`；未发送workflow_dispatch POST。Python证书链缺失的本地查询已改用macOS curl正常TLS校验，没有关闭校验或变更凭据。
- 选择：仅将 `codex/d2-windows-validation-20261107` 加到既有fork-build.yml Push分支过滤，并允许D2 job的Push事件（Commit `fdbaa76ddc5b93a47416c73e1b0a7811e9f8d518`）。保留fork-ci原触发行为、Linux/打包对D2的跳过、手动入口和最小contents:read；无需合main或增加SDK分发。文档/证据收尾Commit使用 `[skip ci]`，其源码树必须等于已验证提交，不把CI结果归到未运行的源码修改。
- 证据：[API失败摘要](../Test_Evidence/D2/Windows_CI/api-access.json)、[真实run](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42341771664)。用户已明确授权本次执行Windows CI；没有扩大产品范围或更改测试期限。失败保留后按实际编译/测试输出定向修复。

## DEC-D2-B2：活动生产者时间重置、请求参数与释放所有权（2026-11-07T14:23:25+08:00）

- 范围/基线：用户明确授权D2-B2无硬件补验，基线7b4613b；无Writer/RawQueue/时钟新架构、D3或Mac重测。Codex UNKNOWN执行，SPSC/被动状态按重大变更仅查受影响链路。
- 实际Bug：manager GUI resetTimeBasis调用flush写回生产者mWIdx，而PCAN线程可持有get返回的非0槽，随后queue发布错误槽。保留原flush的“两端停止”契约，新增消费者discardPending仅把mRIdx推进到已发布mWIdx快照，不碰生产者索引/保留槽；新发布数据可留下，不声称与整个时间基准重置原子同步。manager所有连接仍丢弃重置前已发布显示记录。
- 证据/替代：确定性交错counterexample复现旧索引错误；真实PCAN工作线程保留槽+GUI manager reset与后续环绕验证。停止/重启所有连接会中断Trace并扩大启动缺口；无限循环排空可能饿死GUI；仅跳过PCAN会保留其他工作连接同样的写索引风险。因此选择一次消费者快照丢弃。此Bug不等于历史独立百万SPSC超时根因：独立测试没有manager/reset。
- 实际Bug：getBusSettings只在mConfigured=true返回参数，启动失败的250k连接在GUI Reset回落0，构造器默认成500k，状态表也显示默认500k。新增PCAN不可变requestedBitrate，供GUI显示/Reset保留意图，不改变getBusSettings的已配置契约，不把对象非空当初始化或Trace成功。原mStatus已是QAtomicInt，初始化/Trace失败显示NOT_CONNECTED和FAILED/UNKNOWN，无理由不改。
- 释放风险：GUI先stop旧对象，再create新对象，最后replace销毁旧对象。若Uninitialize失败、所有权UNKNOWN，旧析构重试可能清掉新建的同句柄会话。用原子release-UNKNOWN标记阻止此时Reset替换并显示UNKNOWN；确认Uninitialize成功才清标记。不新增自动重试/复杂恢复，显式移除/进程退出的最终清理仍保留原策略。真实ConnectionWindow配合注入SDK工厂验证创建、Reset和阻止替换；其余UI代码保持生产实现，禁用保存连接与UDP发现监听。
- 接收契约Delta：锁定PCAN-Basic5.1.0.1194参数文档1.0.0，RECEIVE_STATUS（82–83页）是可预置的总接收开关，Status/RTR（85–89页）默认ON但可关闭，Error（90页）默认OFF。原实现只明确设置/读回Error和Status，补齐RECEIVE_STATUS和RTR的ON设置/读回，失败拒绝启动；不是断言SDK默认OFF或已有实车漏帧。SDK头/参数PDF哈希未变；不加Echo/过滤/发送控制或SDK分发。
- 测试与限制：百万条/30秒不变，先独立记录超时侧、进度、首个顺序错误、尾队列再断言；历史Qt失败只证明曾命中超时，旧替身合并断言不能拆分，编译重叠仅相关不是根因。Fake补验pre-Trace间隙、4096停止边界剩余、释放及events实际写失败，保持UNKNOWN。Qt日志按官方-o文件参数输出txt/JUnit并验证Windows事件/DLL/queueSpsc实际PASS；不推算功能数量。首个B2源码64032fc对应run42346420737运行中；最新释放保护/真实GUI用例尚待后续CI，不把先前运行当最新通过。

## DEC-D2-OMISSIONS：恢复不完整时保护原配置与两个入口总微秒（2026-11-08T14:37:45.910790+08:00）

- 授权/基线：用户仅批准补这两个遗漏；基线3a80c08422be4c5f5da272d66b74b843bf45edbc。Codex参与本次代码与定向测试修改；沿用现有来源、依赖和SDK，无新产品依赖/分发或公共模型变更。
- 配置因果：loadConnections遇null只跳过、必需并行数组长度异常只return，析构仍会将当前子集/空列表写回九个connections键。新增ConnectionWindow生命周期内持续保存保护，异常时先开启，saveConnections入口拒绝列表写入；nonblocking警告与持久窗口文字说明原配置保留、本次列表修改不自动保存。提示确认、Reset、编辑或窗口隐藏重开均不解除保护。
- 替代与兼容：仅跳过当次保存不能保护后续析构；合并原数组与运行时列表会引入未授权配置修复/排序语义。故保留原值而不重写或猜测损坏数组对应关系。null仍允许其他项恢复；必需长度异常仍整组拒绝。可选listenOnlys/actives合法缺失或短数组仍补旧默认；正常恢复及非空但初始化失败的连接仍走原保存行为。Main/LastSerialBus等非连接列表偏好不受此保护影响。
- 时间戳因果：TimeStamp::fromMicroSeconds将总量拆成秒和余数，但现有显示/导出等调用者直接读取microSeconds作为总量。仅PCAN接收和TRC1.1改TimeStamp(0,totalUs)，保留设备展开公式、TRC单位/舍入、时基及其他入口。公共TimeStamp与其他设备不改；已有测试合成seconds*1e6+microSeconds会掩盖问题，改为直接验证下游读取值及跨秒边界。
- 验证边界：本批定向真实Qt/Fake、原配置析构后保留/正常保存/旧格式兼容、跨秒/overflow；独立Review。原生SDK/设备/Trace写盘仍未验，不据此推进D2整体或D3；准确结果见本批证据和唯一根Checkpoint。

## DEC-D2-LIFETIME：回调源、销毁屏障与 UNKNOWN 所有权（2026-11-08T21:10:34.243401+08:00）

- 用户批准仅修复PCAN回调源销毁、跨线程析构/queued continuation、Remove/Reset在释放UNKNOWN时的对象所有权；基线49ff523a6d32e9e5a2d02d7b172a4a6789629dad。Codex参与。本批按线程/资源所有权重大变更深度，仅验证受影响链路，不扩接收架构、4096批次、250ms watchdog、Trace/日志性能、Writer/RawQueue或自动重连。
- 回调安全：release只stop保留monitor，disable并setHandle(nullptr)保留notifier，不在activated/timeout调用栈删除信号源。Start复用停用来源；driver事件先注销，Uninitialize确认成功后才关闭HANDLE，UNKNOWN保留HANDLE/API/对象。相比直接delete，消除事件处理栈上的同步销毁；相比每次deleteLater/re建，保持固定来源对象且不留下绑定已关闭HANDLE的notifier。drain尾部只在initialized+Trace active时重启通知。
- continuation：release失效会话generation并清pending；已排队lambda先比较generation，再清当前pending，避免旧Stop会话改动新Start的状态。正常Stop不退出worker，仍可Start；最终prepare永久retired后拒绝重启，避免Reset工厂失败后在GUI采集。
- 析构契约：项目的Remove、Reset→manager.replace及窗口退出均在delete表达式开始前，调用prepareForDestruction，在worker确认释放、静止来源并迁回调用方GUI，再quit/wait/delete worker、清base线程指针。新增CANConnection protected helper仅供此最终销毁路径，其他后端和普通stop语义不变。仅在基类析构才join太晚；worker deleteLater会额外涉及基类线程自等与栈/堆所有权，不采用。PCAN析构内保留兼容兜底，不能宣称支持任意未经prepare的跨线程raw delete；所有项目实际owner必须遵守prepare-before-delete。
- UNKNOWN重试：一次GUI动作只尝试一次SDK释放；首次正常Stop，后续UNKNOWN动作走明确的worker-thread retryResourceRelease，不靠mStarted=false后的stop空操作。未确认释放时不移出model/manager、不create替代、不delete/quit其worker。窗口退出按快照迭代，UNKNOWN留既有manager，不另造全局owner或自动重试；持续SDK失败时可能保留到进程退出，不能声称已释放。
- 验证入口：沿用unit_tests/d2/tst_pcan.cpp，四组请求用例及Stop/Start、factory-null终态、窗口退出UNKNOWN保留；旧断言/失败原件保留，复用原Qt/SDK/增量构建。实际本机与Windows结果见本批Lifetime证据，不以Fake结果替代真实设备/SDK采集，硬件相关仍NOT RUN。


## DEC-CSV-FAILURE-20261110 — 普通连续日志失败反馈

用户批准离线降低Bug风险的首批两项：连续CSV日志错误传播、真实GUI链路持续输入验证。
负责人Codex UNKNOWN、会话UNKNOWN；L2，基线P1分支22b2d32；主会话，无子代理。
保持既有GUI同步写入和CSV格式，检查表头/行写入长度及flush/close，首次错误锁存，
停止写入并显示文件可能不完整；仅新文件初始化成功后恢复记录。最终flush失败时不写结束备注，
拒绝本次窗口关闭以保留可读提示；不自动重试磁盘、不猜文件完整性。新文件重置自身计数。
替代方案独立Writer/队列将扩大生命周期与持久化契约，本批没有证据要求该重构，因此不采用。
同步I/O仍可能阻塞GUI；用合成输入经过真实队列/Manager/MainWindow/model/QFile验证既有链路，
依据真实失败再决定是否限制排空批次，不先改Manager算法。测试使用私有friend夹具与共用字节写入
检查辅助函数，未引入可在产品中切换的全局注入后端。相关测试入口unit_tests/p1/README.md；
本批不合D2/main、不改SDK/主动通信或实车状态。

本批首轮真实Qt/ASan+UBSan的新证据：22,000帧单批突破20,000配置上限，
持续输入后显示保留120,690帧；MainWindow初始化读取未初始化ignoreDBCColors，
析构后自身事件过滤器读取已释放Ui结构。原件见reports/Test_Evidence/P2/20261110-logging/。
针对性增量修复：接收批次逐帧检查配置上限并沿用5%旧帧淘汰，初始化该布尔值，
在Ui释放前卸载自身及四个列表事件过滤器。仅限制显示历史，不修改输入批次或连续日志数据；
不改变队列生产消费协议、Manager排空算法或新建Writer。旧文件导入/其他入口及overwrite哈希
不据此宣称得到通用内存上限；测试只证明本批接收批次路径和所设模式。


## DEC-CSV-FAULT-FOLLOWUP-20261110 — 确定性故障与重复Stop

基线74fef48，用户批准P0/P1独立补验。P1的logging_io.cpp通过include编译生产源文件，
仅该translation unit定义测试宏；在实际Header/行/flush操作边界返回可控结果，正短写先把前缀写入真实QFile。
应用仍直接编译framefileio.cpp，不带测试宏；公共头与文件格式不变。选择该测试装配以覆盖完整入口，
避免只测共享辅助函数，也避免增加产品可切换的I/O后端。已有真实QFile缓冲flush故障用例继续使用。
首轮真实失败证明：已停止后再次Stop应返回既有成功/失败，不再I/O或重复警告；相应最小守卫修复后同组23PASS。
完整风险/可观察结果/通过标准见reports/Test_Evidence/P2/20261110-logging-followup/results.json。
文件级不完整标记、PCAN events新增异常记录与D2集成仍为后续契约/范围决定，不由补验自动引入。

## DEC-D2-DIAG-01：独立最小运行诊断（2026-11-09）

用户授权本批在D2独立分支、基线abed8a39实施，Codex参与实现。复用Reader/ReceiveEvent/4096批次/250ms watchdog、MainWindow现有tick及LFQueue；另加一个只读原子指标/近似队列深度的低优先级诊断线程，禁止PCAN API及逐帧数据访问。选择一个health.jsonl保留全Session与3600次实际采样内存环形；不采用原先分钟分卷/60分钟删除方案，不新增RawQueue/UI/重大依赖。

线程负责session.json/health写盘，Reader只更新原子状态；启动前有界等待2秒，诊断文件失败/超时继续CAN并锁存incomplete，既有events/PEAK Trace失败契约不变。Stop在原有采集/events收尾后通知诊断结束；下次Start及owner删除准备有界join 2秒，超时保留对象/队列/worker并拒绝新Session或替换，显式重试后再释放，不terminate。生命周期沿用prepare-before-delete。Read使用奇偶序号进行一次有界观测、不等待API返回；队列深度仅近似诊断、不得用于控制且观察时存储固定。

诊断采样/写盘共享一个线程，因此慢盘可产生采样缺口；记录实际间隔、上一写耗时及遗漏，不伪造补样。Reviewer发现Stop前末段无下一采样可统计遗漏，已以首次Stop单调时间计算tail_missed补齐，排除Stop后收尾耗时。短写后不向损坏行继续追加，保留内存采样和失败标记并尝试更新metadata。初始closed_normally=false，成功诊断收尾才原子改true；该字段不表示CAN采集完整。Trace为Reader既有API观测及年龄，不证明文件增长/落盘/无漏采；flush不证明断电持久化。永久阻塞的文件系统可阻止安全释放，既有阻塞PCAN调用不在本批取消或重构。

验证/Review及平台限制见 [本批结果](../Test_Evidence/D2/Diag01_20261109/results.json) 和 [测试入口](../../unit_tests/d2/README.md)。仅定向软件验证；真实SDK采集、设备、实车与原生Trace写盘仍需另行验收。

## DEC-D2-DIAG-RECOVERY：协议化异常Session恢复与最终观测（2026-11-09）

基线e1f9f563，用户明确授权的诊断增量，Codex参与实现。复用单个PcanDiagnostics，不改变Reader/4096/watchdog/队列算法及被动Trace行为。schema2/protocol1的Session以QLockFile active.lock、staleLockTime(0)覆盖所有写入；同Worker在Ready后每采样周期最多检查一个captures直接子目录。仅符合协议的未关闭/未恢复Session可在tryLock(0)成功且持锁重读后QSaveFile原子修补，保留原字段与closed_normally=false。跳过符号链接/Junction、旧协议、无效/活动Session；不以年龄猜过期，不手动删锁。最终提交失败报告并保留未关闭证据，线程完成后结束锁所有权，供后续恢复，不无限重试。

锁语义依据已核对的 [Qt6.8.3核心实现](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qlockfile.cpp) 和 [Windows实现](https://github.com/qt/qtbase/blob/v6.8.3/src/corelib/io/qlockfile_win.cpp)：0禁用时间年龄判断，进程/本机及原生锁机制仍适用；面向合作实例及本地常规文件系统，不保证网络/虚拟/复制主机环境。新Session身份统一写入metadata/health；Waiting/Ready/Failed与调用方2秒超时分开，诊断失败通过既有error信号报告，不依赖Reader调度且不停止CAN。

结束时刻取release入口，首次原因保持；恢复时间不冒充实际结束时间。Trace最终三操作只记录已有调用的执行/返回码/有效读回/时刻，关闭后有效读回才可确认off/on，否则unknown。新增类型计数、成功Read时间、错误码/时间一致性、最大drain和队列采样观测峰值。Reviewer指出drain内fatal release会先Stop诊断、遗漏最后批次耗时，已改为guard发布耗时后再通知诊断Stop；不改变采集控制。Junction夹具使用同身份目标以排除其他校验掩盖保护条件。证据入口 [本批结果](../Test_Evidence/D2/DiagFollowup_20261109/results.json)，Qt/Fake不替代设备/原生Trace验收。


## DEC-D2-P1-INTEGRATION-20261110 — 同一版本与CSV故障隔离

用户明确批准独立集成与Fake PCAN隔离。独立分支从P1 a7f92c0合入D2 98e5a9c，复用干净P1 worktree与构建路径，
保留原P1/D2/main分支引用；产品源码无文本冲突，状态与决策文档保留双方历史，唯一现行状态仍在主工作区。
复用原FakeApi定义到共享测试头，SDK边界注入；同一MainWindow/Manager/Reader链路在CSV Header/行/flush失败后
继续接收新帧，检查未释放/未重初始化、Trace ON/无额外Set、events仍UNKNOWN且无停止/失败，以及CSV新文件重启。
Mac隔离目标在P1核心旁编译真实Reader/Diagnostics与已有Windows标量替身，不启用Mac应用的PCAN工厂；
Windows使用集成核心的原生Reader类型与Fake注入。Mac不声称验证原生Windows ABI、应用GUI诊断心跳或Trace文件写盘。
普通CSV故障单独注入，events/Trace存储保持健康；同盘故障破坏后两者仍遵循PCAN自身失败契约。
不新增CSV错误写events的产品行为，不定义可移植文件级不完整标记，不跑无指标长时压力或解析模糊测试。
集成改变了最终组合与Windows P1执行范围，触发一次Windows完整应用及既有D2/D1/P1/隔离验证，沿用Qt/SDK/缓存。


## DEC-SOAK-20MIN-20261110 — 固定负载与范围

用户提出20分钟持续压力测试；本批仅Mac真实Qt/ASan+UBSan软件验证，不加压到崩溃极限。
复用当前集成分支、既有工具/构建/SDK和P1核心；增加默认OFF、只支持Mac、普通CTest不执行的独立soak目标。
采用可计数、按单调时钟节拍的Fake PCAN输入（10k/s、8B、20min），不以无界deque模拟驱动队列；
模拟欠账、真实Reader队列/GUI/CSV、RSS/CPU均区分记录。固定阈值与磁盘/停止预算见该批inputs.json。
接受后逐行流式验证CSV而非整文件加载，先做首行预检；失败保留原件即停，不调阈值或改容量跑到绿。
生产及既有Windows目标输入不改，复用已过Windows证据，不因提交这个Mac专用可选测试重复Windows CI；
本批正常Commit/Push时说明该平台与范围。后续阶梯负载/崩溃极限是单独任务，不自动开始。

本轮结果：约105秒出现994帧显示丢弃即提前停止；保留原件，不改门槛或容量重跑。
20分钟与内存趋势未获得验收；首因是显示链路丢弃计数，具体GUI/worker/Fake节拍归因未证明。
先冻结该失败，下一步若获授权再按此时间点定向诊断，不直接扩大到极限/更长时间。


## DEC-D2-READER-STOP：Reader 日志解耦与停止请求（2026-11-11）

用户批准范围见主工作区 PROJECT_STATUS 顶部 Reader P0/P1/异步 Stop Checkpoint，本次继续实现；L2，Codex UNKNOWN，会话 UNKNOWN，无子代理。

- 运行期 event 仅保留内存中的最新事件与最后故障，现有 Diagnostics 采样/最终元数据落盘；events.txt 只保存启动前记录。Status/Error 原始文本不再逐条保存，独立累计未保存条数并标诊断证据不完整，分类、原始显示帧、错误码/时间和 captureFailure 保留。采样事件不等于完整日志。
- 不采用仅删 flush/移到 Reader 尾部的方案：仍可能把 Stop 排在磁盘等待后；不引入新 Writer/队列/接收线程，沿用现有 Diagnostics 与 Worker。SDK 关闭顺序和最终有界排空不变，磁盘收尾位于 SDK 释放之后。
- 新 requestCaptureStop 的 bool 仅表示请求接受；单调请求/完成代号和 stopInFlight 区分完成。原 stopCapture 保留同步兼容入口，主界面改用异步入口；在途 Start/重复 Stop/Remove/Reset/关闭被拒绝；Stop 待重试时也禁止退役/替换对象，SDK 不跨线程并发调用。
- Worker 在 SDK/命名/诊断收尾前发布操作与开始时刻，GUI 沿用 250ms 更新计算年龄。Read/Get/Set/Uninitialize 阻塞仍须等待原调用返回；超时仅提示未确认，不终止线程/强制释放。诊断收尾失败后保留对象，下一次显式 Stop 串行重试。
- GUI 仅从原子状态的生命周期安全快照读取，字段有效性/Trace 过期单列；Read OVERRUN/QOVERRUN 为返回码出现次数，不是丢帧量。空闲总线以 Reader 进度/完成时间判断，不使用 lastReadOK。
- 软件/Fake 验证不生成原生 TRC；硬件 P2 未执行，Trace 文件完整性仍 UNKNOWN。验证结果入口：reports/Test_Evidence/ReaderStop/20261111/。


## DEC-D2-STOP-GATES（2026-11-11）

用户批准仅补 Trace OFF 确认及 GUI 生命周期漏洞，L2，Codex UNKNOWN，无子代理。设备释放和 Trace Closure 分开：只有未启用或成功 OFF 设置＋有效 OFF 回读才解除 Stop/Start/退役门，Uninitialize 成功不能代替 OFF 确认。若已释放且无法再确认，保留 UNKNOWN/ON，不重初始化或强制关闭以伪造恢复。

Remove/Reset/正常退出复用原 Worker 的停止序列，收尾成功后将 QObject/诊断对象交回 GUI、退出既有 Worker；finished 后才允许删除/替换。拒绝继续在 GUI BlockingQueued/诊断 join 的方案；ConnectionWindow 直接析构先请求收尾并保留未完成对象。GUI 使用不可变总线快照，避免配置读取先于停止请求阻塞。每连接只保存一个 UI 操作意图，失败后清除意图并等显式重试，不是接收队列或新线程。独立请求代号、4096 排空和 UNKNOWN 完整性边界不变；保留同步接口给受控兼容调用/测试，普通 Stop 不退役。

## DEC-D2-CLOSE-STORAGE（2026-11-14）

- 原因：关闭前先退役会使 DBC 取消/CSV 最终 Flush 失败失去原采集；Diagnostics 的目录扫描可能与 Trace 最终命名交错，且最后存储观测未完整写入 session.json。
- 决定：先串行执行全部 DBC 确认，再按 FrameFileIO 既有语义关闭 CSV；这些步骤成功后才异步退役 PCAN。保留前置完成状态，阻止重复关闭重入；退役失败保留所有权、显示释放/诊断/命名事实及已记录故障，新的显式关闭重新检查。CSV 的结束边界位于 PCAN 退役之前。
- 存储：Trace OFF/设备释放仍优先；命名前仅关闭存储监控准入，并在原 Worker 有界等待在途扫描（每次屏障最多 2 秒）。超时保留原文件和连接，等待显式重试；不在 GUI 等待、不强制结束线程。普通 Stop 与 fatal/mDraining 共用 finalizeTraceNames 屏障，Diagnostics 保持运行至命名完成。
- 替代：提前结束整个 Diagnostics 会在命名完成前冻结最终证据，因此不采用。已经准入的查询完成后才发布真实观测，Stop 不作为查询失败；最终 session.json 复用该观测。未执行保持 UNKNOWN/-1，查询失败的分卷数写 null、总字节 -1；保留 health 原 trace_file_state，并增加 storage_file_state 同名最终字段。
- 调度：已有单调时钟继续沿用，10 秒间隔从查询完成时计算，不补追周期。PEAK 参数说明只保证达到上限后创建新分卷，没有建立“空分卷等于持续写入”的前提，因此保留原 SUSPECT 条件；不声称硬件 Trace 完整。
- 兼容：PCAN 设置和显示暂停按值排队到现有 Worker，Start/Stop/退役在途拒绝设置；其他后端继续原行为。独立 BLUEV8_PCAN_TEST_HOOKS 仅用于实际编译 PCAN 测试实现及必要静态库，正式应用不定义。没有增加采集线程、Writer 或数据队列。
- 验证入口：reports/Test_Evidence/CloseStorage/20261114/；原生持续写盘、分卷、满盘及内容完整性仍未执行，Fake 不能替代。


## DEC-D2-READY-WINDOW（2026-11-14）

用户要求采纳 Kimi 审计中的适用建议并继续修改。仅补明确记录区间与 PCAN Start/Stop 操作：Trace 开启且回读成功后发布 Ready，GUI 同时要求观测新鲜、采集有效且无在途 Start/Stop；Ready 不代表文件完整。session.json/健康采样保留单调 Ready 时刻和首个已接受 Stop 请求时刻，启动阶段与 Stop 后尾部不在承诺区间，两次 Start 是独立会话。

PCAN 不再提供暂停显示入口；混合后端时原按钮仅影响其他连接，保留其他后端行为及已有 PCAN 底层兼容接口。不增加线程、Writer、接收队列或异常聚合策略；SDK 永久阻塞仍只能观测，不能强杀或伪造释放。真实 PCAN/TRC 验收仍未执行。修正现有关闭测试为真实点击 QMessageBox 的 Yes/No，不能用直接结束对话框替代用户按钮选择。


## DEC-D2-CLOSE-RECHECK（2026-11-15）

- 用户授权三项修复；基线 86fea6a，L2，Codex UNKNOWN/会话 UNKNOWN，无子代理。源码可达性：closeEvent 的 mClosePrepared 跳过异步等待后的全部检查；stopContinuousLog 失败已关闭文件并清 continuousLogging，下一次关闭因此绕过 sticky error；queueStop 的首个 Stop 时间仅由 Worker 写入，Read 阻塞时独立 Diagnostics 看不到它。
- 关闭改为每次复核当前 DBC/CSV。DBC 增加 GUI 编辑版本（setDirtyFlag 及内容赋值递增），使用 QPointer＋版本保存本次明确批准；无新修改不重复询问，新增修改和文件会重新确认，模态问题返回后再验证批准仍有效。保留原 dirty 语义/保存格式。取消保留 DBC、新 CSV 和连接对象；已经完成的 PCAN 退役不自动重建或回滚。
- CSV 错误在 MainWindow 保留文件/错误与失败版本，独立于后续打开文件会清空的 FrameFileIO error。首次最终 Flush 失败否决退出；以后关闭默认 No 的显式风险确认在关闭任何新 CSV 之前执行。确认仅适用本次失败版本/关闭事务，失败文件不重复 Flush/关闭；原始失败保持可查。
- Stop 复用现有线程安全健康状态：成功投递返回后由调用者发布同一时间戳，Worker 也在收尾前发布，CAS 保留首个请求。失败投递不发布任何临时时间戳，生命周期标志沿用原回滚；GUI 只做原子更新，既有约一秒 Diagnostics 采样/写盘保持，不能保证下次采样前突发进程终止已落盘。
- 替代：冻结所有 DBC 编辑窗口会扩大 UI 作用域，无条件重复确认会破坏已有无修改不重复询问契约，因此使用轻量版本复核。不新增线程/Writer/日志协议，不改 Reader、Trace、排空或硬件验收。证据入口 reports/Test_Evidence/CloseRecheck/20261115/。


## DEC-D2-FOUR-FIXES（2026-11-15）

- 用户仅授权四项，基线 09de64f，L2，Codex UNKNOWN/会话 UNKNOWN，无子代理。Signal 位图点击先计算沿用原规则的最终起始位，仅实际变化时保存 Undo 并 setDirtyFlag（含已 Dirty 文件的 Revision）；空 Undo 不影响文件级未保存状态。
- 异步关闭先订阅 Start/Control 完成信号，再读状态和发退役请求；Unique＋Queued 避免重复连接和同步完成时重入。Stop 与 Retirement 共用 Control 完成信号。拒绝以增加轮询或 GUI 阻塞等待弥补订阅窗口，保留原有 Worker、所有权和失败处理契约。
- CSV 将单条错误改为 GUI 所有的未确认记录列表，每次失败保留唯一递增编号、文件名和错误。确认展示列表快照；No 不移除，Yes 只移除该快照的编号范围，模态期间新增记录保留并否决本次关闭，下一次继续确认。按文件名去重或确认后清空整个列表均会误确认新失败，故不采用。明确 Yes 的确认持续有效，不依赖 FrameFileIO 后续清错，也不重复失败文件 I/O。
- 兼容影响限于更准确的 Dirty/退出确认与异步进度；DBC/CSV 格式、PCAN SDK、接收/Trace 和其他后端不变，无新增依赖或产品线程。证据入口 reports/Test_Evidence/FourFixes/20261115/；并发回归用测试线程＋信号量固定完成时序，关闭周期回调，覆盖 Start/Stop/Retirement。

- Windows 首验 43721618965：应用/D2/Logging 及新增竞态行通过，后续 csvFailureKeepsPcanCapture(flush) 发生堆损坏，原始制品保留。直接相关夹具发现 cleanup 在 queued FrameSender 缓存读完成前 clearFrames，借用向量存在跨行销毁竞态；仅在夹具清空前增加 Worker 屏障，不改生产 Sender 或跳过任何用例。崩溃精确栈未取得，不将此关联冒称已证明的唯一根因。

## DEC-D2-CAPTURE-FINALIZE（2026-11-16）

- 用户批准修复只读复查的两项 P2，L2，Codex UNKNOWN/会话 UNKNOWN，主会话、无子代理；基线 ef3edbd2，沿用 D2 集成分支。
- 退出把设备所有权与文件验收分开：首次普通关闭仍尝试原收尾；确认设备释放但文件命名/缺失失败时，默认 No 明确询问是否带失败证据退出。仅这次明确 Yes 可请求 shutdown-with-file-failure；Worker 再核对设备已释放且 Diagnostics 完成才退役。普通 Stop/Start/Reset 门不放宽，原始文件不删除/补造，失败和完整性 UNKNOWN 保留。模态交互使用 QPointer 快照并防重入。
- 释放重试以终态版本判断最终元数据是否过期。先有界 join 原 Diagnostics，必要时复用同一个 QThread 对象，仅重新获取 active.lock 并原子提交 metadata，不重开 health、不重复采样或扫描、不在 Reader/GUI 同步写盘、不增加采集线程。首次结束时刻/原因和首次 Trace/释放故障快照保留；重试后的 final_state/trace_final 单独更新。写入/锁失败继续报告诊断不完整，旧文件保留；无无限自动重试。
- 替代：仅保留首次失败会丢失后来恢复事实；直接清除命名失败会误放行新会话；在 GUI 写元数据会重新阻塞控制；因此采用上述最小收尾契约。兼容影响是新增可选关闭接口及 additive 元数据字段，其他后端沿用既有行为。
- GUI 排空仅做有界 10k/s Fake 与真实 MainWindow/Manager/Stop 路径验证，CSV 关闭；不以单次通过证明所有负载有界，不扩展 Manager 算法或硬件/长压。实际结果及原件入口 reports/Test_Evidence/CaptureFinalize/20261116/；原生 PCAN/TRC 完整性仍 UNKNOWN。

## DEC-21-SEALED-CREDENTIALS（2026-12-15）

- 维护者 #21 [7745437398](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/21#issuecomment-7745437398) 批准：EXE 内置凭据改为只放密文，用密码解密；取代 #12 7532036517 的明文内置。L2，Claude Code（Opus 5.5）job 1434a78f，基线 main e819bf7。做法和限制见 `afm/API.md`「默认凭据」。
- 密码就是解密的输入，不做「密码对不对」的判断：改 EXE 跳过弹窗也得不到凭据。剩下的风险是离线猜密码（所以 CI 拒绝 16 个字符以下的密码）和已解锁的电脑。
- 本机存派生密钥，不存密码，也不存解开的凭据：固定盐，所以同一个密码做的新版本不用再问。没有采用「每次构建随机盐」，那样每次更新都要重输密码。
- token 不写进 GitHub 账号设置：那会覆盖用户自己的登录，而且会被发给自定义 API 地址；现有规则是内置 token 只发给 api.github.com 上的 AFM 渠道。
- 旧凭据已随 installer-a3b4483 及更早的公开安装包以明文流出，加密旧的没有意义：发布用新 Secret 名，旧名只用于没有密码时的 CI 试跑。

## DEC-GM-AE-ANSWER（2026-12-17）

- 维护者 savvycan-cap#4 [7819667555](https://github.com/amzzoo/savvycan-cap/issues/4#issuecomment-7819667555)（amzzoo/OWNER，20:21 UTC）：「必须回， 否则 他什么也不干，。立即更新逻辑包。」回答警报 [#24](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/24)：GM 逻辑回应闭缸器发的 GMLAN $AE（DeviceControl）请求。
- 起因：savvycan-cap#5，Boost 收到 GM 帧后只发 `0x7E0 07 AE 10 00 00 00 10 00`（每 6.2 s），没有回应就不做别的。
- 范围：GM 逻辑扮演 ECM，在 `0x7E8` 回肯定回应 `02 EE <CPID> AA AA AA AA AA`（v1.12.0，savvycan-cap 96b7b3b）。BlueV8 不向任何发动机 ECU 发输出控制命令；参数字节的含义不研究。之后闭缸器问别的请求，照它问的回答，范围同上。
- 和「不采用、研究或复现 Range 专利 Output Control」（AGENTS.md「法律、安全与来源」）的关系：这一步由维护者决定；那条排除不变。

## DEC-RANGE-RESEARCH（2026-12-17）

- 维护者 savvycan-cap#4 [7822877499](https://github.com/amzzoo/savvycan-cap/issues/4#issuecomment-7822877499)（amzzoo/OWNER，22:14 UTC）：「照 DEC-GM-AE-ANSWER 不研究。什么意思 要研究 几个闭缸器都是这样 说明range专利控制不了他们，有漏洞，要好好研究。」
- 起因：savvycan-cap#4 总结 7822276026，Boost、MaxCylinder、Carbyte、「BlueV8」四个闭缸器都只向 ECM 发 GMLAN `$AE` DeviceControl `0x7E0 07 AE 10 00 00 00 10 00`，再用 `0x101 FE 01 3E` 保持。
- 范围：可以研究 Range 专利 Output Control（专利公开全文和权利要求、`$AE` / CPID 的公开资料、闭缸器录音），找出闭缸器做法和权利要求的技术异同，报告写 cap 仓库 issue，每条标来源和可信度。只做分析：向发动机 ECU 实际发控制命令另行批准（「法律、安全与来源」：分析和执行分开授权）；不采用、不复现 Range 专利 Output Control 照旧；侵权与否的结论交专利律师。
- 取代 DEC-GM-AE-ANSWER 里「参数字节的含义不研究」那半句；AGENTS.md「法律、安全与来源」同一条已改。

## DEC-GM-AE-SEND（2026-12-17）

- 维护者 savvycan-cap#4 [7823098605](https://github.com/amzzoo/savvycan-cap/issues/4#issuecomment-7823098605)（amzzoo/OWNER，22:24 UTC）：「要发ae命令 下一步就是测试这个命令能不能闭缸，我们是相当于诊断仪 不违反专利规定……先给逻辑包加一个组，就是模拟闭缸器的行为 发送ae等相关命令，然后全面研究range专利管理范围」。
- 范围：GM 逻辑加「模拟闭缸器」组，照录到的闭缸器做法向 `0x7E0` 发 `$AE`（CPID 10，Carbyte 的 CPID 31 做成可选），收到正响应后用 `0x101 FE 01 3E` 保持；关组即停，ECM 照 GMW3110 在 P3C（5 s）内恢复。
- 取代 DEC-GM-AE-ANSWER 里「BlueV8 不向任何发动机 ECU 发输出控制命令」那半句；AGENTS.md「法律、安全与来源」同一条已改。专利方面：维护者的判断照原话记录，侵权与否的结论交专利律师（研究见 cap#6、R-GM-03）。实车测试前照「法律、安全与来源」做风险评估。
