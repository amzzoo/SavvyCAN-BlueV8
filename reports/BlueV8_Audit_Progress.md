> 当前：用户批准的 Phase 2 D1 第一批（连接排序所有权、LFQueue 满队列索引）已实现并完成独立 C++ 回归；真实 Qt/Windows/PCAN 未验证。本轮停止等待复核，不进入 D2/D3。正式成果统一位于 reports/；以下早期阶段说明为历史记录。

# BlueV8 审计进度

当前状态：Phase 1最终质量复核；完成后停止，等待用户批准Phase 2。测试矩阵最终口径48条；23项FMEA。以下阶段日志保留审计过程，均不表示集成/硬件测试已通过。

阶段 0：本地读取恢复，文件哈希基线已保存；未执行 Git。
阶段0当时任务：接收线程和队列。
阶段0当时待办（本地审计部分现已完成）：数据结构、日志、Marker、构建、测试规划、三轮审查与结束哈希比较。
阻碍：网络官方资料不查询，版本待核验。

阶段 1 已保存：416 文件与原始目录逐文件一致；无 .git 入口；连接/队列完整主链和数据结构已审计。高风险：两套 idle 重连、sendFrame 满队列仍 queue、resetTimeBasis 并发 flush、读取时钟替换硬件时间。下一步：日志/Marker/构建，设计与独立测试。官方 API、上游 commit 仍 UNKNOWN。

阶段 2 已保存：连续日志、CSV完整性、Marker/Sidecar审计；已定位秒字段丢失、0..999us导入替换、截断CSV边界、无live Marker持久化。独立C++队列测试已准备但编译器是缺Xcode的stub，未执行成功；不安装环境，转做明确标注的Python语义模型。下一步：PCAN/SessionClock/Health设计、构建和矩阵。

阶段 3 已保存：PCAN API逐项UNKNOWN表、原生连接/动态加载/事件接收生命周期方案、SessionClock/硬件时间保留、10层故障与Health设计。无PCAN SDK/网络证据，未实现PCAN代码。下一步：Writer详细协议、Windows和测试矩阵；第一轮后还需第二/第三轮审查。

阶段 4 已保存：独立Writer/分卷/恢复/停止屏障、Windows CMake与qmake差异、部署和安装升级规划。9项Python语义模型已执行成功；不代表Qt或PCAN实际通过。下一步：完整测试矩阵、第二轮调用者复核、第三轮FMEA和最终内容哈希比较。

阶段 5 已保存：测试用例矩阵（最终统一为48条，含后补G01）（逐项目的、环境、步骤、预期、失败、实物/车辆与未执行状态）；已有测试编译接口陈旧/链接缺口；9项已执行语义模型与C++编译受阻分别记录。开始第二轮独立视角交叉审查，然后第三轮FMEA。

第二轮交叉审查完成并保存：新增设置窗口主动重连、ErrorFrame invalid位、潜在QFlags工厂返回丢弃、非virtual sendFrame导致子类无法拦截、锁内emit重入、Sniffer断开对象不匹配；核对已有脚本注销保护，排除QByteArray临时对象的简单误报。推荐架构已修正发送capability位置。下一步：第三轮FMEA、修改文件/工时/决策、最终全文件hash。

第三轮技术审查完成并保存：23项FMEA；确认moveUp/down调用销毁型replace；两次调用/析构正常返回且无重入改表时，符号推导留下悬空指针；Qt运行表现未测，附独立Python模型；增加G01，矩阵总48条。补查PCAN TRC可保留RTR，避免把native CSV缺陷泛化到全部格式；翻译qm产物实际不存在；Help DLL风险按实际PE导入待验。接下来完成阶段/文件/决策清单、报告一致性核查和源码最终hash。

最终检查点（2026-11-06会话日期）：

- 本地审计、架构设计、48条测试规划、第二轮交叉复核与第三轮23项FMEA已完成。
- 416个项目文件起止内容SHA-256一致：新增0/删除0/变化0；未执行Git/安装/网络/源码写入。
- 9项Python语义模型和1项所有权模型完成；C++编译缺Xcode而未运行，Qt/Windows/硬件未验证。
- 主报告保存于 /tmp/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md；完整性与报告QA见 /tmp/BlueV8_Audit_Final_Integrity_2026-11-05.json 和 /tmp/BlueV8_Report_Validation_2026-11-05.json。
- 仍待证据：真实commit/上游关系；PCAN-Basic5.1.0头文件、事件/listen-only/许可；IPEH型号42us；32768队列；Windows构建和台架试验。不能将UNKNOWN或测试设计当通过。
- 下一阶段5项：锁commit+SDK；修所有权/队列/时间旧缺陷；PCAN wrapper与fake/单reader；独立Session/Writer/Health/Marker；Windows CI安装器与24h台架。
- Phase 1本地研究完成；按用户最新要求，最终收尾后停止并等待Phase 2批准。后续资料和实物核验需在相应环境可用后补充。

## Phase 2 D0 — 2026-11-06

- 官方QT6WIP固定commit b085b6f6379f69052a66c6e2d2db6f6cd46af249；本地415文件内容及执行位全匹配，重建tree=0dbf466f2a11e1c701da683a9fbf13aaa78e641d。无.git，不能虚构本地HEAD/祖先/ahead-behind。
- PEAK官方资料22个来源，确认5.1.0版本历史、listen-only预初始化、接收事件、32768队列上限、Windows启动时间域及微秒公式、Overrun分层、PCAN-USB约42us规格。文档事实与实物能力分级保留。
- SDK包/PCANBasic.h原始内容/x64 DLL/.lib/ABI/许可仍UNKNOWN：shell DNS失败、浏览工具不解析对应MIME，raw提取调用取消后未重试；未调用PCAN API/硬件。
- CLT clang14可用。原独立C++4项测试已重跑，ASan+UBSan和TSan两种构建均编译/运行exit0，无sanitizer报告；复现满队列误commit、flush交错；std::thread SPSC百万交换通过。使用std::atomic替身，不是真实Qt并发/Windows/PCAN验证。
- D1最小方案：A连接排序所有权、B合法queue提交优先；C总微秒/CSV边界、D日志写错传播拆开评审，全部未实施；真实Qt回归仍未执行。
- 正式主报告BlueV8_Phase2_D0.md，结果文件BlueV8_D0_Upstream_Comparison.json、BlueV8_D0_PEAK_Evidence.json、BlueV8_D0_Queue_Test_Results.json；证据/复现输入分别在D0_evidence/、D0_tests/。
- 结束完整性：415个排除报告/Git/Finder元数据的文件起止哈希一致，新增/删除/变化均0；完整清单见BlueV8_D0_Integrity.json。12处源码引用检查无未解析项。
- 本轮不写Documents、不新增ZIP、不生成重复报告版本、不运行Git、不安装环境、不改SavvyCAN源码。到此停止，由用户决定是否开始D1。


## Phase 2 D1 第一批 — 2026-11-06

- 修改前独占创建 reports/D1_baseline_b085b6f6379f/：完整 415 文件副本、SHA-256/权限清单和恢复说明；匹配指定 b085b6f6379f69052a66c6e2d2db6f6cd46af249，保留原备份。
- 连接排序使用非销毁 moveConnection；有效移动仅复位模型一次，无选中行不下移；真正 replace 的销毁语义保持。LFQueue 满/空/禁用状态不推进索引，停止状态调整容量复位；sendFrame 仅有效 get/write 后提交，底层发送保持。
- 生产改动 7 文件，+57/-21 行；新增 unit_tests/d1/ 下 7 个测试文件；补丁 BlueV8_D1_Changes.patch。
- 14 个独立 C++ 用例在 ASan+UBSan、QT_DEBUG ASan+UBSan、TSan 各运行一轮，42 次修复版运行全部通过，无 stderr/sanitizer 报告；含百万次真实 std::thread SPSC 和 get 失败后受控消费交错。Qt 原子/容器/UI 为替身，不是 Qt 并发验证。
- 原始基线 5 项负对照均复现：满提交、空消费、默认/零容量模零、满回显提交及连接移动 ASan UAF；5 项是预期失败，非应用通过。D1 共 47 次进程运行，不能与 Phase 1 的 48 条规划矩阵混算。
- 真实 Qt 目标另含 9 项测试，编译完整生产核心类/真实 QObject 和 QAtomicInt；未发现 Qt/CMake，全部 NOT RUN，尚未编译，完整 ConnectionWindow/Windows/PCAN/车辆也未验证。
- 收尾备份 415/415 内容/权限完好；原文件仅授权的 7 项变化，其他 408 项未变，新增 7 个测试文件，无删除。见 BlueV8_D1_Integrity.json；主报告 BlueV8_Phase2_D1.md，原始测试 BlueV8_D1_Test_Results.json，环境 BlueV8_D1_Environment.json。
- 剩余：真实 Qt/GUI 构建运行、并发 flush/退出和原有丢帧计数等另批问题；本轮不安装、不运行 Git、不新建 ZIP、不写 Documents、不进入 D2/D3。用户复核前停止。
