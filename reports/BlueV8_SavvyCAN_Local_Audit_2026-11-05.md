# BlueV8 SavvyCAN Phase 1 本地源码审计

任务日期：2026-11-05；跨日完成日期：2026-11-06（会话环境日期）。状态：本地源码审计、架构/测试规划和三轮审查完成；外部API与硬件证据待补。

## 0. 执行边界与证据

[FACT] 用户最新指令禁止任何 Git 命令；本轮未执行 Git、安装、网络查询及源码修改。终端读取正常，rg 不存在，改用 grep/find。所有产物仅在 /tmp。

[FACT] 项目目录 /Users/yuzhang/SavvyCAN-BlueV8 已确认；采用全文件 SHA-256 清单保存审计开始状态，最终重新比较。清单不包含 .git。

[UNKNOWN] HEAD、分支、remote、上游领先落后与实际 commit 无法由本轮 Git 命令核验；目录没有 .git 入口，不得将该源码快照称为已验证的 QT6WIP commit。

[UNKNOWN] 按此前约束不依赖网络工具，PEAK 5.1.0 与 Qt 官方在线资料尚未核实。报告将把 API 设计假设与已读源码事实分开，不把记忆当官方证据。

## 阅读结论与优先级

|优先级|已核实的主要问题|证据入口|
|---|---|---|
|P0|源码确认排序调用销毁型replace；两次调用及析构返回时的别名推导产生悬空指针，Qt运行后果待测|第13.1节，connections/connectionwindow.cpp:825、connections/canconmanager.cpp:87|
|P1|满队列get失败后base sendFrame仍queue，可令队列表观为空|第2.4节，connections/canconnection.cpp:193、utils/lfqueue.h:53|
|P1|连续记录由GUI同步写盘，write/flush错误未可靠上报|第4节，mainwindow.cpp:1349、framefileio.cpp:2498|
|P1|时间戳seconds在model/native CSV链被丢弃；GUI清屏会重置采集时基|第4.1节，canframemodel.cpp:861、framefileio.cpp:2279|
|P1|静默约5秒会触发断开/重连；打开连接设置也会强制probe重连|第2.3/12.1节，connections/serialbusconnection.cpp:352、mainwindow.cpp:3064|
|P1|live Marker通常仅内存；native CSV不无损保存RTR/error|第4/5节，mainwindow.cpp:1921、framefileio.cpp:2274|

[FACT] 上表来自实际本地源码；故障运行表现/严重度评估属于[INFERENCE]，尚未进行Qt/Windows/硬件验证。

[INFERENCE] 推荐独立PCANBasicConnection + CaptureSession/SessionClock + 有界RawQueue/Writer，GUI仅作分析消费者；所有原生API和句柄由单worker所有。不得只将旧QFile移动到线程就宣称解决采集可靠性。

## 1. 本地源码版本基线

### 1.1 已核验的快照

[FACT] BlueV8 与 `/Users/yuzhang/SavvyCAN-QT6WIP` 的 416 个普通文件 SHA-256 完全一致（包含隐藏文件；不含 .git）。两目录均无 .git 入口。`config.h:4` 声明 VERSION=242，`config.h:9` GVRET=343；`CMakeLists.txt:2` project version=1.0，这些均不是 Git revision。

[UNKNOWN] 无法证明当前上游 QT6WIP 的版本、是否落后、是否存在相对真实上游的本地修改。相同快照不等于与 GitHub 一致。后续开发应以“经上游核验并固定的完整 commit + 本次哈希快照”为基准；现在不能指定虚构 commit。用户本轮禁止 Git 命令，故没有执行最初要求的 Git 起止检查；以完整文件内容哈希证明本轮边界，不能称为 Git clean。

## 2. CANConnection架构与完整数据流

### 2.1 当前类关系与完整数据流

```mermaid
classDiagram
    QObject <|-- CANConnection
    CANConnection <|-- SerialBusConnection
    CANConnection <|-- GVRetSerial
    CANConnection <|-- LAWICELSerial
    CANConnection <|-- SocketCANd
    CANConnection <|-- MQTT_BUS
    CANConnection <|-- CANserver
    CANConnection <|-- CanLogServer
    CANConnection <|-- PicoFlexRay
    CanConFactory ..> CANConnection : create
    CANConnection *-- LFQueue : CommFrame SPSC
    CANConnection o-- QThread : optional
    CANConManager o-- CANConnection : registered pointers
    CANConManager --> CommFrameModel : framesReceived
    CANConManager --> MainWindow : framesReceived
    MainWindow --> FrameFileIO : continuous CSV
```

[FACT] 工厂真实分支见 `connections/canconfactory.cpp:30-58`；枚举见 `connections/canconconst.h:16-29`，其中存在 KVASER 枚举但工厂无对应创建分支。当前不存在 PCANBasicConnection。

```mermaid
flowchart LR
    HW[CAN设备] --> QT[Qt SerialBus backend]
    QT --> RX[SerialBusConnection::framesReceived 工作线程]
    RX --> Q[LFQueue CommFrame]
    Q --> M[CANConManager 20ms GUI timer]
    M --> S[framesReceived signal GUI线程]
    S --> MODEL[CommFrameModel::addFrames]
    S --> WIN[MainWindow::logReceivedFrame]
    WIN --> IO[FrameFileIO::writeContinuousNative]
    IO --> FILE[static QFile continuousFile]
    MODEL --> ANALYSIS[表格 DBC 图形与其他分析窗口]
```

### 2.2 线程、队列与取帧逐项结论

|问题|证据与结论|
|---|---|
|线程如何启动|[FACT] `CANConnection::CANConnection`, `connections/canconnection.cpp:56-65`，构造函数 new QThread、moveToThread、自身迁移后 HighPriority start；线程不是 start() 才创建。|
|谁关闭线程|[FACT] `CANConnection::~CANConnection`, :69-77，quit/wait/delete；无 wait 超时。SerialBus 派生析构 :22-25 先 stop()。|
|piStarted|[FACT] 基类 start :81-106 用 BlockingQueuedConnection 将调用转入工作线程，设置 mStarted、读取 TimeClock，然后调用纯虚接口；SerialBus :28-63 创建 Qt device、连信号、启动 1s timer 并 connectDevice。注释“event loop 前”不能代替实际 queued event 路径。|
|piStop|[FACT] 基类 stop :124-145 跨线程 blocking invoke，只有 mStarted 时 piStop，最后置 false；stop 本身不 quit thread。SerialBus :77-85 stop timer + disconnectDevice，无排空、存盘确认或显式 delete mDev_p。|
|piSuspend|[FACT] 基类 :110-120 blocking 转发；SerialBus :66-74 置标志并 flush LFQueue；接收循环 :245-247 仍读取设备但丢弃。暂停不等于保留原始采集。|
|队列实现|[FACT] `utils/lfqueue.h:9-10,13-89`，固定数组环形缓冲，两个 QAtomicInt 索引 acquire/release，无 mutex。设计适用于单生产者单消费者，不是通用 MPMC；底层原子是否平台真正 lock-free 不能仅凭类名断言 [UNKNOWN]。|
|容量|[FACT] 基类 :35-36 pQueueLen；SerialBus 构造 :17 传 4000，环形队列空槽约定导致有效容量 **3999**。|
|满队列|[FACT] LFQueue::get :45-49 返回 nullptr；SerialBus :252-253,320-321 已经 readFrame 后只 qDebug，不再入队，即丢弃该帧。未见该路径累计 drop counter。release 禁用 debug 时连该消息也可能不见。|
|处理帧数|[FACT] Manager::refreshConnection `connections/canconmanager.cpp:194-224` while peek/dequeue 直到观察到空，无固定 batch 上限；不是“每次 4000 帧”或“20ms 接收一次硬件”。|
|20ms 路径|[FACT] Manager 构造 :18-23 QTimer timeout → refreshCanList :120-150 → 遍历所有连接 → refreshConnection。SerialBus 的设备接收与该 timer 独立。|
|积压|[INFERENCE] GUI 忙会推迟 Manager timer 及日志槽；工作线程仍可填满 3999 格。消费者无批量预算又可能反过来长时间占 GUI，多个连接公平性差。|
|信号线程|[FACT] MainWindow 构造 :184-186 创建/取得 Manager 并连接 model/this；main.cpp:89 在 GUI 线程创建 MainWindow。Manager 未移到其他线程；refreshConnection :223 的 emit 在 GUI 线程。设备的 framesReceived 信号是另一个信号，不可混淆。|
|AutoConnection|[INFERENCE] 按 Qt 的线程亲和语义，此处 Manager→model/MainWindow 同 GUI 线程为直接调用；Qt device→SerialBus 通常同 worker 为直接调用。emit 所在线程与 receiver affinity 决定行为，不是 C++ 指针声明或 sender 构造线程。跨线程版本需 Qt 文档/运行验证 [UNKNOWN]。|
|跨线程批次|[FACT] Manager signal `connections/canconmanager.h:69` 为非 const `QVector<CommFrame>&`，批次是栈上变量，不能原样改 queued 接日志线程。新信号必须值传递/不可变共享批次并明确 metatype，不能传栈引用。|
|Bus编号|[FACT] Manager :202-216 累加前序连接 numBuses，把局部 bus 加 busBase，原位更新 queue slot；getBusBase :109-117 同序。删除/重排会改变编号。CommFrame setBus/getBus `can_structs.h:285-289` 使用 quint8，存储虽 int，接口只能 0..255。|
|异常恢复|[FACT] SerialBus errorReceived :189-212、deviceStateChanged :167-187、testConnection :335-374、autoReconnect :404-415；Manager autoReconnectCheck :344-362 也发重连请求。仅 CONNECTED/NOT_CONNECTED 两态，不足表达驱动缺失、恢复中、数据丢失和写盘故障。|
|关闭未处理帧|[FACT] stop 不排空 LFQueue；Manager remove :79-85 不 drain；ConnectionWindow 删除流程 stop/delete。 [INFERENCE] 队列及设备中未取出的帧可能随关闭丢失。|
|退出风险|[INFERENCE] 工作线程阻塞设备 API 时 GUI 的 blocking invoke 及 destructor wait 可无限等待；若在工作线程自析构，wait 自身也有风险。应异步有限状态关闭、握手与明确失败超时，不使用 terminate 粗暴终止。|

### 2.3 无报文断开：确实存在两套机制

[FACT] `SerialBusConnection::testConnection`, `connections/serialbusconnection.cpp:352-355`：`mHadFrameSinceConnect && ++mNoFrameSeconds >= 5` 则 disconnectDevice。有效报文在 :242-243 清零并置 hadFrame，timer :43-49 为 1000ms；第一次报文前不会触发该 idle 条件，事件循环延迟意味着不是精确墙钟 5s。

[FACT] Manager::autoReconnectCheck :346-359 每 1 秒 tick、每第五次在 CONNECTED 且该窗口计数为零、历史见过帧时 queued autoReconnect。代码没有按 SERIALBUS 类型筛选，注释的“只 SERIALBUS”不能当事实；其他基类默认 autoReconnect no-op。两套机制可重叠。

[INFERENCE] 车辆休眠/静默总线会被误重连；排队请求不能解除正在阻塞的 API。Manager 内注释“stalled 时也有效”仅表示请求排队，不能保证即时恢复。BlueV8 新后端必须基于 API/设备状态判定，静默只记 idle，不主动重连。

### 2.4 第一轮已定位的边界缺陷

- [FACT] `CANConnection::sendFrame :193-201` 即使 get()==nullptr 仍执行 queue()；LFQueue release 不阻止满队列推进写索引。可能令满队列看起来变空，是接收日志路径的潜在连带风险，不是普通“丢一帧”。本轮仅记录，未修复。
- [FACT] `LFQueue::setSize :21-38` 不初始化/重置索引；setSize(0) 删除数组但不将 mSize 归零。size=0 get 存在模零，size=1 有效容量为0；必须限制初始化和 resize 生命周期。
- [FACT] `CANConManager::resetTimeBasis :46-55` GUI 线程直接 flush 活跃 worker 的队列；flush 写两个索引，并非并发清空协议。[INFERENCE] 可与正在写入/尚未 queue 的 slot 竞态，产生漏帧或旧时基帧。
- [FACT] `CANConnection::checkTargettedFrame :367-374` 虽对局部 bus 做夹取，foreach 仍用 frame.getBus()，越界保护没有真正覆盖访问。mutex 保护列表，但 raw observer 指针寿命仍需调用者先注销，不是仅加锁就能证明安全。

## 3. 数据结构与时间（第一轮）

[FACT] `can_structs.h:22-38` 真正结构为 CommFrame；不是继承 QCanBusFrame，CANFrame 未在该文件定义。TimeStamp 是两个 qint64 字段 seconds/usecs；构造可用 (0,全部微秒)，不自动正规化。应一律用 s*1000000+us 读取，不能只读 microSeconds 或强转 32bit。

[FACT] `can_structs.h:40-48` 含 classic、FD、FlexRay、LIN、Error、RTR、Invalid；没有 PCAN StatusFrame。:266-282 ID 29bit，超范围置 invalid，ErrorFrame.frameId()=0，error() 用 msgId 储存错误位 :362-375。standard/extended 位独立且 setFrameId 对大于0x7ff自动扩展。

[FACT] DLC 没有独立原始字段；payload QByteArray :349-356；FD/BRS/ESI 位 :306-334，方向是 isLocalEcho 的反值 :336-345。因此原始 PCAN LEN/DLC、MSGTYPE、状态位等必须在独立 raw record 中保存，不能只靠 CommFrame 无损归档。

[FACT] SerialBus :299-312：epoch 风格硬件时间 >= basis 时减 basis，否则用“读取当下 Manager elapsed”替代硬件时间；TimeClock=true :295-296 则用 currentMSecsSinceEpoch*1000，只有毫秒粒度。Manager 接收路径不重新算时间，只改 bus；发送路径 Manager :258-264 会设置时间戳。多个设备时间基准目前并没有完整同步模型。

[FACT] SerialBus :260 setReceived(true)，但 :293 又 setLocalEcho(recFrame.hasLocalEcho())，会覆盖方向。前面“全部Rx”注释不能保证最终全部Rx。

[INFERENCE] 对 PCAN 这类相对时钟，用读取时刻代替硬件时刻会把积压时间误当到达时间；同源 elapsed 并不能证明“无 drift”或保留到达间隔。现状不能同时保留 raw 硬件时间与 session 时间，需 raw envelope，勿在原字段偷塞状态。

[UNKNOWN] 候选 IPEH-002022 的 42µs 是用户指定重点，未取得官方手册，不能当已证实型号参数。API 微秒数值单位不代表 1µs 硬件精度；本阶段设计按可声明 resolution_us 的设备能力建模。

## 4. Continuous Logging 完整审计

[FACT] 完整调用链：Qt device → SerialBus::framesReceived(:221) → LFQueue → Manager::refreshConnection(:181) → emit framesReceived(:223) → MainWindow::logReceivedFrame(`mainwindow.cpp:1349`) → FrameFileIO::writeContinuousNative(`framefileio.cpp:2498`) → static QFile(`framefileio.cpp:17`)。model 槽在 MainWindow :184 先连接，日志槽 :186 后连接，同线程路径中模型处理通常先于写盘。

|检查项|证据、影响|
|---|---|
|线程/GUI|[FACT] 日志槽和 Manager/model 都在 GUI；writeContinuousNative 逐帧格式化再 write，:2501 还每批 qDebug。[INFERENCE] 磁盘慢、模型慢、GUI 阻塞都影响归档。|
|写入返回值|[FACT] :2476 检查 open，但 :2480-2481 header、:2504 每行 write 均忽略结果；函数只要打开就返回 true，MainWindow :1356,1375 也不处理返回。|
|flush|[FACT] flushContinuousNative :2509-2515 返回 QFile::flush；MainWindow :1425 丢弃结果；GUI updateTimer :299-300 为250ms，>8次即名义2.25s，GUI忙时更长；并非逐帧持久化。|
|磁盘满/拔出|[FACT] 本连续日志链无 error latch、剩余空间监控或 Health Log。[INFERENCE] 文件仍 open 时写失败可能被当作成功，LOGGING 指示继续闪烁。|
|崩溃恢复|[FACT] CSV逐行，不要求二进制全文件尾部索引；notes是可选尾部块。[INFERENCE] 已完整写出行通常可恢复，缓冲尾部可能丢失/截断；不能保证完整原生 loader 安全接受任意坏尾。|
|完整收尾|[FACT] stop菜单 :2111-2112 close+finish notes；MainWindow::~MainWindow :365-374 无 closeContinuousNative/finishContinuousLogNotes，closeEvent :435-456 也没有采集排空握手。[INFERENCE] 正常进程退出可能由 static QFile 析构关闭，但不等价有序 drain、错误检查和完整 notes。|
|原生CSV|[FACT] :2274-2315 行含 timestamp/id/extended/dir/bus/len/data，可追加 FD+BRS+ESI、FR 标记；:2318-2427 可重新导入。|
|RTR/Error|[FACT] nativeCSVRow不写RTR类型或Error位，loader :2370统一先CANDataFrame；Error frameId()返回0。即便内存区分，原生CSV不能无损回读RTR/Error/PCAN状态，不能以兼容为名承诺无损。|
|Save Filtered|[FACT] MainWindow::handleSaveFilteredFile :2199-2201 取 filtered list 走 saveLog，独立于 continuous。连续 filtered :1368-1375 用 passesFrameFilters，而非直接保存显示列表，changing-only/覆盖模式的视觉结果不必等同输出。新增 raw 不应受任一GUI过滤影响。|
|自动分卷|[FACT] 本连续写盘函数没有大小/时间分卷、segment清单、连续序号或跨卷检查点。手工重开也不是分卷协议。|

### 4.1 时间戳和损坏文件的附加严重问题

- [FACT] `nativeCSVRow :2279` **只写 timeStamp().microSeconds()**；`CommFrameModel::addFrame`, `canframemodel.cpp:861` 同样只用 microSeconds 减 offset 并置 seconds=0。TimeClock=true 用 fromMicroSeconds 分出 seconds 后，model 和CSV会丢失 seconds。因此“字段64位”不代表端到端正确；一秒边界要专门回归。
- [FACT] `loadNativeCSVFile :2334` 未验证 header 长度就访问 at(23)；:2349仅 tokens>=5，却 V2 :2391读 tokens[5]；:2388取tokens[3].at(0)未判空。截断/畸形CSV存在越界或断言风险，不能保证崩溃文件原样安全重导入。
- [FACT] loader :2351 若时间字符串长度<=3就改用 Utility::GetTimeMS()增5，不采用CSV原值；例如正常session最早0..999µs会被改写。读整数转换也未普遍检查ok，错误字段可能默认为0。
- [FACT] `continuousFrameCount/FirstUs/LastUs` 仅在MainWindow构造 :122-123重置，整个文件检索无新的开卷重置；两次连续录制 notes 计数可能累计。filtered路径不更新这些统计；停止filtered :2144不finish notes，从unfiltered切换filtered :2151也不finish旧notes。
- [FACT] `clearFrames :1472-1488` 重置时基但不停止continuous；`normalizeTiming :1491-1494` 改model时基，不改已经写出CSV。[INFERENCE] 同一日志可能时间回零，Marker 与CSV不一致。
- [FACT] `CommFrameModel :68-78` 预留大数组，不是严格容量保证；:1004-1018每批开始判断近满删5%，本批仍可扩容。默认x64一千万frame，两份列表，且旧注释的56bytes不应作为新增字段后的sizeof证据。长时GUI内存与插入/删头开销需测。

### 4.2 三种方案对比与推荐

|方案|优点|不足|判断|
|---|---|---|---|
|A直接复用Continuous|界面/CSV接口少改；现有操作熟悉|GUI同步、写错不报、无raw元信息、无分卷、无有序drain；仅把QFile移线程仍受GUI供数|[INFERENCE] 不适合作可靠原始采集主路径；保留作传统导出|
|B Connection处分流Raw Queue+Writer|接收不依赖Manager；raw可存所有flags；改动可控|多个生命周期/时基/Marker/健康状态容易分散；若raw入口放在Manager仍失败|[INFERENCE] 可作为最小可验证里程碑|
|C独立CaptureSession管理器+B数据路径|统一session、时钟、writer、health、segment、重连和stop；GUI分析仍走原Manager|新增模块和状态机更多；需明确资源所有者，避免两个线程调用同一PCAN句柄|[INFERENCE] 推荐C（内部采用B），不是再创建第二个独立CAN_Read消费者|

[INFERENCE] GUI卡顿仍存盘的必要条件：PCAN工作线程在转CommFrame前把每条raw结果提交到独立有界队列，由Writer直接消费；GUI/LFQueue/Model均不是raw的上游门控。raw队列满不得等待GUI、不允许静默丢弃，也无法在无限磁盘停顿下保证无限采集：准确记录drop、序号范围、故障状态并继续有限诊断或受控停止。

## 5. Marker / LogNotes 审计

[FACT] 实际类为 `LogMarker`（`lognotes.h:17-23`）含qint64 timeUs与text；无独立Marker类。LogNotes::addMarker(`lognotes.cpp:80-85`) upper_bound按时间稳定插入，CSV和Markdown以微秒整数/六位秒文本表示。

|问题|源码证据|
|---|---|
|时间来源|[FACT] MainWindow::markerTime :1864-1885；先要求filteredFrames非空，采集中扫描all list取最大时间；停止/暂停且选中有效单元格时用选中行，否则最新frame。**不是按键时刻**，安静总线可落后数秒，若过滤结果为空则即使raw有帧也不能标记。|
|文本按钮|[FACT] addLogMarker :1891-1903在对话框前取时间，不是输入完成时刻；preset :1930-1942无文本对话框，但有activeModalWidget屏蔽。|
|立即保存|[FACT] addMarkerAt :1911-1914调用saveMarkersBack，但 :1921要求已有可写logNotesFile且文件存在；新live capture常为空，因此不能泛称“立即落盘”。|
|已有日志|[FACT] saveMarkersBack :1923-1926 native写CSV尾块，其他格式写sidecar；失败弹窗。writeSidecar(`lognotes.cpp:301-306`) truncate后写、检查长度但无原子替换与durability确认；native :410-442先resize旧notes再写新块，失败可丢旧notes。|
|Sidecar加载|[FACT] FrameFileIO::loadLogNotes :125-128先读原生尾块再sidecar；suffix=`.notes.md`（lognotes.h:72），保留原日志扩展名，例如a.csv.notes.md；MainWindow::loadNotesOfLog :1833-1843设置可写路径并清Undo。|
|live崩溃|[INFERENCE] 尚未保存且无logNotesFile的Marker仅在内存，强退会丢。continuous停止finish notes才写尾块，不能当作采集中持久化。|
|Undo|[FACT] :1970-1989仅撤销当前打开/清空以来addedMarkers，按时间+text倒查；byNextKey会stepBack，再saveMarkersBack；不是持久化撤销日志。|
|Next Marker含义|[FACT] addNextPresetMarker :1946-1966是“添加下一个预设文本”，不是跳到下一个已存在Marker；已存marker点击经LogNotesPanel markerActivated → goToLogTime（mainwindow.cpp:273）。|
|快捷键|[FACT] :2004-2017 QShortcut和QAction为ApplicationShortcut；不是系统全局热键。MarkerPresets :146-156存QSettings，nextIndex仅内存 :header40-43。|

[INFERENCE] 兼容设计：以独立marker journal为采集事实源，存session UUID、marker UUID、source、t_event_session_us、host monotonic、最近raw seq/time及误差/校准epoch；新增/撤销均append事件，稳定ID，禁止原位重写正在录制CSV。收尾/恢复时导出原LogNotes的timeUs/text与notes sidecar/尾块，旧分析工具可读；扩展精度和关联字段放manifest/新journal，不假定旧loader认识新列。

[INFERENCE] USB HID按钮两路：模拟键盘最易接现有preset但受焦点、modal、auto-repeat影响；专用HID输入服务可按VID/PID/设备身份解析，去抖、按下沿时间、设备重连与长按规则，直接投SessionClock/Marker服务，不等待GUI；不读取任意键盘内容。Windows Raw Input/HID API具体接口与权限待核验 [UNKNOWN]。硬件延迟、抖动需 [HARDWARE TEST REQUIRED]，不需车辆。

[INFERENCE] 本地语音仅定义接口：音频块带monotonic采样时刻，离线识别在独立worker输出关键词/识别置信度/音频时间范围；Marker采用约定的语音起点/终点时间，不能用识别完成时刻；用户误触修正为journal撤销。模型、授权、CPU占用、音频隐私存储和准确率均 [UNKNOWN]，本轮未实现语音。

## 6. PCAN-Basic 原生集成设计（未开发）

### 6.1 官方证据边界与5.1.0核验清单

[FACT] 项目范围find/grep未找到PCANBasic.h、PCANBasic.dll/.lib或官方SDK，只有PCAN文件格式导入导出，并无PCAN-Basic后端。本轮按用户限制不进行网络查询，因此**未完成5.1.0头文件/手册逐项官方核验**，以下不是可直接编译的API规格。不得把用户提供的5.1.0称为已确认最新版本。

[UNKNOWN] 待核验官方入口：[PEAK PCAN-Basic](https://www.peak-system.com/products/software/development-packages/pcan-basic/)；[SavvyCAN上游](https://github.com/collin80/SavvyCAN/tree/QT6WIP)。链接仅为后续验证位置，本轮未访问，不能作为支持当前断言的已读引用。5.1.0需要保存SDK包哈希、PCANBasic.h与版本记录、许可、帮助文档、x64 DLL签名及版本，形成可追溯资料包。

|定义/参数|本地核验状态|设计中的预期用途与待验证点|
|---|---|---|
|PCANBasic.h|[UNKNOWN] 缺失|确认包含、packing、typedef宽度、调用约定、导出名、API版本；不手写ABI|
|TPCANMsg|[UNKNOWN]|预期classic ID/MSGTYPE/LEN/DATA[8]；实际布局/大小必须以5.1.0头文件为准|
|TPCANStatus|[UNKNOWN]|按返回位掩码保存，确认组合状态、严重性、哪些API会清状态|
|TPCANTimestamp|[UNKNOWN]|预期millis、millis_overflow、micros；宽度/时间起点/重置语义待核实|
|CAN_Initialize|[UNKNOWN]|classic初始化，参数默认值、共享客户端模式和已初始化返回值待核验|
|CAN_Uninitialize|[UNKNOWN]|仅关闭自身拥有的channel；不以全局句柄影响其他客户端|
|CAN_Read|[UNKNOWN]|逐条读取并持续排空，确认返回值与输出有效性，禁止把未初始化内存当帧|
|CAN_GetStatus|[UNKNOWN]|健康查询；是否清除错误标记/状态需确认，避免定时查询吞掉接收证据|
|CAN_SetValue/CAN_GetValue|[UNKNOWN]|参数长度/读写限制、未初始化可否设置与readback语义必须核实|
|PCAN_LISTEN_ONLY|[UNKNOWN]|确认设置阶段（尤其初始化前）、多客户端一致性；无法证明被动则不进入采集|
|PCAN_RECEIVE_EVENT|[UNKNOWN]|确认HANDLE传递方式/BufferLength、Windows事件语义、注销方法及队列剩余时的行为|
|PCAN_ATTACHED_CHANNELS|[UNKNOWN]|确认枚举计数查询、TPCANChannelInformation结构、字段可用性和动态设备变化|
|PCAN_ERROR_OVERRUN|[UNKNOWN]|预期controller overrun状态；非精确丢帧数，语义待官方确认|
|PCAN_ERROR_QOVERRUN|[UNKNOWN]|预期driver receive queue overflow；与上项独立保存，非精确丢帧数|
|PCAN_ERROR_QRCVEMPTY|[UNKNOWN]|预期正常排空终止条件；若与其他错误组合不可只用等号漏报|
|PCAN_BUSOFF_AUTORESET|[UNKNOWN]|是否适合被动采集、默认值、与其他客户端的共享影响待核实；不得默认启用恢复即保证安全|
|32768接收条目|[UNKNOWN]|用户要求核查的容量，未有官方证据；是否每客户端/每channel/版本、状态帧是否占槽、满时丢新/旧均待核实|
|IPEH-002022 42µs|[UNKNOWN] [HARDWARE TEST REQUIRED]|硬件型号对应、隔离能力、classic/FD、timestamp分辨率及实际固件版本需产品手册+实物验证|

### 6.2 接入边界与API包装

[INFERENCE] 新建 `PCANBasicConnection : CANConnection`，在CanConFactory增加独立新类型（只追加枚举，避免已存配置数字含义变化），不继承SerialBusConnection，不经Qt peakcan插件。继承基类保留分析入口，同时要覆盖新后端发送接口使其直接拒绝发送，避免base::sendFrame先入local-echo再piSendFrame拒绝所带来的假Tx/满队列风险。拒绝路径应在入队前完成（可通过基类可控扩展或上层capability路由，具体改法留开发阶段）。

[INFERENCE] 独立 `PcanApi` 接口包装DLL符号、类型和错误文本；只在单worker调用channel API。真实实现和scripted fake实现可互换，fake只用于软件测试，不能替代硬件API兼容性证明。保持封装足够薄：不在wrapper内暗自重连、改模式或吃掉status。

[INFERENCE] 推荐QLibrary或受控LoadLibraryEx动态加载：指定安装目录绝对路径，解析所需导出函数并整体校验，记录DLL完整路径/version/hash；缺DLL时程序仍能打开历史CAN日志、显示可操作的连接错误。必须防止当前工作目录/用户日志目录DLL替换；不得同时让插件和原生后端争用同一channel。

[INFERENCE] `.lib`通常是DLL导入库，不应误称“静态包含驱动的PCAN-Basic”。常规导入链接类型检查较简单但可能因DLL缺失导致进程启动失败；动态加载可降级且容易注入fake，但签名、calling convention、符号名、DLL卸载生命周期由应用负责。是否提供真正静态库以及再分发权限均 [UNKNOWN]。x64进程只加载x64 DLL；DLL和头文件锁定成对版本，不把32bit文件仅改名。

### 6.3 枚举、占用、被动模式与恢复

[INFERENCE] 枚举返回channel handle、device family/name、device number/ID及可用能力；持久配置使用“设备稳定身份+通道序号”，不只保存USB槽位/瞬时handle。API设备家族未必能区分订单号IPEH-002022；型号应结合产品标签/官方能力表验证，多同款/同ID时让用户显式选择且记入manifest，禁止猜测。

[UNKNOWN] PCAN-View打开并不必然意味着独占失败；多客户端能否共用取决于驱动、bitrate、listen-only和API参数。测试兼容配置共存、配置冲突与不兼容API占用，分别呈现实际status；绝不能无条件reset/uninitialize其他客户端来“抢设备”。

[INFERENCE] 被动连接采用fail-closed顺序：选择确认的设备 → 配置期设listen-only（设置阶段待官方核验） → 初始化 → readback和capability检查 → 注册接收事件 → 首次drain → 进入Capturing。若参数必须初始化后才能设置，要官方证明无发送/ACK过渡窗口，否则不接受该设计。禁用所有发送/桥接/OBD主动轮询/脚本发送入口；界面checkbox、禁止CAN_Write、listen-only都不是彼此替代。新backend没有发送能力也要检查现有FrameSenderObject、OBD窗口、桥接路径不会触发设备配置改变。实物用独立ACK/波形工具核实无ACK/主动error行为 [HARDWARE TEST REQUIRED]，在台架完成，无需车辆。

[INFERENCE] 状态机：Unavailable → Enumerated → Configuring → Initializing → Capturing → Stopping → Closed；错误转Recovering或Faulted，DiskFault独立。每通道只有一个资源owner；初始化/停止命令序列化且幂等，generation token丢弃过期回调；重复Start不重复CAN_Initialize。

[INFERENCE] USB拔出：保存首次原始API状态/最后seq和时间，通知Session产生gap，不把无报文当拔出；禁用notifier、注销事件、仅关闭自己句柄。重连指数退避、有上限/可取消，先枚举再按稳定身份匹配，重新验证listen-only/bitrate，创建新device_clock_epoch，不把新硬件时钟假接到旧epoch。

[INFERENCE] 休眠/唤醒：Windows电源通知映射成session事件，休眠前尽力drain/flush但不能保证强制休眠给予时间；醒后重新枚举/核验，不信任旧event/handle，记录不可观测区间和新校准。单调时钟在不同系统/休眠语义与QPC映射需本地官方资料及Windows实测 [UNKNOWN] [HARDWARE TEST REQUIRED]。

### 6.4 接收机制比较与Qt6推荐

[UNKNOWN] 下表为候选机制比较，不是PCAN-Basic 5.1.0或QWinEventNotifier支持情况的官方确认；PCAN参数、事件语义、能力与最小Qt版本均保持未核验，推荐均为[INFERENCE]。

|机制|优势|风险/边界|推荐|
|---|---|---|---|
|固定timer轮询|最容易fake和控制；无Win HANDLE集成|间隔增加driver积压；过短耗CPU；GUI timer尤其危险|[INFERENCE] worker内备用机制/可配置watchdog，不能GUI轮询|
|PCAN_RECEIVE_EVENT|[UNKNOWN] 预期可在有数据时唤醒以减少空读，驱动事件语义未核验|必须核验事件注册/注销与empty竞态；event不代表恰好一条消息|[INFERENCE] 主接收触发源|
|Windows Event Object + WaitForMultipleObjects|可同时等rx/stop，关闭容易唤醒；不依赖Qt事件分发|专用阻塞线程不能同时依赖该线程QTimer/queued控制，双owner更复杂|[INFERENCE] 若Qt notifier实测受限时备选，明确专用run loop和命令队列|
|QWinEventNotifier + QThread event loop|和现有Qt worker、queued控制、健康timer一致|平台限定、HANDLE创建/销毁线程、持续激活饥饿需测；支持Qt版本待验证|[INFERENCE] 首选方案|
|再加一个独立读取线程|可用原生wait loop|若Connection也读同channel则破坏顺序/状态归属；额外同步复杂|[INFERENCE] 不叠加第二个reader；Connection工作线程就是唯一reader|

[INFERENCE] 生命周期建议：worker内创建Event（auto/manual reset类型严格按5.1.0官方示例，当前UNKNOWN），注册PCAN_RECEIVE_EVENT，创建与启用QWinEventNotifier；初始化后主动drain一次覆盖注册前窗口。activated进入drain guard，反复CAN_Read直到QRCVEMPTY，所有valid data/status/error分别归档；非empty错误计数并按严重性决定退出/恢复。每轮限制帧数/耗时，例如1024条或2ms后若仍有数据则安排**显式后续drain**，不能单纯等待新边沿，否则队列剩余帧可能永远无人读取。值为初始压测参数，不是测得性能。

[INFERENCE] 不在排空后盲目ResetEvent，否则可能清掉“最后一次empty判断之后新到帧”的唯一通知；用官方事件语义+软件pending续排空+同worker的低频兜底状态检查。watchdog不允许在别的线程同时CAN_Read。重连、健康查询、notifier回调、stop全部同worker序列化，避免reentrant API调用。

[INFERENCE] 关闭顺序需先禁止新start/reconnect，完成当前有界drain → 禁用notifier → 按官方方法注销接收事件 → 核验无待执行callback → Uninitialize自身channel → 销毁notifier/CloseHandle → 向Writer发end-of-producer → Writer排空、flush、检查错误、关闭segment、提交manifest → UI收到Stopped再退出线程。车辆持续发送时driver无法无穷排空，停止应有明确截止点/最后seq；Uninitialize后到达数据不承诺记录。DLL在所有worker结束、对象和函数指针不再使用之后才卸载。

## 7. 统一SessionClock与原始时间保留

[INFERENCE] SessionClock是CaptureSession所有的不可变起点+线程安全只读服务，不复用可被clearFrames修改的Manager timer；采用monotonic时间表示session_us，UTC仅保存起始锚点和采样校正记录；禁止按系统时间跳变重写已经记录的frame。GUI清屏/normalize只作用view，不重置raw时基。

[INFERENCE] RawRecord包含schema_version、session_uuid、device_identity、channel_key、device_clock_epoch、seq(64bit)、raw_msgtype、raw_len、raw_id、raw_data、API status及输出有效性、原始timestamp字段、device_us64、host_rx_monotonic、session_us、clock_mapping_id、resolution/uncertainty、direction；status事件独立record kind，不伪造为普通CAN ID=0帧。CommFrame仅是分析适配视图，完整性以raw record为准。

[UNKNOWN] 若5.1.0 TPCANTimestamp确认为32bit millis+16bit millis_overflow+micros，则候选转换公式为：`device_us = ((uint64(millis_overflow) << 32) + uint64(millis)) * 1000 + uint64(micros)`。必须先扩位再shift/multiply；该公式未核对实际typedef。32bit毫秒周期约49.71天；若错误只用32bit微秒约71.58分钟即回绕；不能将二者混淆。48bit毫秒总跨度远超24h，但设备重置/重连需新epoch，不能只按数值减小判wrap。

[INFERENCE] 每epoch定义`session_us = offset + scale * (device_us - device_anchor_us)`；raw整数永不改写。初始offset来自硬件/主机时钟配对采样（如果API无直接同步，首次帧read前后monotonic样本只给带延迟的锚点）；first-read timestamp不是精确硬件同步。积压、USB传输、调度均构成误差。scale默认1只是假设，长时漂移需要台架参考源估计并版本化校准，不逐帧用到达时刻替换原始间隔。

[INFERENCE] 跨设备使用各自epoch和mapping，不承诺物理同步；同一device时间相同可用seq排序，禁止人为每帧+1µs伪造精度。内存适配到现有链先使用`TimeStamp(0, session_us)`，避开当前consumer只读microSeconds的缺陷；正规化类型是后续兼容改造任务，不能声称原链天然安全。

[INFERENCE] Marker保存t_event与nearest_raw_seq/time及相差；GUI槽执行、HID收到、语音采样各自是不同事件时间定义，均有可声明延迟，无法保证“物理按钮按下与CAN相差1µs”。保留raw硬件+session+UTC锚点后可追溯转换。42µs若官方证实，是量化分辨率，不是Marker端到端误差保证，也不等价timestamp相邻必差42µs。

[INFERENCE] 分卷只改文件容器，不改变session起点、seq、epoch或clock mapping。segment manifest记首尾seq/session时间、raw/marker/health的计数、丢弃区间、hash、commit/SDK版本；下一卷首seq应前卷末seq+1，若非连续必须有gap事件，禁止无声补帧。

## 8. Overrun与Health Log

|故障层|可观察来源|应记录|不能声称|
|---|---|---|---|
|controller overrun|[UNKNOWN] 待核实PCAN_ERROR_OVERRUN及status消息|首次/末次时间、位掩码、观察次数、epoch|硬件实际丢了N帧，除非有官方计数器|
|driver queue overrun|[UNKNOWN] 待核实PCAN_ERROR_QOVERRUN|raw API证据、接收线程排空耗时、estimated backlog压力另列|把告警次数当丢帧数；把32768当已证实当前运行容量|
|SavvyCAN LFQueue满|[FACT] get==nullptr目前仅debug|[INFERENCE] 自建gui_queue_drop/hwm，seq范围|冒称硬件丢帧|
|Raw capture queue满|[INFERENCE] 新增应用队列|accepted/drop、hwm、容量、首次/末次丢弃seq|静默覆盖旧帧仍宣称完整|
|Logger queue满|[INFERENCE] 如另有编码/写盘队列分别统计；单队列设计则标not applicable|独立drop与stall，避免和raw重复相加|重复计算同一丢帧|
|Disk write failure|[FACT] 原链忽略write；[INFERENCE] Writer检查每次返回|error code、期望/实际bytes、最后完整record/offset、flush和durable watermark|写入系统缓存等于断电可恢复|
|USB disconnect|[UNKNOWN] PCAN状态码具体映射|API错误、枚举结果、电源事件、gap epoch|总线静默就拔出|
|Bus-off|[UNKNOWN] API位/状态帧核验后使用|状态迁移、恢复动作、被动模式验证|有过bus-off就必然发过CAN数据；未经验证自动reset安全|
|Error Passive|[UNKNOWN] API版本与硬件是否提供状态|原始状态与能力字段|从总线FPS估算TEC/REC|
|Error Warning|[UNKNOWN] API位/阈值需官方核验|状态位和告警迁移|用软件队列占用率代表硬件错误率|

[INFERENCE] 硬件TEC/REC、USB内部缓冲占用、每层精确lost count、物理总线错误帧全量细节，不在本地已验证接口中。未取得官方能力时一律null/unsupported/unknown，不填0。CAN负载估算只能叫应用估算，无法观察的stuff/error/retransmission不应伪装实测硬件百分比。

[INFERENCE] driver“32768条”即使证实，也不是采集缓存时长保证。假定帧率r，每次唤醒应排空到empty，停顿容限约capacity/r；例如假定10000帧/s，3999仅约0.40s、32768约3.28s。这只是示例，不能作为1Mbps实际最大FPS或硬件规格。每层服务率必须长期大于到达率，容量只吸收有限突发。

[INFERENCE] Health独立append JSONL/版本化binary，和raw分开文件，含单调+UTC、session、channel、seq水位、API码、state、queue fill/hwm、drops、writer延迟、bytes、flush/持久化水位、disk free、power/reconnect事件。周期统计（例如1s）+立即故障事件；高频重复告警聚合计数保留first/last，避免日志风暴拖垮receiver。

[INFERENCE] Health也可能写失败；同盘拔出时不能承诺独立文件仍可靠。内存有界emergency ring+原子故障状态，UI异步展示且保持红色latch，必要时可选另一物理卷/Windows事件日志（后续确认权限），重启时从manifest判断unclean。应用自建drop计数与硬件未知损失应分别显示。

## 9. 独立存盘的具体协议

```mermaid
flowchart TB
    Device[PCAN USB + PEAK driver] --> Reader[PCANBasicConnection 唯一API owner worker]
    Reader --> Raw[RawRecord seq + hw timestamp + session mapping]
    Raw --> RQ[有界Raw SPSC 每channel独立]
    RQ --> Writer[CaptureWriter 独立线程 唯一文件owner]
    Raw --> GQ[兼容CommFrame LFQueue GUI可以丢并计数]
    GQ --> Manager[原CANConManager]
    Manager --> GUI[原Model/MainWindow及分析功能]
    Clock[SessionClock 不因清屏重置] --> Reader
    Clock --> Marker[GUI / HID / 语音接口 Marker事件]
    Marker --> MQ[有界Marker队列 保留输入时间]
    MQ --> Writer
    Reader --> Health[Health事件/统计队列]
    Writer --> Health
    Health --> HW[HealthWriter独立文件]
    Writer --> Segments[追加Raw segments + 检查点]
    Writer --> Compat[兼容native CSV导出]
    Writer --> Manifest[Session manifest / marker journal]
```

[INFERENCE] 以上均为拟新增架构；当前源码不存在图中的CaptureWriter/SessionClock/HealthWriter。保留原分析路径不是保留既有日志可靠性缺陷作为数据源。

[INFERENCE] 每channel reader到raw queue为SPSC；Writer轮询/唤醒聚合多个SPSC，以有限批次轮转保障公平。Marker来源GUI/HID/语音是多生产者，不能直接塞进SPSC；使用短锁MPSC或独立每源队列。Health多源同理。唤醒合并，避免每帧queued signal变成无界Qt event queue。任何生产者不可持有writer/GUI锁调用PCAN API。

[INFERENCE] 配置容量按条目和bytes双限制、测得峰值frame size和可承受disk stall选取；例如初始候选65536记录/channel只是预算，必须计算实际raw record内存，不能说65536足够24h。若峰值rate为r、预留停顿t，则capacity>=r*t+突发余量，持续writer吞吐低于输入时任何有限容量最终都会满。

[INFERENCE] 归档选型建议：权威raw容器用有长度/record kind/seq/CRC的追加记录或块，保留所有TPCAN字段和状态；普通CAN CSV作为可重建兼容导出。若用户要求CSV为唯一权威格式，则需扩展CSV schema、严格转义、元信息列、独立导入器及损坏行恢复；不能宣称现有原生CSV已经满足无损要求。phase2先比较吞吐/空间/恢复复杂度再固定格式，默认raw+兼容导出。

[INFERENCE] Writer按批次格式化/写入，处理partial write直至剩余写完；-1或0进展触发故障，不无限忙重试。每次write与flush检查、粘滞故障、记录最后完整offset和accepted/written/durable三种水位。QFile flush只推进到OS可见，断电保证需Windows FlushFileBuffers策略与硬盘实测，不能混称。durability间隔（候选1s）可配置并记录承诺窗口，不能保证零丢尾。

[INFERENCE] 分卷按bytes/时间上限触发，完成当前record后关闭并检查，先保证下一卷能安全创建再推进；唯一session_uuid目录、独占新文件名、不覆盖已有卷。manifest事务更新用临时文件+同卷原子替换，检查返回和持久化顺序；文件系统语义及Windows杀毒/锁文件失败都需测试。active卷保持可恢复标志；无end record视为unclean，但不能仅靠end record证明数据已落介质。

[INFERENCE] 重启恢复：读取manifest → 扫描active segment到最后通过长度边界/CRC/seq检查的record → 识别孤立或部分提交卷 → 生成单独恢复报告/副本，不自动修改用户原始文件 → replay marker add/undo journal → 对照Health gap和计数 → 重建兼容CSV。CRC只发现随机破损，不认证文件；SHA-256用于关闭卷/交付完整性，不能修复丢失数据。

[INFERENCE] 正常停止需独立屏障：禁止新启动 → 所有reader报告最后accepted seq（截止边界） → writer排空所有已接受记录 → markers/health排空或记明确gap → flush/close并核验 → manifest写clean → UI显示已完成。关窗口时不得提前delete file-owner或退出事件循环；禁止靠析构“顺便保存”。Writer卡住时UI仍可响应但不显示成功；不能粗暴terminate正在写文件的线程。

[INFERENCE] 两个日志系统并存时，BlueV8权威raw writer与原FrameFileIO::continuousFile不共享QFile；原连续菜单应明确其传统导出地位并避免两路选择同一目标。Save Filtered Log继续从模型导出，不改变raw。分析中清屏、overwrite、normalize和过滤不得影响raw seq、session clock和marker journal。

## 10. Windows x64 构建审计与方案

### 10.1 已有构建事实与缺口

|项目|证据/判断|
|---|---|
|Windows2022/MSVC2022|[FACT] `.github/workflows/build.yml:114-133` 已配置windows-2022并调用VS2022 Enterprise vcvars64；.github/workflows/fork-build.yml:49-72亦然。说明已有意图，不证明当前CI通过；runner当前支持情况、最新Qt包与CI结果未联网核验 [UNKNOWN]。|
|Qt/C++/CMake|[FACT] CMakeLists.txt:1-19 CMake>=3.21、Qt>=6.4、C++17；SavvyCAN.pro:7-15要求Qt>=6.5、C++17；两workflow使用6.10浮动minor；README.md:48-50还写Qt5.14及Qt6.9测试，不能以README替代代码。|
|Qt API最低版本|[FACT] connections/canconnection.cpp:60使用`!moveToThread(...)`返回值；[INFERENCE] 该bool返回API可能要求比宣告6.4/6.5更高的Qt版本，应按选定Qt头文件编译核验，不把最低版本声明当兼容证明。|
|必需模块|[FACT] CMake:193-204 Core、Gui、PrintSupport、SerialBus、SerialPort、Widgets、Help、Network、OpenGL、Qml(QJSEngine)、系统OpenGL；保留分析功能时不能因新PCAN不用SerialBus就删除它（CommFrame/其他连接也依赖）。DBus仅USE_DBUS且Unix非Apple :207-209。|
|qmake差异|[FACT] .pro:11无条件dbus，:298无条件LIBS+=libopengl32，MSVC另有:283-284 opengl32.lib；CMake只链接OpenGL::GL。qmake在Windows可能模块/库名失败 [INFERENCE]。可选libusb qmake依赖pkg-config :287-292，CMake :211-235还支持直接路径。|
|Debug/MSVC|[FACT] CMake:27-35 Debug直接用GCC/Clang选项-Wall/-g/-O0及可选-fsanitize，未按MSVC分支；多配置生成器不能仅凭CMAKE_BUILD_TYPE确定配置，Release宏 :187-189同理。[INFERENCE] 需要编译器/配置generator expression改造后才能承诺Debug可用。|
|部署方式|[FACT] .github/workflows/build.yml:135-162手工拷DLL/插件，未运行windeployqt，未列Qt6Help.dll及其传递依赖；translations目录未明确mkdir且未在Windows步骤生成qm。fork版:103-104增加tls、:93增加libusb DLL，但同样手工遗漏风险。|
|安装包|[FACT] 当前Windows产物是package目录/上游zip，项目find未发现Inno Setup .iss；不是已有可升级安装器。|
|PCAN库|[FACT] 当前构建没有PCAN DLL/.lib部署步骤；运行时动态加载可使主程序不链接PCANBasic.lib，但头文件仍须来源固定且合法使用。|
|本地验证条件|[FACT] command -v及常见固定路径未发现cmake/qmake；clang++尝试失败，xcode-select报Xcode developer tools不存在。未安装环境、未执行CMake配置、未宣称构建通过。|

[FACT] `.github/workflows/fork-build.yml:2` 注释称基于QT6WIP `3288f1f`；`docs/log-notes-roadmap.md:15` 记录功能曾并入fork-ci `bb54d73`。这些只证明文件中写了该历史说明，不证明本地HEAD是任一hash。当前快照包含fork工作流、LogNotes等扩展，不能直接叫“未经修改的上游”。

### 10.2 推荐可复现流水线（未来实施，不在本轮执行）

[INFERENCE] 采用CMake作为BlueV8唯一发布构建入口；明确windows-2022、VS2022 x64、C++17及Qt的确切patch/架构（msvc2022_64是否可用需当次Qt发行核验），固定SDK/构建工具版本和下载哈希。Actions引用固定可审查的版本或commit，增加workflow_dispatch/PR校验，不沿用推送即发布/发Discord的上游通知动作。本轮没有运行workflow或发送任何消息。

[INFERENCE] 流程：获取固定源码commit → 安装已锁定Qt与工具链（由未来CI执行） → `cmake -S . -B build -G "Visual Studio 17 2022" -A x64` + Qt prefix → `cmake --build build --config Release` → 独立单元测试target/CTest → staging → 同一Qt安装的`windeployqt --release`及明确编译器运行库策略 → 显式资源/插件/PCAN DLL → 无Qt/PATH依赖的干净Windows冒烟测试 → Inno Setup x64安装器 → 升级/卸载验证 → SHA-256、构建清单和artifact。以上命令是方案示例，未执行，Qt参数以固定工具版本文档验证。

[INFERENCE] 部署至少校验：platforms/qwindows.dll；imageformats所需格式；样式插件按使用；Qt Help/Sql等传递依赖由windeployqt检测后实际启动验证；Network功能需tls（Schannel或选定后端及依赖）；SerialBus原后端canbus插件保留。新PCAN原生连接不依赖peakcan插件，保留旧插件时禁止同设备双开。Qml模块用于JS不等于一定有QML UI；是否需要qmlimportscanner按实际资源检查，勿盲目复制整个Qt。

[INFERENCE] PEAK驱动和PCANBasic.dll是不同依赖。DLL放受控应用目录、只部署x64并验证签名/版本；不要将PCANBasic.lib当运行时文件。驱动检测：能否安全加载SDK、读取API信息、枚举channel及driver相关查询，按已核实status区分“无驱动/无硬件/占用/版本错误”；不能把无设备等同没驱动。读取PEAK数字签名/设备枚举可作补充，registry某键存在不能证明驱动可用。检测接口与许可当前 [UNKNOWN]。

[INFERENCE] 缺驱动仍能打开历史日志和运行分析；连接页明确PEAK驱动需求与官方安装入口，不自行下载/静默安装系统驱动。是否捆绑驱动必须核对PEAK再分发许可、安装参数和升级兼容，待用户决定；当前默认由用户安装官方驱动。

[INFERENCE] Inno Setup采用固定AppId、x64模式、稳定产品版本/Publisher；应用装Program Files，配置与日志置用户可写独立目录，不放安装目录。升级先检测运行中程序/采集任务，提示关闭并完成Writer屏障；不覆盖用户选定日志、DBC、marker、health、templates。卸载默认保留采集数据，不写通配删除用户目录规则；旧schema迁移先备份（未来实现，不能对当前用户文件操作）。安装器数字签名、VC runtime选择和许可证清单待定。

[INFERENCE] 每个安装器和zip在CI用PowerShell `Get-FileHash -Algorithm SHA256`生成校验值；build-info嵌入完整GITHUB_SHA、构建UTC、Qt/MSVC/CMake/SDK版本、feature flags和raw schema。当前源码无可核验commit时先记录本次快照清单hash，不能伪造SHA。安装后“关于”和每次session manifest均可显示构建标识；构建不能仅用VERSION=242区分。

## 11. 自动化测试矩阵：共48条（设计与实际结果严格分离）

### 11.1 环境、共同验收与证据

[INFERENCE] S=未来Windows x64软件测试环境：固定Qt/MSVC、fake PcanApi、受控单调时钟、可注入失败的文件sink，所有输出临时目录。H=S+IPEH候选实物+官方驱动/SDK+第二CAN发送器/分析仪、正确终端/隔离电源。W=干净Windows VM用于安装。下表每条均列出环境和步骤；“硬件是”必须实物，S先做fake对应测试不算硬件通过。全部核心测试均可台架完成，**不需要车辆**。

[INFERENCE] 统一计数：generator_sent是独立发送端已实际确认总线发出的序号；raw_read、raw_accepted、raw_written、raw_recovered、gui_dropped、app_dropped分别统计。API状态帧与CAN数据分开计数；硬件未知丢失不硬算为0。重传/RTR/相同timestamp不能简单靠payload相等去重。计数守恒在明确区间和record kind上计算；队列残留与显式drop必须解释差额。

[INFERENCE] 正常负载验收候选：raw无缺号/重复、所有flags/ID/数据/方向一致；session time正确、seq连续（允许硬件同时间）；raw队列无drop；GUI可报告显示drop而raw仍完整；stop最终accepted=written=recovered（对已完整接受的CAN记录），hash/CRC一致。故障注入若有不可避免loss必须fault/gap清晰可追溯，禁止“完全成功”状态；性能阈值应在固定台架测出后设基线，非本轮实测承诺。

### 11.2 A 连接

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|A01无设备|S及W无PCAN|启动→枚举→请求连接→取消|无设备可解释；历史日志可开；无崩溃|假Connected、无限等待、误称缺驱动|否/否|待开发后执行|
|A02单设备|H|选稳定身份→被动连接→收seq→停止|正确通道和配置，资源归还|发ACK/Tx、错设备、停止不完成|是/否|[HARDWARE TEST REQUIRED] 未执行|
|A03多设备|H+2个PCAN|两通道不同序号流→交换USB口→重启枚举|设备身份不串、各channel/seq独立|按handle误绑、重排后raw bus错位|是/否|同上|
|A04 PCAN-View共存/冲突|H+PCAN-View|相同比特率和模式双开；再以冲突配置双开|返回真实共享或冲突结果，绝不抢占/reset他人|错误解释、强制重置、模式变主动|是/否|同上|
|A05拔出|H|流量中拔PCAN，保持GUI忙|及时fault/gap，无无限重试/崩溃|仍显示可靠采集、重复关handle|是/否|同上|
|A06重新插入|H|A05后插同一设备再插另一设备|仅正确身份恢复、新epoch、listen重新核验|选错设备、旧timestamp续接、重复初始化|是/否|同上|
|A07异常退出|H|随机时刻taskkill进程→重启|残卷可检测恢复，设备可重新获得|资源永久占用、覆盖旧卷、把unclean当clean|是/否|同上|
|A08重复start/stop|S；H复核|并发投100次start/stop并延迟初始化结果|每epoch一次init/一次close，迟到回调丢弃|双初始化、UAF、deadlock|软件否；复核是/否|未执行|
|A09静默总线|H|收到1条→发送器安静60s→恢复发送|仍被动连接，idle事件，无静默重连|安静5s就断开、漏掉恢复首帧|是/否|[HARDWARE TEST REQUIRED] 未执行|

### 11.3 B 接收

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|B01 125kbps|H|两端125k，seq流，低/中/高负载各10min|数据/seq/flags正确，实际负载有独立测量|缺号未告警、错误bitrate却成功|是/否|未执行|
|B02 250kbps|H|两端250k，重复B01|同B01|同B01|是/否|未执行|
|B03 500kbps|H|两端500k，重复B01|同B01|同B01|是/否|未执行|
|B04 1Mbps|H|两端1M，重复B01，含短帧高FPS|same；到达率不超过实测可发送上限|以估算Mbps当真实负载、无解释loss|是/否|未执行|
|B05 Standard|S→H|ID0/1/0x7ff、DLC0..8，seq可放时加seq|11bit标志/数据/DLC全保留|ID自动错扩展、零长帧丢失|是（台架阶段）/否|未执行|
|B06 Extended|S→H|同数值11bit与29bit并存，含0x1fffffff|ID和ext flag独立可回读|同ID混淆、超界接受|是/否|未执行|
|B07 RTR|S→H|RTR ID/请求DLC0..8穿插data|raw保留type和DLC，不把填充bytes当真实数据|native导出无损误报、RTR变data|是/否|未执行|
|B08高负载/突发|H|逐步加负载与短帧突发，记录发送器实际seq/总线状态|能力范围内无raw丢失；超限有层级告警|队列堵死、静默loss、UI错误宣称完整|是/否|未执行|
|B09 GUI冻结|S→H|持续发送，GUI线程阻塞10s/60s，打开图/脚本/sniffer|writer/raw仍前进，GUI drop准确，恢复不乱序|raw吞吐依赖GUI或事件队列无界膨胀|是（验证设备链）/否|未执行|
|B10 Error/Status|S；H故障台架|fake组合status；台架可控警告/passive/bus-off|保存原始status且普通帧不伪造|状态吃掉、告警数冒充lost count|是（真状态）/否|未执行|
|B11事件边界|S；H|单个事件带大批；drain中添帧；empty边界添帧；持续满负载|续排空/stop公平且无lost wakeup|队列非空却永不再读，忙循环饿死stop|是（驱动语义）/否|未执行|

### 11.4 C 长时间与分卷

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|C01 10分钟|H|500k中高负载，Marker每分钟，结束完整核对|守恒、标记可关联、内存/queue平稳|缺seq、时间倒退无epoch、写错不报|是/否|未执行|
|C02 1小时|H|固定负载+GUI分析，定时分卷与flush|跨卷seq/time连续，writer吞吐足够|分卷漏首尾帧、内存持续增长|是/否|未执行|
|C03 4小时|H|含静默、突发和重复Marker，记录性能曲线|所有gap解释，clock mapping可追溯|把read延迟当硬件间隔、未声明漂移|是/否|未执行|
|C04 8小时|H|负载变化、目录切卷，限制磁盘预算|无资源/句柄泄漏，清晰剩余空间预警|资源增长、文件错卷、记录未持久化却成功|是/否|未执行|
|C05 24小时|H|完整overnight，分卷+Marker+干净停止，重建全量CSV|每卷hash、计数/seq、Health可合并，durability窗口明确|unclean不检测、跨卷time归零、raw不守恒|是/否|未执行|
|C06快进回绕|S|时间推进跨71.6min、49.7d候选wrap、device重置、UTC跳变|扩位正确、新epoch识别、session稳定|32bit溢出、时钟硬拼接、修改既有timestamp|否/否|算术模型部分完成；集成未执行|

### 11.5 D 故障注入

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|D01驱动队列满|S fake；H|fake QOVERRUN；实物刻意停读并继续发送再drain|原始错误可追溯，hardware loss未知明确|把通知次数当丢帧数；混成软件overflow|是（证实驱动行为）/否|未执行|
|D02软件队列满|S→H|raw/GUI/marker/logger队列各缩至小容量，逐层阻塞消费者|各层独立drop/HWM，raw与GUI不串；Marker拒绝有反馈|静默覆盖、双计数、满后队列伪空|软件否；复核是/否|旧队列逻辑模型已复现；新系统未执行|
|D03写入失败|S；W|sink注入partial/0/-1/flush失败；临时卷/ACL阻写|有限重试、fault latch、last complete offset真实|只看open成功、无限忙重试|否/否|未执行|
|D04磁盘满|W临时限额卷|快写至预算不足，持续收fake流|提前预警，实际满时故障和gap明确|继续LOGGING绿色、计数虚增|否/否|未执行|
|D05日志盘拔出|H+可移除日志盘|写中拔盘，再插回；同时尝试Health记录|不崩溃，故障缓存/未持久化窗口说明|声称同盘Health必然持久、覆盖旧卷|是/否|未执行|
|D06 USB拔出|H|初始化/事件注册/drain/stop各阶段拔出|没有UAF/CloseHandle竞态，新的epoch恢复|死锁、close两次、继续写假帧|是/否|未执行|
|D07休眠/唤醒|H Windows|流中睡眠、休眠、唤醒/快速启动配置分别测|power gap明确，重新验证listen/身份/clock|旧event用后释放、把睡眠间隔悄悄抹掉|是/否|未执行|
|D08强制终止|S；W/H|遍历record/flush/manifest切换时刻kill，恢复副本|前缀恢复、孤卷处理、原文件不改|尾坏一条导致全文件不可恢复、误clean|软件否；复核是/否|CRC前缀模型完成；系统未执行|
|D09 DLL/驱动不匹配|W|移走DLL、放x86/缺导出/旧版本、无驱动/无设备|分类错误、分析功能仍可用、不加载任意CWD DLL|应用起不来、崩溃、误诊占用|否（设备复核另需）/否|未执行|
|D10故障风暴|S|重复组合API错误每秒万次，Writer/Health一并慢|聚合有界、计数准确、stop可处理|无限日志/event队列、Health反向阻塞reader|否/否|未执行|

### 11.6 E Marker

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|E01 GUI Marker|S→H|流中/静默/filtered为空/清屏时按Marker并输入文本|新设计按事件时间；journal确认后持久化状态明确，兼容notes可读|总用旧frame冒充按下时刻、过滤空就丢marker|硬件关联复核是/否|未执行|
|E02快捷键/Next/Undo|S|preset/next重复按、长按、modal和子窗口焦点、Undo后重启|去重复策略明确，稳定ID与撤销事件，preset次序正确|重启复活已撤销marker、快捷键冲突|否/否|未执行|
|E03外部按钮|H+HID|插拔、去抖、双击/长按、GUI冻结，记录输入host时间|同SessionClock，source identity，延迟可量测|焦点丢输入、重复触发、按读取CAN时间伪造|是/否|未执行|
|E04异常退出|S；H|Marker提交前/确认后kill并恢复|durable确认过的Marker保留；pending窗口说明|提示保存后丢失、undo无记录|软件否；复核是/否|未执行|
|E05时间关联|H+共同触发参考|同一脉冲产生CAN参考和按钮事件，多次对照raw/host/mapping|误差分布与分辨率声明，nearest seq可验证|承诺1µs但实际受42µs/USB/GUI延迟限制|是/否|未执行|
|E06本地语音接口|S合成带时间音频|提供关键词起止、延迟识别结果、误识别撤销|按音频约定时间落journal，不采用识别完成时刻|阻塞reader、时间随CPU负载漂移|否（声学实测另需）/否|仅接口研究，未实现|

### 11.7 F 构建、兼容与安装

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|F01 x64 Release/Debug|未来Windows CI|锁版本构建两配置、编译测试、CTest|无缺模块/链接/ABI问题，构建清单记录commit|只编译主exe即宣称测试通过|否/否|未执行|
|F02干净机器部署|W无Qt/开发PATH|安装→历史日志→图形/Help/JS/网络可选项→无设备连接|依赖全，缺驱动可降级|缺Help/Sql/plugin/VC runtime、隐依赖开发机PATH|否/否|未执行|
|F03升级与卸载|W|旧版生成用户日志/DBC/notes→升级→卸载|用户文件hash不变，配置迁移可回溯|覆盖/删除用户数据、运行中升级破坏卷|否/否|未执行|
|F04兼容回读|S/W|classic/FD/RTR/error/notes导出→原工具回读→raw重建比较|明确兼容有损边界；raw可无损|把旧nativeCSV当RTR/error无损|否/否|未执行|
|F05 Hash/构建身份|W|校验安装器SHA、运行About和Session manifest|完整commit/工具版本/hash相符|仅242版本无法辨别构建、sha与文件不符|否/否|未执行|

### 11.8 G 连接排序生命周期补充用例

|ID/目的|环境|操作步骤|预期结果|失败判定|实物/车辆|执行状态|
|---|---|---|---|---|---|---|
|G01连接排序生命周期|S（fake连接对象计析构次数）|建立2/3个连接→上移/下移→连续收帧→关闭|排序不析构任何活动对象，最终各析构一次，raw稳定身份不变|排序时delete、列表悬空、双析构或timer崩溃|否/否|仅Python符号所有权模型已有结果；Qt集成、并发及PCAN硬件均未执行|

[FACT] 测试矩阵唯一统计口径为 **48条**：A=9、B=11、C=6、D=10、E=6、F=5、G=1，合计48；G01已纳入本章，不在FMEA中再次计数。参数化运行次数、9项Python语义模型和1项所有权模型均不计入这48条集成/验收用例。测试设计数量不等于通过数量。

### 11.9 现有测试审计与本轮真正执行情况

[FACT] `test/tst_lfqueue.cpp:10-85` 测setSize与SPSC交换（queue size=2、1000条、reader/writer sleep）；没有满队列误queue、并发flush/resize、计数或long capture验证。它用QtConcurrent (:3,:71)，主CMake测试链接 :278-284没列Concurrent。

[FACT] 老测试已经有源码不匹配：`test/main.cpp:20` 使用CANCon::SOCKETCAN（当前枚举不存在）；`test/tst_cancon.cpp:21,77`仍用CANFlt/CANFrame，当前生产为CANFltObserver/CommFrame；:46 spy监听status(CANCon::status)，真实信号status(CANConStatus)。`CMakeLists.txt:258-289` test target仅部分后端实现，漏test/tst_blf.cpp及factory其他后端/manager依赖。至少存在确定编译/链接阻碍，不能把BUILD_TESTS=ON当现成可靠测试能力。

[FACT] `unit_tests/CMakeLists.txt:228-239` 有独立CTest入口，包含ISO-TP/UDS/OBD/日志文件/GitHub/LogNotes/UI测试；主CMake没有add_subdirectory(unit_tests)。`unit_tests/test_log_notes.cpp:104-112` compareFrames只比较id/data/microSeconds，不比较seconds/type/direction/错误位，所以不能覆盖本报告端到端时基和RTR缺陷。现有测试未在本轮执行。

[FACT] 尝试的实际C++测试：`/tmp/BlueV8_LFQueue_zg838yte/test.cpp` 直接include原utils/lfqueue.h，Qt原子依赖以std::atomic stub代替，拟用ASan/UBSan验证；编译阶段因缺Xcode developer tools失败，见`/tmp/BlueV8_Queue_Test_Result.txt`。没有安装工具，也没有运行C++/Qt测试，不应标记PASS。

[FACT] 上一轮已实际运行Python 3.10语义模型（`/tmp/BlueV8_Semantic_Tests.py`，结果`/tmp/BlueV8_Semantic_Test_Results.json`）：9项全部完成；本次质量复核只检查现存脚本与结果，没有将复核算成重新执行。验证的是源码逻辑的转写/候选设计算术，不是生产源码运行、Qt原子内存模型、Windows DLL或PCAN硬件验证。

|模型|实际结果|能够支持的结论|验证层级限制|
|---|---|---|---|
|4000槽/FIFO|3999条可用，顺序正确|[FACT] 空槽环形公式与边界算术|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|随机队列操作|200000操作，accepted78061/drop43870/剩16，seed20261105|[FACT] 单线程模型wrap/满判定；不支持并发无锁认证|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|满后仍queue|复现“满→表观空”|[FACT] 模型复现sendFrame误用后果，源码路径另有行号证据|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|flush交错|写slot1=99后flush再queue，读到旧slot0=17|[FACT] 确定交错模型说明flush不是安全并发清空|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|seconds丢失|123456789µs变456789|[FACT] 只读取microSeconds的算术损失|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|候选PCAN转换|millis wrap前后差1µs|[FACT] 假设字段下64bit公式算术；SDK类型仍UNKNOWN|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|CSV分支|0/1/42/999均进入替换分支；5token进入却V2读第6项|[FACT] 边界条件转写，不是Qt异常/断言实测|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|event单次大批|假设32768合成条目，1024预算，32次续排空|[FACT] 显式continuation模型可排完；不是官方driver容量或Event语义证据|仅Python语义模型；非实际Qt并发/PCAN硬件测试|
|候选journal截断|100条record，2663个截断offset逐一恢复前缀|[FACT] 长度+CRC模型可保全完整前缀；未验证真实文件系统/崩溃durability|仅Python语义模型；非实际Qt并发/PCAN硬件测试|

[INFERENCE] PCAN fake测试应脚本化API调用顺序、每次输出有效性、组合错误、延迟/卡住、重连generation、事件新帧竞态和驱动版本能力；提供call trace断言单owner、init/close配对和no transmit。磁盘sink fake独立于PCAN fake，确保能组合故障，不允许伪驱动把全部错误简化成disconnect。用确定seed和golden raw文件，使压力测试可重复。当前未开发此wrapper/fake。

## 12. 第二轮独立视角交叉审查

[FACT] 本轮由同一审计者重新读取关键函数及调用者，独立于第一轮结论逐条挑战；没有派遣外部审查者，也没有将重复阅读说成另一个工程师签核。补读范围包括全部Manager信号订阅者、构造/析构/暂停/重连调用者、ScriptContainer注销、Sniffer生命周期、不同设备时间生成及原生CSV读写边界。

### 12.1 新发现、修正与细化

1. [FACT] 连接配置窗口不是纯只读探测。`MainWindow::showConnectionSettingsWindow`, `mainwindow.cpp:3054-3067` 对所有SERIALBUS queued probe；`SerialBusConnection::probeConnectionState :402`调用autoReconnect，:411-413在Connected状态也disconnect/connect。[INFERENCE] 采集中仅打开设置可能制造缺口。新PCAN后端状态展示不可依靠重连探测；现有分析/连接功能保持同时需明确此已存风险。
2. [FACT] ErrorFrame接收会触发内存有效性缺陷：`connections/serialbusconnection.cpp:265` 给ID加0x20000000；`can_structs.h:273-282` 对此置isValidFrameId=false；后续setFrameType/setError并不恢复该位（:132-155,:370-375），所以该路径构成的CommFrame::isValid为false（:386-387）。Manager :212-216没有isValid筛选仍派发。[INFERENCE] 后续消费者可能显示、丢弃或降格保存，不能声称错误帧无损。
3. [FACT] `connections/serialbusconnection.cpp:288-290` 调用`errs.fromInt(...)`但不接收返回值。[INFERENCE] 若目标Qt的fromInt为静态工厂（需选定Qt头文件核验 [UNKNOWN]），则errs仍默认空，错误位全部丢失。这是待Qt实编译确认的问题，与前一条已由本地结构证明的invalid位问题分开。
4. [FACT] 基类`sendFrame`在`connections/canconnection.h:183`是**非virtual**，且Manager经CANConnection*调用。[INFERENCE] 仅在新PCAN子类隐藏同名sendFrame不能拦截base先入队行为。第6章“覆盖发送接口”必须落实为**在Manager/基类入队前新增capability检查或基类可扩展接口**，并让PCAN piSendFrame再拒绝作为第二层保护；只override piSendFrame不够。此为推荐方案的明确修正。
5. [FACT] Manager::refreshCanList :129-135持mutex时emit busless frames；sendFrame无连接路径 :243-247也锁同一个mutex。[INFERENCE] 若任一直接槽在此emit期间重入sendFrame即自死锁。不得锁内emit到任意可扩展分析/脚本回调。当前某些订阅是否实际走重入需运行验证，不声称已发生死锁。
6. [FACT] 额外订阅者：`bus_protocols/handler_factory.cpp:12-18` → ISOTP_HANDLER::rapidFrames；`scriptingwindow.cpp:60,80-93`信号槽目前空实现，不应笼统归因该槽执行重脚本；`re/sniffer/snifferwindow.cpp:135`接收者是&mModel。原数据流图应扩展为Model、MainWindow、ISO-TP、Sniffer和脚本入口。分析消费者慢仍能阻塞Manager emit。
7. [FACT] Sniffer showEvent :135每次connect到&mModel，closeEvent :150却disconnect到this。[INFERENCE] 隐藏/重新打开可能累积重复订阅并让关闭的sniffer继续更新。需测试反复开关10次和批次数/CPU增长，避免将其性能影响误归PCAN reader。
8. [FACT] `scriptcontainer.cpp:23-51`析构已有clearFilters + removePostedEvents再delete helpers；不能说当前完全没有观察者注销保护。`connections/canconnection.cpp:316,337,350,372`有同mutex保护目标列表。对新观察者仍应采用相同注销协议或QPointer，单mutex不能自动保护任意raw pointer生命周期。作为既有缓解事实计入，不把所有路径直接判UAF。
9. [FACT] `CANConManager::getTimeBasis :153-160`无同步读取可变basis/timer；reset :48-49会修改，worker SerialBus :223,:310会读。[INFERENCE] 同一QElapsedTimer的restart与读取、普通uint64 basis跨线程缺乏明确一致性协议，不能仅因x64单次读通常原子就证明无data race。SessionClock起点不可变，重校准用版本化快照解决。
10. [FACT] `ConnectionWindow::setSuspendAll`及各backend piSuspend会让真实接收流丢弃；新架构必须分开“暂停显示”和“停止采集”。不能把原GUI Pause直接绑定raw pause并仍声称持续录制。
11. [FACT] 现有全局bus是连接顺序而非硬件身份（Manager :204-216；ConnectionWindow有moveConnUp/Down）。[INFERENCE] 在录制中重排，两个seq相同但device不同的frame可能落同一个旧bus含义；raw manifest必须固定stable channel key或记录mapping epoch，不用显示bus作为唯一主键。
12. [FACT] 不同后端时间不一致：GVRET `connections/gvretserial.cpp:1193-1207`用32bit localDelta和int32 timeBasis（header:102-103）；LAWICEL :499用(0,epoch_us)，有硬件时间时 :535-540又用自己的epoch锚点；SocketCANd :306用double秒转换；PicoFlexRay :249-253则用Manager elapsed或拆分epoch。不同设备不是天然统一session域。新PCAN先定义自身可证明的域，旧设备联录须另做适配/误差声明。
13. [FACT] nativeCSVRow用frame.payload().constData()得到pointer，payload()值返回QByteArray；[INFERENCE] 不能单因临时QByteArray销毁就判dangling——CommFrame仍拥有共享payload存储，当前函数内无修改原payload。第一轮没有据此下漏洞结论，第二轮排除此常见误报，未来异步传递仍需明确owner。
14. [FACT] LFQueue::get/queue的acquire/release只在SPSC、合法get后commit、无并发flush/resize时可解释；不得直接宣称全类wait-free。原子变量默认值依赖Qt构造，setSize不重置索引并不自动等于“所有新队列索引未初始化”；后者本轮未证实，不作为事实。
15. [FACT] 本轮文件与原始本地目录一致，但fork文档与功能明显存在，当前Git状态不可知；不能依据两目录相同推断无本地独有功能、也不能以工作流注释短hash充当HEAD。此基线限制在报告首尾保留。

### 12.2 TPCANMsg到CommFrame的可审查映射约定

[UNKNOWN] 本节所有PCAN字段名、消息类型/标志、状态码含义和能力均未取得5.1.0官方定义；仅CommFrame侧接口有本地源码证据。

[INFERENCE] 以下是候选设计，字段名/位常量必须通过5.1.0 PCANBasic.h核验后再编码；本轮没有写后端。

|raw来源|CommFrame视图映射|完整性边界|
|---|---|---|
|ID|验证standard<=0x7ff/extended<=0x1fffffff后setFrameId|拒绝非法ID时仍把raw证据记入diagnostic|
|MSGTYPE的扩展位|setExtendedFrameFormat|不能只按ID数值推断，extended ID也可以小于0x800|
|MSGTYPE的RTR位|setFrameType(RemoteRequestFrame)|请求DLC保存在raw_len；view若按payload.size表示DLC可填LEN个占位，但raw明确这些不是收到的数据bytes|
|LEN与DATA|classic数据LEN0..8对应payload|原始LEN、MSGTYPE保留；不截断越界输入后默默当合法|
|FD/BRS/ESI|仅有官方证实能力才用对应FD API/类型，映射现有setFlexibleDataRateFormat/setBitrateSwitch/setErrorStateIndicator|[UNKNOWN] TPCANMsg/FD类型区分与候选USB的FD能力均待SDK/型号资料核验；不凭名称确认|
|方向|原生被动接收应Rx；任何API echo/status类型单独解析|不能用Qt plugin的localEcho作为原生判断；禁止生成假Tx|
|TPCANTimestamp|raw字段不变、转换device_us、映射session_us；视图TimeStamp(0,session_us)|保留epoch/mapping/uncertainty，不能仅保留转换后的值|
|TPCANStatus返回码|Health/raw API event，必要时有明确定义的CommFrame Error视图|PCAN位与CommFrame::FrameErrors并非已证实同值，禁止直接bitcast|
|status/error消息|record kind=Status/Error，按官方payload语义另解析|不是普通data ID=0；不要依赖nativeCSV保存所有错误细节|

[INFERENCE] 新帧应从全新/完整reset的CommFrame构建后整对象赋值到GUI queue，避免复用slot残留的FD/error/localEcho/FlexRay信息；先frameType再payload/flags，明确每个位。RawRecord使用独立固定schema，不直接memcpy带Qt容器/bitfield的CommFrame到磁盘。

### 12.3 第二轮补充验收点

[INFERENCE] 除第11章48条，应扩展参数化回归：录制时打开连接设置不得触发原生后端重连；反复显示sniffer无重复订阅；clear/normalize/view pause不改变raw time/seq；系统UTC跳回与1秒边界；5-token/空Dir/短header/坏UTF-8/超大LEN/负时间CSV fuzz；所有API失败前后stop仍可有限时间完成。以上均未执行集成验证。

## 13. 第三轮技术风险审查与FMEA

### 13.1 连接排序的所有权缺陷：证据分级与待实测边界（优先级P0）

[FACT] 以下是本地源码可直接证实的调用与语句，不依赖Qt运行实验：

|源码位置|函数|直接证实的逻辑|
|---|---|---|
|`connections/connectionwindow.cpp:825-835`|ConnectionWindow::moveConnUp|读取selConn/prevConn后，在:832-833连续两次connModel->replace；没有使用无删除的swap。|
|`connections/connectionwindow.cpp:838-849`|ConnectionWindow::moveConnDown|读取selConn/nextConn后，在:845-846连续两次replace，调用形状相同。|
|`connections/canconnectionmodel.cpp:146-152`|CANConnectionModel::replace|:151直接调用manager->replace，前后包beginResetModel/endResetModel。|
|`connections/canconmanager.cpp:87-95`|CANConManager::replace|:89保存旧指针，:90替换列表元素，:95显式delete original；original=NULL只修改该局部变量。|
|`connections/canconmanager.h:81`|CANConManager成员声明|mConns是QList<CANConnection*>原始指针列表，不是自动清空的弱引用容器。|
|`connections/canconnection.h:14-50`|CANConnection声明|继承QObject，并声明virtual析构函数；通过基类指针delete会进入派生析构链。|
|`connections/canconnection.cpp:69-77`|CANConnection::~CANConnection|线程quit/wait/delete；:74的wait没有超时参数。|
|`connections/serialbusconnection.cpp:22-25`|SerialBusConnection::~SerialBusConnection|析构先调用stop；实际是否阻塞须运行验证。|

[INFERENCE] **条件化指针推导**：假定P、S为两个不同且尚有效的连接，调用期间没有重入改变mConns，且两次replace及相关析构均能正常返回，则上移路径从[P,S]变为[S,S]并执行delete P，再变为[S,P]并执行delete S；最终两个列表值指向生命周期已经结束的对象。下移路径同构。该推导基于显式delete与别名，没有把“实际点击后一定先走完两次替换”当成已观测事实。第一处析构可能卡住，或model reset/其他回调可能更早触发异常，因此不能承诺固定崩溃时点。

[INFERENCE] **Qt QObject所有权与线程行为**：QObject的信号断开、parent/child销毁或线程亲和规则，不能自动视为会修复项目自建mConns中的所有raw pointer别名；该列表没有因局部original=NULL而变成nullptr。这里不是已证明的“Qt自动parent销毁引发双删”，根因是应用用销毁型replace实现移动。跨线程直接delete、pending事件、析构stop/wait及begin/endResetModel的重入表现会影响具体运行后果；本轮没有目标Qt文档和运行证据，具体警告、死锁、崩溃位置仍为[UNKNOWN]。

[FACT] `/tmp/BlueV8_Reorder_Ownership_Model.json`只保存Python符号列表/删除集合的上述演算；未创建或销毁任何真实QObject，**不是实际Qt并发测试、C++ UAF复现、PCAN API测试或硬件测试**。

[UNKNOWN] [HARDWARE TEST REQUIRED] 真实设备连续接收时点击排序的结果、不同后端stop/析构耗时、Windows下准确故障栈与硬件记录缺口，均未验证。无硬件的QObject fake/析构计数/ASan/Qt线程测试也尚未执行；硬件标签只适用于前述带设备场景，不表示纯所有权回归必须有实物。G01无硬件用例见第11.8节。

[INFERENCE] 建议Phase2经批准后把无删除的move/swap与销毁旧对象的replace分开，增加G01与线程生命周期验证；P0是工程优先级评估，不是“已完成Qt运行复现”的标志。本轮没有实施修复。

### 13.2 至少10个失败场景：以下23项为推荐方案必须防范的风险

[INFERENCE] S=严重程度（高/中）；O=发生率未知，未给虚构概率/RPN。表中“已存在”指本地源码事实有上文证据；新设计风险仍为工程推断。所有控制措施都需第11章对应测试验证。

|风险ID/描述|触发条件|后果与严重度S|探测证据|建议措施/验收对应|
|---|---|---|---|---|
|R01连接排序误delete（已存在）|至少两个不同有效连接点击上下移，进入当前销毁型replace路径；具体析构返回/重入边界见13.1|UAF/采集中崩溃，高|析构计数、列表owner、timer测试|独立move/swap，不调用销毁replace；G01|
|R02接收event丢唤醒|注册前已有数据、empty判断边界到帧，或一次事件后有残留却不续排空|driver残留→overflow，高|fake仅一次event+大队列，watchdog异常|官方event语义+初次drain+显式continuation；B11|
|R03read持续非空饿死控制|持续到达率让drain循环长期看不到empty，且没有批次或时间预算|stop/Health/重连不可响应，高|callback耗时/stop延迟|有界批次/时间预算与公平调度；B08/B11|
|R04notifier仍回调时CloseHandle|停止/拔出/重连时先关HANDLE，notifier或排队回调仍可引用旧generation|UAF/无效HANDLE，高|generation/资源状态trace|同worker销毁顺序、注销后关闭、旧回调token失效；D06|
|R05阻塞PCAN API卡住|设备或DLL调用长时间不返回，GUI执行BlockingQueuedConnection或等待其析构|GUI blocking invoke无限等待，高|API耗时/心跳/stack证据|不在GUI blocking调API；stop请求异步；不得谎报完成。若SDK调用无法取消，thread隔离仍不能保证进程有界关闭，需官方界限/实测，必要时研究辅助进程；A08/D06|
|R06多个reader同句柄|Connection与独立接收/健康线程同时对同一channel调用读取API|数据/状态分裂、不可追溯，高|API call thread ID与channel owner|唯一owner、watchdog也同线程；A08/B11|
|R07多channel/HID误用SPSC|多个设备或Marker/Health来源共享只允许单生产者的同一队列|覆盖/数据竞争，高|线程断言/TSan或定序fake|每channel SPSC，marker/health MPSC或每源队列；A03/D02|
|R08Raw writer慢/磁盘停顿|磁盘延迟或编码服务率长期低于输入，积压超过RawQueue容量|有限缓存耗尽，高|fill/HWM/accepted-written水位|容量预算、batch IO、明确drop范围和fault；D02/D03|
|R09GUI耗尽CPU/内存|高流量叠加分析、删头扩容或无界逐帧Qt事件使CPU/RSS持续增大|进程崩溃连带raw丢尾，高|CPU/RSS/Qt event队列趋势|raw不依赖GUI，显示有界、避免每帧queued、限制分析负载；极端进程故障仍在承诺边界；B09/C05|
|R10满队列误queue（已存在）|get()因满返回nullptr，但调用方仍无条件执行queue()|表观清空/大批漏帧，高|get失败trace/守恒|入队前capability检查，合法commit协议、drop统计；D02|
|R11磁盘写0/partial/flush失败|写盘返回短写/0/-1或flush失败，调用方仍推进成功水位|文件坏尾却假成功，高|expected/actual bytes、持久化水位|writeAll有限进展协议+error latch、恢复prefix；D03/D08|
|R12Raw与Health同盘故障|Raw、Health位于同一故障/被拔出的物理卷，且无其他持久化证据源|同时失去故障证据，高|内存fault latch/unclean manifest|独立Health文件+有界应急环，承认同盘共同失效，可选异盘；D05|
|R13分卷时新卷打不开/manifest先提交|切卷时新文件创建失败、强退，或manifest先于数据持久化提交|孤卷/漏卷/重复seq，高|首尾seq、卷状态、哈希|事务顺序、exclusive文件创建、孤卷扫描，不归零session；C02/D08|
|R14API时间扩位/重置错误|毫秒回绕、设备重新初始化/重连，且扩位或clock_epoch识别错误|49.7天wrap或重连后时间跳变，高|raw字段+epoch+candidate wrap测试|先64bit转换、新epoch、UTC与monotonic分离；C06|
|R15offset把USB延迟当CAN时间|以首次读取/GUI处理时刻直接当硬件到达时刻，或校准忽略积压延迟|Marker与raw错位，高|host/device双时刻与uncertainty|原始hardware保留、校准mapping版本，明确误差，不承诺1µs；E05|
|R16TimeStamp秒被consumer丢掉（已存在）|输入TimeStamp.seconds非零，而下游只写microSeconds()|每秒周期错位/CSV失真，高|秒边界roundtrip比较total_us|统一转换helper/视图(0,total_us)，扩大现有测试；F04/C06|
|R17清屏/normalize/暂停影响raw（已存在耦合）|采集中清屏/normalize/原Pause复用全局时基重置或活跃队列flush|时间回零、flush竞态、丢帧，高|同session清屏前后raw seq/time|immutable SessionClock，view控制与采集生命周期分离；B09/E01|
|R18Marker确认先于落盘/Undo原位覆盖|Marker先显示已保存再持久化，或Undo覆盖原记录时崩溃|崩溃丢标记或撤销复活，高|journal durable watermark/kill时序|稳定ID append add/undo，异步pending→saved可见；E02/E04|
|R19驱动overrun旗标被查询清掉|若后续官方证实查询会清状态，且应用在保存接收证据之前执行该查询（副作用仍UNKNOWN）|漏报硬件损失，高|官方status副作用+trace|核对GetStatus/Read语义，raw返回码保留；D01/B10|
|R20seq只在CAN_Read后生成|硬件/驱动在CAN_Read前丢帧，而应用仅检查读后自增seq是否连续|看似连续但硬件早已丢帧，高|独立发送器seq/官方overrun证据|应用seq只能证实read后的守恒，硬件lost count未知；A/B台架基准|
|R21监听设置失败后仍开始|listen-only设置失败/不可确认，或恢复后遗漏重新设置验证却进入Capturing|可能ACK/主动干预车辆，高|参数结果/readback/物理波形|fail-closed，首连接和恢复都重新验证；不写CAN_Write不等于listen-only；A02/A06|
|R22 DLL/驱动架构或搜索路径错|x64程序加载x86/缺导出/不匹配DLL，或从不受控搜索目录解析DLL|启动失败/错API/加载不可信DLL，高|版本/签名/绝对路径/导出表|锁定x64包、受控加载、缺SDK降级；D09/F02|
|R23安装升级触碰日志/关闭未drain|采集中升级/退出未等Writer屏障，或安装卸载规则覆盖用户数据目录|用户数据受损，高|升级前后文件hash/close屏障|数据与程序分目录、采集中拒绝升级、卸载默认保留数据；F03|

[INFERENCE] 第23项之前的控制也不能形成“绝不丢帧”承诺：硬件、USB、OS调度、磁盘和进程都可能失效。产品承诺应是：在已验证负载与资源范围内持续采集，应用层损失可检测计数，硬件异常有原始证据，持久化窗口与未知损失明确。

### 13.3 第三轮对设计和报告的收敛修正

- [FACT] 手工部署没有列Qt6Help.dll；[INFERENCE] 是否因此缺依赖要看实际PE导入表（链接某个Qt import library未必产生运行时导入）。使用未来`dumpbin /DEPENDENTS`/windeployqt及干净机器测试判断，不把“CMake列Help”单独当成必然启动失败证据。其他plugins传递依赖同理。
- [FACT] 当前translations只有.ts/.qph，无.qm；Windows打包copy *.qm但该job没见生成步骤。因此翻译产物缺失不是仅“目录可能忘mkdir”的问题；应明确调用锁版本lrelease，再验证产物。
- [INFERENCE] QWinEventNotifier方案成立的前置条件是5.1.0官方HANDLE语义与Qt目标版本验证；若无法安全取消/有限处理，降级为专用wait loop而非硬套Qt。若PCAN DLL可能永久阻塞，QThread无法单独保证进程可安全退出，应在原生实测后决定辅助进程隔离（增加IPC与恢复成本，当前不作为默认开发范围）。
- [INFERENCE] 多路Raw queue必须明确seq域：per-channel source_seq + writer archive_seq；不能让多个producer争用单一非原子seq或按到盘顺序假装物理CAN跨设备顺序。Marker相邻帧关联按session时间+channel/epoch，保留同时间并列。
- [INFERENCE] 在writer生成兼容CSV时采用总微秒而非直接调用当前nativeCSVRow；复用格式逻辑须测试RTR/error有损声明。已存在PCAN TRC exporter不等于解决实时可靠记录。

### 13.4 本地其他日志格式的补查

[FACT] `FrameFileIO::savePCANFile`, `framefileio.cpp:2095-2180`写TRC2.1、相对毫秒三位小数、1-based bus，并在:2148区分RTR；`loadPCANFile :1466-1493`识别1.1/1.3/2.0/2.1，:1522-1525等路径识别RTR。说明“所有格式都不支持RTR”的泛化不成立，**本报告的RTR丢失结论特指native CSV/continuous**。

[FACT] 同一savePCANFile :2099在判空之前frames->at(0)，:2139仍只用microSeconds，:2150-2151非RTR统一DT，不编码全部错误/FD信息；也未检查QTextStream最终状态，且:2134调用processEvents。 [INFERENCE] 该格式可作兼容导出研究，但不是独立存盘可靠性方案，也没有证据证明和PEAK所有TRC版本完全互通。商业采集软件的设计经验未联网研究，未借名声当工程证据；采用的journal/CRC/watermark/分卷原理均列为本项目设计建议而非厂商认证。

## 14. 预计修改/新增文件清单（仅规划，本轮全部未修改）

[INFERENCE] 以下清单供下一开发阶段拆分评审，不是当前授权开始开发；拟新增路径明确标注，不能当作现有类/文件证据。

|已有文件/拟新增文件|目的与范围|
|---|---|
|已有 connections/canconconst.h|追加PCAN原生类型/能力标识，保持现有枚举持久化值|
|已有 connections/canconfactory.cpp/.h|独立PCAN工厂分支与构建开关|
|已有 connections/canconnection.cpp/.h|发送capability入队前检查、队列合法提交/统计、生命周期接口；必须独立回归旧后端|
|已有 utils/lfqueue.h|若继续复用则修正resize/flush/非法commit契约与计数；RawQueue更适合单独实现，避免无必要替换全项目队列|
|已有 connections/canconmanager.cpp/.h|legacy数据流保留；禁止新raw依赖GUI；重排所有权、有限batch、锁内emit、时基隔离逐项评审|
|已有 connections/canconnectionmodel.cpp/.h|连接重排不销毁；显示新增类型/Health摘要|
|已有 connections/connectionwindow.cpp/.h、connections/newconnectiondialog.cpp/.h、ui/connectionwindow.ui、ui/newconnectiondialog.ui|PCAN枚举、只读状态、被动配置、错误原因和录制时配置约束；不套用SerialBus重连探测|
|已有 can_structs.h|优先新增独立raw envelope避免扩散；若修总时间辅助函数则全链回归，保留现有分析结构|
|已有 mainwindow.cpp/.h、ui/mainwindow.ui|BlueV8 Session生命周期/Marker入口/Health状态；legacy保存菜单保持可用|
|已有 framefileio.cpp/.h|修时间与畸形CSV边界、错误传播；复用纯格式化逻辑，不能让Writer直接调用UI file dialog/全局QFile|
|已有 canframemodel.cpp/.h|total_us使用一致、显示内存边界与view时间映射；不把raw持久化放进model|
|已有 lognotes.cpp/.h、markerpresets.cpp/.h|兼容导出/加载，稳定marker扩展由新journal处理，必要时原子sidecar替换|
|已有 re/sniffer/snifferwindow.cpp|修重复订阅/断开接收者；作为已有性能风险单独变更|
|已有 CMakeLists.txt、SavvyCAN.pro|新源文件、Windows条件编译、Qt最低版本/编译器flag、测试入口统一|
|已有 .github/workflows/fork-build.yml（或拟新增BlueV8专用workflow）|锁版本x64构建、测试、windeployqt、lrelease、安装器、hash与build-info；不用上游自动消息动作|
|已有 test/*、unit_tests/CMakeLists.txt|恢复陈旧测试接口、补链接与跨链时间/错误类型验证；优先保留可工作的独立测试|
|拟新增 connections/pcanbasicconnection.cpp/.h|唯一PCAN channel owner、事件drain与状态机|
|拟新增 connections/pcanapi.cpp/.h|SDK薄包装、受控动态加载、可替换测试接口|
|拟新增 capture/sessionclock.cpp/.h、capture/rawrecord.h、capture/rawqueue.h|时基/epoch/不可变raw schema/计数和有界传递|
|拟新增 capture/capturesession.cpp/.h、capture/capturewriter.cpp/.h|Session总生命周期、文件owner、分卷/恢复/stop屏障|
|拟新增 capture/healthlogger.cpp/.h、capture/markerjournal.cpp/.h|独立health与Marker append/recovery|
|拟新增 unit_tests/test_pcan_api.cpp、test_capture_writer.cpp、test_session_clock.cpp、test_capture_lifecycle.cpp|scripted fake/error/file sink/确定时间注入；文件名最终按构建组织确定|
|拟新增 packaging/BlueV8.iss、构建清单模板|x64安装升级、用户数据保留、版本与SHA交付|

[INFERENCE] 上述旧缺陷应按风险单独修复与验证，不在PCAN集成大补丁里混入所有分析功能重构。安全的最小里程碑优先解决P0对象所有权、队列commit和时间守恒，然后新增可替换的独立采集链。用户当前禁止源码开发，清单不代表已实施。

## 15. 开发阶段、工时和验收门

[INFERENCE] 估算为熟悉Qt/C++的一名工程师有效工作时，不含采购/等待资料和24h稳定性测试墙钟等待；不是承诺日期。基础功能（不含语音）合计约164–276小时，加25%集成余量约205–345小时，约26–44个8小时工作日。现有缺陷越早单独处理，后续验证越容易解释。

|阶段|工时|交付/进入下一阶段条件|
|---|---|---|
|D0可信基线与SDK取证|8–16h|完整commit可追溯、5.1.0头文件/许可/型号参数/事件语义核实；未解决不得部署实车|
|D1既有P0/P1缺陷与测试恢复|16–24h|连接排序不delete、队列合法commit、时间total_us与CSV边界测试；旧功能回归|
|D2PCAN wrapper+fake+事件接收|24–40h|x64受控DLL加载、无设备降级、唯一owner、init/stop/拔出fake；实物被动模式确认|
|D3SessionClock/RawRecord|16–24h|raw/session双时间、epoch/mapping、32/64bit边界与Marker时间定义测试|
|D4Writer/恢复/分卷|36–56h|raw不依赖GUI、partial/error/flush处理、任意截断恢复、正常stop守恒|
|D5Health/Marker集成|24–40h|分层overrun、health独立、Marker add/undo journal、兼容notes；HID基础接口按范围纳入|
|D6Windows CI/安装器|16–28h|锁版本、clean VM可启动/缺驱动可分析、升级保留日志、hash/commit可追溯|
|D7台架压力与故障验收|24–48h|48条矩阵执行记录、四速率、8/24h soak、已知缺陷关闭/限制公开；可复现证据包|

[INFERENCE] 外接专用HID若需自定义协议/驱动，再加8–16h；语音只做独立可行性试验预计16–40h，当前不建议和可靠采集MVP绑定。硬件自动化夹具、断电/USB切换控制或更严格durability认证另估。无车辆不阻碍核心台架验收；首次实车只在被动模式已由台架证明后安排。

## 16. 待用户决定的事项（默认方案已给出，不等待确认）

|事项|建议默认|决策影响|
|---|---|---|
|权威归档格式|raw追加容器+可重建nativeCSV+兼容notes|仅nativeCSV不能无损保留RTR/error/status/raw时间；若坚持CSV-only需新schema/importer|
|PCAN型号|暂不凭名称确认IPEH-002022能力；先官方表+实物|隔离、classic/FD、timestamp精度及多设备身份决定capability|
|被动模式|BlueV8原生后端只读且fail-closed|所有主动分析/桥接/诊断发送必须被该后端拒绝，旧分析离线功能保留|
|恢复策略|仅真实API/设备状态重连，静默不重连|避免车辆休眠引发采集中断；错误恢复边界需硬件验证|
|磁盘故障策略|有界缓存+立即fault+明确gap；不承诺无限持续|可配置短时恢复或受控停止；不能静默继续“完整采集”|
|持久化窗口|先以约1s为候选并台架测吞吐|更频繁FlushFileBuffers影响性能/介质；零断电丢尾不可无证据承诺|
|分卷大小/时间|先参数化，按磁盘/后处理工具规模实测确定|不能把单文件大到旧loader无法处理；session不重置|
|Health第二物理盘|默认同目录独立文件+内存应急环，明确共同失效|若需拔盘仍留持久证据，应指定另一卷/系统事件日志方案|
|驱动分发|官方驱动独立安装，应用缺驱动可开历史日志|捆绑需PEAK许可和系统级升级方案，当前UNKNOWN|
|Qt/安装签名|锁定已通过clean VM验证的Qt patch；签名预算另定|可复现构建、SmartScreen体验和升级发布流程|
|Marker时间语义|按输入服务事件时间，同时存最近CAN seq与误差|兼容原“最新frame”另作显示信息，不混淆物理事件精度|
|HID/语音范围|HID在MVP后小步加入；语音保留接口|先保证采集/写盘稳定，不让语音处理挤占接收资源|

## 17. 任务覆盖、未决证据与交付判断

|原任务|本轮完成情况|剩余边界|
|---|---|---|
|1项目/Git基线|[FACT] 路径/416文件哈希、与原始目录比较、VERSION242、fork说明已核实|[UNKNOWN] 无.git且最新指令禁止Git，未验证HEAD/remote/上游关系|
|2Connection架构|[FACT] 重点文件逐个读取，主链/线程/容量/静默断开/关闭/重入与排序缺陷已定位|Qt运行时与设备路径未集成执行|
|3Frame/时间|[FACT] 实际结构、单位、方向、RTR/Error/FD、秒字段损失已核实；双时间/分卷方案已设计|[UNKNOWN] PEAK timestamp typedef与42µs官方证据|
|4PCAN原生接入|[INFERENCE] 类边界/wrapper/DLL/枚举/被动/事件/恢复设计完成|[UNKNOWN] 未有5.1.0 SDK、未逐项核对官方定义；不是实现规格已验收|
|5Overrun/Health|[FACT] 应用队列缺监控事实；[INFERENCE] 十层监控与unknown/lost-count区分完成|[UNKNOWN] driver32768容量/状态清除语义/可用硬件指标|
|6Logging|[FACT] 完整主链、GUI写入/错误/flush/关闭/格式缺陷已核实；A/B/C与推荐协议完成|磁盘/Windows/崩溃真实实验未执行|
|7Marker|[FACT] MarkerPresets/LogNotes/Sidecar/时间/保存/Undo/Shortcut核实；新接口方案完成|HID/语音不开发、真实输入延迟待测|
|8Windows|[FACT] 两workflow/CMake/qmake/资源和测试依赖已审计；安装方案完成|[UNKNOWN] 未执行CI/MSVC/Qt构建；runner当前可用性未联网确认|
|9自动化测试|[INFERENCE] 48条逐项矩阵+参数化/fake方案；[FACT] 9项语义模型+1项所有权模型已执行|不是48项已通过；全部硬件/集成待开发后执行|
|10独立复审|[FACT] 第二轮调用者复核、第三轮所有权/FMEA完成，发现并修正推荐方案遗漏|同一审计者三轮视角，非第三方签核|

[UNKNOWN] 阻止“完整官方/硬件验证完成”的证据缺口：真实上游完整commit；PCAN-Basic 5.1.0许可/ABI/事件与listen-only设置顺序；IPEH型号/42µs；driver queue容量与overflow语义；Qt目标版本最低API；干净Windows构建和真实USB/休眠/24h测试。本报告不会以UNKNOWN填0或把设计当测试通过。

[INFERENCE] 本地Phase 1审计与可离线完成的设计/风险/测试研究已完成。推荐下一阶段先做可信版本和官方SDK取证，再小步实施，不应直接以当前Continuous Logging或现有测试target作为“24小时无损采集已具备”的依据。

### 17.1 Phase 1 已完成事项

- [FACT] 本地关键源码与调用者、线程/队列/时间/日志/Marker/构建链静态审计，以及同一审计者三轮复核已完成。
- [FACT] 架构图、拟议接口、风险清单、23项含显式触发条件的FMEA及48条测试设计已整理；设计不等于实现。
- [FACT] 上一轮9项Python语义模型与1项符号所有权模型的现存结果已检查，全部限定在模型层，不是Qt并发或PCAN硬件验证。
- [FACT] 本次收尾已复核源码引用、矩阵计数、证据标签和416文件基准；具体结果见第20节及完整性JSON。

### 17.2 未完成事项及原因

- [UNKNOWN] Git commit/remote/与真实上游关系：快照无.git，本轮按指令不运行Git。
- [UNKNOWN] PCAN-Basic 5.1.0官方头文件、ABI、listen-only/事件/状态副作用与许可：本地无SDK，未进行网络取证。
- [UNKNOWN] IPEH-002022具体型号能力、42µs分辨率及驱动32768队列：没有官方资料或实物证据。
- [UNKNOWN] Qt/C++并发、ASan、实际QObject销毁与Windows构建/安装：未有可用构建环境，现有C++尝试失败；未执行这些验证。
- [HARDWARE TEST REQUIRED] 真实收帧、USB拔插、电源休眠、物理listen-only、时间误差和24小时台架：未取得实物试验结果。
- [FACT] PCAN后端、独立Writer/Health/SessionClock、HID/语音等均未开发；48条集成/验收用例没有因设计完成而标记通过。

### 17.3 Phase 2 建议与授权边界

[INFERENCE] Phase 2建议仅列于第18节与工时/文件规划。**本次收尾完成后停止，等待用户明确批准Phase 2；没有开始源码修复、PCAN开发、CI改动、构建环境安装或硬件操作。** 未完成证据项应作为后续验证门，不能在未核实前升级为FACT。

## 18. 下一阶段最值得实施的5项工作

1. [INFERENCE] 固定完整源码commit和PCAN-Basic资料包，证实型号、42µs、32768与listen-only/Event语义，形成最小可用API契约。
2. [INFERENCE] 单独修复并回归连接排序所有权、满队列commit、total_us/CSV边界三个现有P0/P1问题，恢复可编译的测试入口。
3. [INFERENCE] 建立PcanApi fake与唯一reader的PCANBasicConnection，先验证fail-closed被动、事件排空/stop与DLL降级。
4. [INFERENCE] 实施CaptureSession/SessionClock/RawQueue/Writer，补Health与Marker journal、分卷、故障恢复，先通过GUI冻结和写盘失败测试。
5. [INFERENCE] 固定Windows x64 CI与安装包，在台架执行48条矩阵及24小时记录，交付commit/hash/计数/误差/故障证据，不依赖实车。

## 19. 原审计轮结束完整性核验与交付文件（历史结果）

[FACT] 原审计轮结束时以及本次质量审查开始时，读取项目普通文件SHA-256与起始416文件清单比较，均为新增0、删除0、内容变化0、共416文件；这是历史结果。本次收尾后段出现新的工作区差异，当前状态以第20节及最终Integrity JSON为准，不能把历史结果当作当前工作区完全未变。该证明覆盖文件内容，不把它表述为Git status clean，也没有核验权限位/空目录等元数据。

[FACT] 起始清单的规范化JSON SHA-256：`cfd5e80b0aad62adf665c909a64ac15c1f63e0b63210aa302fc0594afa032e8b`。完整结果保存在`/tmp/BlueV8_Audit_Final_Integrity_2026-11-05.json`。本轮无任何Git命令、项目写入、安装或网络访问；原审计阶段所有报告与临时模型只写/tmp；本次收尾另按用户要求将最终三文件备份至Documents，实际复制结果见第20节。

[FACT] 交付：

- 主报告：`/tmp/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md`。
- 阶段检查点：`/tmp/BlueV8_Audit_Progress.md`。
- 初始文件清单：`/tmp/BlueV8_Audit_Baseline_2026-11-05.json`。
- 最终完整性结果：`/tmp/BlueV8_Audit_Final_Integrity_2026-11-05.json`。
- 9项语义模型：`/tmp/BlueV8_Semantic_Tests.py`及`/tmp/BlueV8_Semantic_Test_Results.json`，重跑只写/tmp结果。
- 所有权交叉模型结果：`/tmp/BlueV8_Reorder_Ownership_Model.json`。
- C++尝试结果：`/tmp/BlueV8_Queue_Test_Result.txt`及临时目录定位文件`/tmp/BlueV8_Queue_Test_Directory.txt`。

[FACT] 本报告包含源码事实/工程推断/未知项/实物需求分级、48项测试设计、三轮审查和23项FMEA。未执行的硬件、Qt集成、Windows构建与官方API核验没有标记通过；报告保存不是这些未决证据自动完成。

## 20. Phase 1 最终收尾质量审查

### 20.1 源码引用与历史未解析项

[FACT] 重新检查报告全部显式文件路径/行号引用，逐项读取真实文件、核验起止行范围并保存对应行片段和文件哈希；当前未解析引用为0。先前工具日志的两条`UNRESOLVED_REF`均由fork工作流路径拼接错误引起，已逐一核对为下列真实位置：

|历史记录对应内容|现已核实的正确路径与范围|直接核对结果|
|---|---|---|
|Windows fork构建job|`.github/workflows/fork-build.yml:49-72`|Windows x64、windows-2022、Qt安装和MSVC/CMake编译步骤存在。|
|fork版本说明注释|`.github/workflows/fork-build.yml:2-3`|3288f1f是注释记录的上游参照，不是本地HEAD证明。|

[FACT] 引用明细保存在本次收尾证据目录的source_reference_review.json及/tmp/BlueV8_Report_Validation_2026-11-05.json中。路径存在/行号范围校验不自动证明段落语义正确；本次另重读排序→model→manager→析构链，语义证据分级见第13.1节。

### 20.2 八项收尾检查的统一结果

|检查项|最终结果与限制|
|---|---|
|1 引用|[FACT] 显式路径及行号范围已重新核对，当前未解析项0；历史两项已对应真实fork文件。|
|2 测试数量|[FACT] 矩阵统一为48条：A9/B11/C6/D10/E6/F5/G1；全部位于第11章，G01只计一次。模型不混入用例总数，未执行项不标通过。|
|3 排序所有权|[FACT] 源码显式delete和调用链可证；[INFERENCE] 双replace/析构返回且无重入改表时的悬空别名推导；[UNKNOWN] 实际QObject线程、重入、故障栈和崩溃时点未测。|
|4 FMEA|[FACT] R01–R23共23项，每项有风险描述、显式触发条件、后果/严重度、探测证据、建议措施；硬件/官方副作用假设仍为条件。|
|5 Python层级|[FACT] 9项语义模型每一项及第10项符号所有权模型均明确不是实际Qt并发、C++ UAF、PCAN API或硬件测试；本次只核对历史脚本/结果，未冒称重跑。|
|6 PCAN官方证据|[UNKNOWN] 第6.1节SDK/API/型号能力逐项保持UNKNOWN，未取得新官方证据；42µs、32768、事件/监听顺序及副作用均未升级为FACT。|
|7 文件完整性|[FACT] 416项基准格式/规范哈希通过；审查开始时416项全匹配，结束复检为419文件，新增reports三文件、.DS_Store变化，其余415项原基准文件一致。差异保留，不等于Git clean；本轮命令未写项目文件。|
|8 完成边界|[FACT] Phase1已完成/未完成事项分别列于17.1/17.2；Phase2只列建议和授权边界，收尾后停止等待用户批准。|

### 20.3 基准核验与长期保存

[FACT] 原始基准文件为`/tmp/BlueV8_Audit_Baseline_2026-11-05.json`，包含416个项目相对路径及各自SHA-256。基准文件字节哈希为`332c775754ac2e12e843b08859ec59a9329d3065dd37bb5ef227de180a40921d`；按sort_keys=True、separators=(',', ':')规范化后的清单哈希为`cfd5e80b0aad62adf665c909a64ac15c1f63e0b63210aa302fc0594afa032e8b`。两种哈希对象不同，不应混淆。

[FACT] 本次将完整416项基准嵌入最终Integrity JSON的baseline_manifest字段，并保存原基准路径/字节哈希/规范哈希，避免仅保存三个交付文件后丢失基准内容。复核范围为项目普通文件内容，排除.git；没有执行Git或修改源码。

[FACT] 工作区在本次审查期间出现新增reports/BlueV8_SavvyCAN_Local_Audit_2026-11-05.md、reports/BlueV8_Audit_Progress.md、reports/BlueV8_Audit_Final_Integrity_2026-11-05.json及.DS_Store哈希变化。三份新增项均为审计文档；其中仅新增的Integrity JSON与质量审查前快照字节相同，另两份不相同。来源/创建者未核实[UNKNOWN]，不能据此推断是用户或某程序写入。本轮工具命令未创建这些项目内文件。完整性JSON保留历史结果和当前差异；没有删除、覆盖或把它们纳入新基准来隐藏差异。

### 20.4 Documents备份受阻与临时交付

[FACT] 用户要求的目录为`/Users/yuzhang/Documents/BlueV8_Audit_2026-11-05`。本次只尝试正常创建一次，返回`PermissionError: [Errno 1] Operation not permitted`；当前会话的可写范围不包含Documents。**该指定目录备份未完成**，没有通过其他路径、提权或绕过限制重试，也没有覆盖Documents已有文件。

[FACT] 已将最终报告、进度、Integrity JSON三文件准备在下列/tmp暂存目录，并生成只含这三文件的ZIP，复制后的逐字节SHA-256与ZIP内容核验结果写入本次收尾证据目录的backup_verification.json。这里的临时副本不能称为已完成Documents备份，/tmp也不保证长期保存。

- 暂存目录：`/tmp/BlueV8_Audit_2026-11-05`。
- 三文件ZIP：`/tmp/BlueV8_Audit_2026-11-05.zip`。
- 收尾证据目录：`/tmp/BlueV8_Final_QC_w85mjj99`。

[FACT] 本次仅修订审计文档与/tmp证据，Phase 2未开始。收尾后停止，等待用户批准Phase 2；Documents备份需用户手动移动暂存包或在具有目标目录写权限的会话中完成。
