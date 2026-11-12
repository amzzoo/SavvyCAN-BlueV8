# BlueV8 Phase 2 · D0 版本取证、官方资料核验与独立测试

日期：2026-11-06。状态：本轮可完成的版本/文档核验与独立测试已完成；原生SDK文件锁定及Qt/Windows/实物验证仍有缺口。**D1未开始。**

## 0. 范围与结论

[FACT] 本轮仅研究、读取源码、查询公开官方资料及执行独立C++测试。没有修改SavvyCAN源文件、构建配置或Git历史，没有安装软件，没有写Documents，没有新建ZIP。正式材料统一位于本项目reports/；测试可执行文件仅放系统临时目录。现有Phase1材料/旧ZIP保留，未再复制为多个报告版本。

[FACT] 已确认本地415个排除reports/、.git和.DS_Store的文件与官方QT6WIP固定commit逐文件一致；Apple CLT已可用，原失败的队列测试现在在ASan+UBSan、TSan两种构建下均编译/运行成功。官方网页已证实若干关键API语义及硬件规格，但**未拿到Windows SDK包/PCANBasic.h/x64 DLL的字节和哈希**。

[INFERENCE] 可将本地内容固定到下述上游commit作为D1内容基准；建议D1第一批仅处理连接排序所有权和满队列误提交，时间/CSV与写错传播独立后续评审。尚未批准或实施任何修复。

## 1. 可追溯源码基准

### 1.1 直接证据

|事项|核验结果|
|---|---|
|项目根目录|[FACT] /Users/yuzhang/SavvyCAN-BlueV8；没有.git入口。未运行Git命令。|
|官方仓库/分支|[FACT] collin80/SavvyCAN，QT6WIP；从GitHub连接器读取公开branches与Git tree接口。|
|本轮查询时分支commit|[FACT] `b085b6f6379f69052a66c6e2d2db6f6cd46af249`。|
|commit记录时间|[FACT] GitHub返回2026-11-04T00:54:48Z；合并PR #1173，macOS串口带点名称处理。该时间是commit记录时间，不是本机采集时间。|
|commit关联tree|[FACT] `0dbf466f2a11e1c701da683a9fbf13aaa78e641d`。|
|tree完整性|[FACT] GitHub递归tree有442项（含目录），truncated=false；其中415个blob。|
|本地内容比较|[FACT] 本地415个文件按Git blob算法计算SHA-1：相同415、修改0、本地独有0、上游独有0。|
|tree重建|[FACT] 使用本地真实文件字节、官方树中的文件mode和Git排序/树编码重建，根tree等于官方0dbf466f2a11e1c701da683a9fbf13aaa78e641d；本地执行位也无差异。|
|独立SHA-256基准|[FACT] D0清单规范SHA-256为`a3bf362744c751bfefe8b6bfe9414dbc6d3c8d91d29a1f8ac270c0f32b6215d8`，完整415项清单在BlueV8_D0_Integrity.json。|
|应用版本字段|[FACT] config.h:4的VERSION=242、CMakeLists.txt:2的project version=1.0仍不是Git commit。|

[FACT] 查询来源：[官方QT6WIP分支API](https://api.github.com/repos/collin80/SavvyCAN/branches/QT6WIP)、[固定commit](https://github.com/collin80/SavvyCAN/commit/b085b6f6379f69052a66c6e2d2db6f6cd46af249)、[固定tree API](https://api.github.com/repos/collin80/SavvyCAN/git/trees/0dbf466f2a11e1c701da683a9fbf13aaa78e641d?recursive=1)。原始响应保存在D0_evidence/QT6WIP_branch.json和QT6WIP_tree.json；逐文件比较、重建结果见BlueV8_D0_Upstream_Comparison.json。

### 1.2 可以与不可以据此推导什么

[FACT] 本地代码快照内容在本次查询快照点与上述QT6WIP commit完全一致。因此现在能够把该完整commit作为**内容可追溯基准**，而不再只依据短hash注释、VERSION242或两个本地目录相同。Phase1中“上游是否一致”为UNKNOWN，本轮已补齐这个内容层面的证据。

[UNKNOWN] 本地没有Git元数据，故本地HEAD、remote、是否由某次clone/archive操作得到、提交祖先关系以及ahead/behind提交数仍未知；不能把内容一致写成“本地分支HEAD已经验证”或“Git working tree clean”。未来分支也可能移动，本报告只固定已取证的commit，不使用浮动QT6WIP作为可复现构建身份。

[INFERENCE] D1应以完整commit `b085b6f6379f69052a66c6e2d2db6f6cd46af249` + 当前SHA-256清单为基准。若后续恢复/建立真实Git检出，先验证该commit与415项文件再移植补丁，不在本轮初始化仓库、拉取、切换或提交。

## 2. 官方SDK资料：核验层级

[FACT] PEAK官方版本历史列出2026-07-01发布的PCAN-Basic 5.1.0；官方产品页给出Windows API包入口和x86/x64/ARM64接口DLL供应范围。[版本历史](https://www.peak-system.com/support/software-information/development-kits/pcan-basic/)，[产品页](https://www.peak-system.com/products/software/development-packages/pcan-basic/)。

[UNKNOWN] 原生SDK包本身未取得。官方包URL为`https://www.peak-system.com/fileadmin/media/files/PCAN-Basic.zip`：浏览工具拒绝application/zip；本地urllib因DNS解析失败未下载。官方Include/PCANBasic.h地址返回text/x-c但浏览工具不解析；一次raw提取工具调用被取消，未重试。因此不能声称锁定SDK包哈希、读过native头文件、核实native sizeof/packing/calling convention、读取x64 DLL文件版本/签名、核实.lib与再分发许可。

[FACT] 已读证据包括：PEAK官方PCANBasic.NET **5.1.0 BackwardCompatibility**参考页、参数说明PDF **ver.3.0**及硬件产品页。托管方法与原生API语义密切相关，但C#签名不是C ABI；PDF版本号也不是SDK版本号。下文FACT限定为官方文档内容，**不是DLL实测或已完成native ABI审查**。

[FACT] 22个官方资料URL、版本范围、21条FACT/UNKNOWN/实物核验记录统一保存在BlueV8_D0_PEAK_Evidence.json。该JSON是来源索引与归纳，不是SDK/PDF原始字节副本，不伪造原文件SHA-256。Phase1历史报告不回写成“当时已知”；新增证据以本D0报告为准。

## 3. API与数据结构的核验结果

### 3.1 核心接口与数据

|项目|本轮获得的官方文档证据|仍未验证|
|---|---|---|
|PCANBasic.h|[UNKNOWN] 已定位官方Include地址，但工具不解析其内容。|5.1.0实际声明、调用约定、结构打包、导入库/导出名全部待SDK文件核验。|
|TPCANMsg|[FACT] 官方5.1.0托管兼容结构用于classic CAN：11/29bit ID、MSGTYPE、LEN与8字节DATA；FD使用单独类型。|native结构ABI和sizeof；不能把C++/CLI value class声明当native C++ struct。|
|TPCANTimestamp|[FACT] 文档给出毫秒、毫秒回绕和微秒三个字段及总微秒公式；时间域为Windows启动以来的微秒。|native字节布局、实际设备/驱动输出行为与主机时钟配对误差。|
|TPCANStatus|[FACT] 状态可以按位组合；主要overrun/empty/bus位已核对，见3.4。|native枚举/typedef最终以头文件为准；单一返回值不等于精确丢帧计数。|
|CAN_Initialize关联语义|[FACT] 同进程重复初始化已用通道会失败；已预设listen-only会在初始化生效；初始化可能清除既有总线错误状态。|native完整函数签名/旧默认参数兼容性，不从.NET两参数方法推定C ABI。|
|CAN_Uninitialize关联语义|[FACT] 可释放指定通道；NONEBUS释放调用程序持有的全部通道，不是其他进程全部连接。|退出延迟/拔出异常的native实测；生产设计只释放本owner的指定通道。|
|CAN_Read关联语义|[FACT] 持续读取至QRCVEMPTY，消息类型需区分data/RTR/error/status；某些非OK bus错误返回仍带有效数据。|native输出有效性逐状态核对和组合码实测；不得直接复制网页示例的泛化处理。|
|CAN_GetStatus关联语义|[FACT] 官方参考列出bus状态和设备移除相关错误。|原生GetStatus是否清瞬态overrun等副作用仍UNKNOWN，不能假设纯无副作用。|
|CAN_SetValue / CAN_GetValue|[FACT] 参数有各自读写/初始化限制，BufferLength以字节计；不支持项可返回参数错误。|不能用托管UInt32示例推断x64 HANDLE传参宽度、指针或所有native buffer布局。|

[FACT] 结构/方法来源：[TPCANMsg](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/68f579df-e587-a3bb-9d25-7a7a8ee93550.htm)、[Timestamp](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/4f55937b-3d8f-de9e-62a9-be1b8a150f05.htm)、[Initialize](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/ef4e3224-df13-e5ba-d898-33255f53f7d8.htm)、[Uninitialize](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/90fe7172-5d2c-3d86-599b-74a1dfabd600.htm)、[GetStatus](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/bad470ce-0edc-25dd-0348-34c8bb1650e4.htm)、[SetValue](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/baf7efac-6f1d-d2e8-b234-4d7f9d8cbd72.htm)、[GetValue](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/e56357bd-9b6d-302e-9f02-4490df52d3f1.htm)。

### 3.2 Listen-only、重复初始化与共享占用

[FACT] 官方ListenOnly说明允许初始化前设置，默认Off，初始化后也可读写；断开会失去已启用状态。PCAN-USB在其支持范围内。[ListenOnly](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/3e5e1a2d-b990-4cc6-9908-001585cd3871.htm)。

[INFERENCE] BlueV8连接顺序应为：确认设备身份 → 初始化前设置listen-only且检查成功 → Initialize → 回读模式/实际bitrate → 注册事件 → 主动drain一次 → 进入Capturing。重连重复核验。不能先主动初始化再补设监听来规避敏感窗口；任一步模式无法确认则不进入采集。

[FACT] 初始化参考区分PCAN-View的bitrate冲突NETINUSE、其他模式冲突ILLMODE、同进程重复初始化INITIALIZE、驱动缺失NODRIVER等。PCAN-View打开本身不等于必然独占。[Initialize返回与Remarks](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/ef4e3224-df13-e5ba-d898-33255f53f7d8.htm)。

[HARDWARE TEST REQUIRED] 目标设备/固件/驱动组合的共享模式、listen-only回读、是否完全不ACK/不发主动error flag仍须台架验证。禁止应用发送入口并不替代硬件监听配置；不在D0向设备调用Initialize或Write。

### 3.3 接收事件与driver queue

[FACT] 官方Read参考声明接收队列最高32,768条，需重复读至QRCVEMPTY；接收被禁用也可能返回empty。事件不是报文数量计数器。[Read](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/4535ad4b-48fd-7be4-82df-89cde1fd53ed.htm)。产品页进一步写明该缓存上限按CAN通道计，不能把它当应用RawQueue容量或24小时缓存。[PCAN-Basic产品特性](https://www.peak-system.com/products/software/development-packages/pcan-basic/)。

[FACT] Windows ReceiveEvent需要初始化后设置；事件原来为非signaled时有新数据才通知。收到通知应排空，manual-reset另需复位；官方同时介绍auto-reset及manual-reset语义。[ReceiveEvent](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/56fd40a9-11b2-4e78-91c6-f9b0089693a2.htm)、[Using Events](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/4601f07f-bf14-454d-bf58-fc0bb6ae2b19.htm)。

[FACT] 参数PDF说明重初始化后要重设事件，并建议Uninitialize后才CloseHandle，防止API使用失效HANDLE；值为0表示禁用。PDF版本3.0，此处只确认说明书契约。[PCAN Parameters，PCAN_RECEIVE_EVENT节](https://www.peak-system.com/produktcd/Develop/PC%20interfaces/Windows/PCAN-Basic%20API/PCAN-Parameter_Documentation.pdf#page=54)。

[INFERENCE] 保留Phase1的单worker事件方案：auto-reset候选事件+QWinEventNotifier/worker loop；每批有预算时必须显式续排空，不能留有队列却等待下一边沿。最后empty检查附近的唤醒竞态仍需软件/驱动实测。Qt notifier可用性和native HANDLE buffer规则没有因.NET示例使用UInt32而自动得到验证。

[UNKNOWN] 实际驱动版本的满队列丢新/旧策略、状态消息占槽和exact lost count仍无证据。32768是官方文档的容量上限，不是本轮实测值；应用的读后seq也无法发现所有读前丢失。

### 3.4 Overrun、bus状态与硬件计数

|文档标识|文档数值|已确认的区分|
|---|---|---|
|PCAN_ERROR_OVERRUN|0x00002|[FACT] 控制器读出不及时。|
|PCAN_ERROR_QOVERRUN|0x00040|[FACT] 接收队列读出不及时，与控制器层分开。|
|PCAN_ERROR_QRCVEMPTY|0x00020|[FACT] 无待取记录，不能作为丢帧数量。|
|PCAN_ERROR_BUSOFF|0x00010|[FACT] Bus-off状态。|
|PCAN_ERROR_BUSPASSIVE|0x40000|[FACT] Error passive状态。|
|PCAN_ERROR_BUSHEAVY / BUSWARNING|均0x00008|[FACT] 别名/同位值，不能重复算成两种独立事件。|

[FACT] 上表值和可组合语义来自[官方5.1.0 TPCANStatus定义](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/7a053f95-7aec-e8af-00c5-e3f9047c0521.htm)；原生编译仍须官方头文件。状态观察次数不是硬件丢失帧数，不能凭这些flag反推出N帧损失。

[FACT] BusOffAutoReset默认Off，配置需要已初始化通道；开启会让驱动自动重置bus-off控制器。[BusOffAutoReset](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/0a342681-5ade-4a4f-9bec-3a04f790f37b.htm)。[INFERENCE] BlueV8不因“无人值守”就默认启用，应先验证被动模式和恢复对其他客户端的影响，记录每次恢复gap。

[FACT] 官方Error Frame定义DATA[2]/DATA[3]为REC/TEC字段。[Error Frames](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/d8b8c576-cc90-4757-a914-4a503f9553d1.htm)。[UNKNOWN] 这补充了Phase1的能力未知项，但不证明IPEH-002022及待用驱动一定提供这些帧、输出频率/时效或可随时轮询TEC/REC。未得到帧时应显示unsupported/unknown，不能写0。

[FACT] 官方Status Frame规定前四字节以大端表示状态，普通ID和LEN不用于CAN数据解释；其中BusPassive行的数据字节对应0x40000，但Code列显示4000h，与枚举存在不一致。[Status Frames](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/080b4916-e4c0-4ebf-aec7-956dc31eb5ab.htm)。[INFERENCE] 原始返回码/4字节都保留；以匹配版本头文件与官方更正核实，不照抄矛盾表格生成代码。

[FACT] 特别需要修正接收设计：官方兼容Read页明确BUSLIGHT、BUSHEAVY、BUSOFF等非OK返回时MessageBuffer和TimestampBuffer仍有效。**只在status==OK时处理输出会丢健康/状态证据**；反过来，把所有非empty错误都当有效数据也不成立。[Read返回与Status消息](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/4535ad4b-48fd-7be4-82df-89cde1fd53ed.htm)。[UNKNOWN] native接口对所有组合码的逐项输出有效性仍须SDK/实测核对，不能直接复制网页示例。

### 3.5 时间戳：官方单位、时钟域与硬件分辨率

[FACT] 官方TPCANTimestamp说明以Windows启动为时间原点，给出：

```text
api_us64 = uint64(micros)
         + uint64(millis) * 1000
         + uint64(millis_overflow) * 2^32 * 1000
```

[FACT] 托管字段资料给出millis为UInt32，millis_overflow和micros为UInt16；micros有效部分0..999。公式是官方文档事实，不再仅是假设算术，但native packing/ABI仍未知。[结构与公式](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/4f55937b-3d8f-de9e-62a9-be1b8a150f05.htm)、[millis](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/369da504-77da-c825-80cd-c33a26fc2728.htm)、[overflow](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/e78e2b29-72b4-5401-8333-eb3dec4754e0.htm)、[micros](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/53a2eac7-b4fe-b02a-e917-08215a178524.htm)。

[INFERENCE] 32bit毫秒约49.71天回绕；错误用32bit存总微秒则约71.58分钟回绕。先扩位后乘/移位。应把上述值命名为API时间，不把它无证据地称为“USB设备开机硬件裸计数”。保留原字段、api_us64、host_monotonic、session_us与mapping版本；重连记录epoch/gap，但不假定每次Initialize后API时间必回零。

[FACT] IPEH-002022所属PCAN-USB官方规格是**约42µs时间戳分辨率**；API按微秒表示不等于硬件精度1µs。[PCAN-USB技术规格](https://www.peak-system.com/products/hardware/external-pc-interfaces/pcan-usb/?L=1)。[HARDWARE TEST REQUIRED] 具体固件/驱动时间量化、漂移、USB积压偏差、休眠时间行为及Marker端到端误差仍需实物；D0没有测时钟同步精度。

### 3.6 枚举与具体硬件识别

[FACT] Attached channels的官方示例先查询count再建立channel information数组；native结构大小需SDK确认。[GetValue channel array](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/f6856925-2109-619a-6b68-8b751ed1c216.htm)。

[FACT] DevicePartNumber对classic PCAN-USB可能返回合并的`IPEH-002021/002022`，所以有这个参数也未必能自动区分隔离型号。[DevicePartNumber](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/a75435fc-6883-4f52-8af3-06285fb7bb3d.htm)。[UNKNOWN] 目标实物是否有可用GUID、稳定device ID及通道序号仍待测；不能仅保存USBBUS1来保证重插后身份。

[FACT] 硬件产品页将IPEH-002022列为隔离PCAN-USB，CAN2.0A/B、5kbit/s–1Mbit/s，SJA1000控制器，隔离规格最高500V。[PCAN-USB](https://www.peak-system.com/products/hardware/external-pc-interfaces/pcan-usb/?L=1)。[INFERENCE] 本项目按classic CAN配置，不把SDK支持FD/XL外推成该适配器能力；隔离规格也不等于接线、终端和实车安全均已验证。

## 4. 独立C++队列测试：本次实际执行

### 4.1 环境与可复现输入

[FACT] `xcode-select -p`返回/Library/Developer/CommandLineTools；clang++为Apple clang14.0.0，target=x86_64-apple-darwin21.6.0。本轮未安装CLT/Qt/CMake；命令PATH仍未发现cmake/qmake/qmake6。

[FACT] D0_tests/test.cpp、QObject、QDebug逐字节等于上一轮未能编译的三个临时输入；test.cpp直接包含当前项目utils/lfqueue.h，头文件SHA-256记录在BlueV8_D0_Queue_Test_Results.json。Qt原子依赖以std::atomic包装替身实现，QDebug是空输出替身；没有链接Qt或执行PCAN调用。

[FACT] 完整编译argv、退出码、stdout/stderr、耗时及范围声明保存在BlueV8_D0_Queue_Test_Results.json；复现命令和限制见D0_tests/README.md。可执行文件位于系统临时目录，未放入源码或生成ZIP。

### 4.2 执行结果

|构建|编译|运行|Sanitizer报告|范围|
|---|---|---|---|---|
|ASan+UBSan，C++17/-O1/-g/-pthread|[FACT] exit0|[FACT] exit0|[FACT] stderr空|原LFQueue头文件+std::atomic替身；非Qt/Windows/PCAN验证。|
|TSan，单独构建|[FACT] exit0|[FACT] exit0|[FACT] stderr空|只覆盖该测试执行路径；不是无全部竞态证明。|

|用例|本次实际观察|含义|
|---|---|---|
|容量/FIFO|[FACT] 4000数组槽仅容纳3999条，依序读回。|仅正常环形边界，不是4000有效容量。|
|满队列误commit|[FACT] 填满后get返回空，再无条件queue使peek返回空，缺陷复现。|assert成功表示观察到错误，不是缺陷已修复。|
|get/flush/commit交错|[FACT] 待写slot为99，中间flush后commit读到旧值17，缺陷复现。|按顺序安排的交错；不是实际并发flush压力。|
|正常SPSC百万交换|[FACT] 两个std::thread有序交换1,000,000个整数，两种构建各运行一次通过。|验证std::atomic替身路径，未验证Qt QAtomicInt、QByteArray/CommFrame负载或真实Manager。|

[FACT] **以上不是实际Qt并发测试、QObject生命周期测试、CANConnection::sendFrame集成调用、Windows测试或PCAN硬件测试。** ASan/TSan未报错不意味着逻辑错误不存在；前两项故障用例复现的根本原因是接口/索引协议，合法内存访问仍可能丢数据。本轮没有把100万条交换当1Mbit/s性能或24小时稳定性结论。

## 5. D1最小修复方案（本轮仅规划）

### 5.1 第一批：建议优先A与B

|补丁|源码问题与证据|最小修改边界（拟议）|必须保留的行为|验收方法|
|---|---|---|---|---|
|D1-A 连接排序所有权|[FACT] connections/connectionwindow.cpp:825-849两次replace；connections/canconnectionmodel.cpp:146-152转发；connections/canconmanager.cpp:87-95销毁旧对象。|[INFERENCE] 增加独立、不析构对象的move/swap通道，model只负责一次完整布局通知；UI上下移使用该通道；replace保留替换用途。涉及这三组.cpp/.h；方法名只是拟议，不声称已存在。|连接对象身份、句柄、计数、target过滤和线程存活不因排序丢失；显示Bus随顺序变更的既有语义明确。|Qt fake连接带析构计数，2/3连接上移下移及边界/无选择；排序0析构，最终各析构1次，持续timer访问无UAF；ASan+Qt事件循环验证G01。|
|D1-B 满队列合法提交|[FACT] connections/canconnection.cpp:193-201在get失败后仍queue；utils/lfqueue.h:53-60只在debug告警仍推进。|[INFERENCE] get成功才queue，非法full commit不推进索引；不在本补丁重写队列或引入PCAN。明确记录未能入队的local echo，而不是静默清空队列。|不能因显示队列满就无意阻止原本的物理发送：建议保持piSendFrame仍被调用、返回值仍来自发送结果；echo丢失与发送失败分别统计。若决定满即拒发，须单独产品决定，不能暗改。|填至N-1再调用真实sendFrame+fake发送后端：旧帧顺序/数量完整，索引不跳；发送调用次数/返回值不变，echo-drop仅增1；正常入队、send失败、同/跨线程路径覆盖。|

[INFERENCE] 两项应独立小补丁与独立回归。D1-A的悬空结论保留Phase1条件：P/S有效且不同、无重入改表、两次replace及析构返回时产生悬空别名；具体Qt崩溃位置/阻塞时点仍未实测。D0队列测试直接包含头文件，但并未运行CANConnection，D1-B必须补真实槽/信号路径测试。

### 5.2 独立后续小补丁：时间/CSV与写入失败传播

|补丁|最小范围|测试方法与通过标准|
|---|---|---|
|D1-C 总微秒与CSV边界|[INFERENCE] 统一s*1000000+us读取；先修 `canframemodel.cpp:861`、normalizeTiming相关读数与 `framefileio.cpp:2279`；loadNativeCSVFile检查header/各版本最小列数/空Dir、保留合法0..999及负整数时间；无效数值报错。格式列名不变，不扩成新raw格式。|[INFERENCE] 同一时刻TimeStamp(123,456789)与(0,123456789)模型/CSV回读相同；0/42/999/1000、秒边界、>32bit微秒、UTC量级、负时间；短header/5列V2/空Dir/截断尾行安全失败，不越界。现有classic/FD/filtered/LogNotes用例继续通过。|
|D1-D continuous写错上报|[INFERENCE] framefileio.cpp:2498-2515检查short/0/-1/flush失败并传播；mainwindow.cpp:1349-1375及定时flush调用处理失败，LOGGING不继续冒充成功；counter按实际成功写入更新。保留GUI同步写盘结构，避免混入Writer架构。|[INFERENCE] 可失败QIODevice/sink注入短写/0/-1/flush错误；验证有限进展/错误latch/文件偏移与计数；满盘临时卷另测。真实数据完整行不变，异常结果可见；不声称这解决GUI卡顿导致的积压。|

[INFERENCE] D1-C/D不与A/B强行合并，分别评审和验收。Marker journal、RawQueue/Writer、PCAN后端、SessionClock及安装器都留在对应后续阶段，不混入D1最小修复。

### 5.3 回归前提与明确延期的风险

[FACT] 当前独立CLI测试可用，但仍未发现Qt/CMake开发工具，已有旧test/接口陈旧问题仍在；D0没有跑生产Qt集成测试。`unit_tests/CMakeLists.txt:228-239`提供另一套CTest入口。D1验收前必须确认可编译的Qt测试环境与目标版本；不以当前原子替身替代它。本轮没有安装该环境或修改测试构建。

[INFERENCE] D1-A/B可先获准开发，但未完成真实Qt回归不得标记修复验收通过；优先建立最小Qt fake连接target，避免一开始把全部陈旧测试当作可运行套件。现有SerialBus/文件导入/过滤/分析行为应回归。

[UNKNOWN] 并发resetTimeBasis/flush、静默自动重连、打开设置强制重连、ErrorFrame有效位/Qt QFlags用法等风险尚未修复。D1-B仅解决非法commit，不证明并发flush安全；D1-C仅解决所列时间链，不承诺所有后端时域已统一。后续需单独生命周期/同步协议，不通过禁用所有原功能来掩盖问题。

## 6. 未解决事项、阶段判断及下一步

|事项|状态|影响|
|---|---|---|
|内容版本基准|[FACT] 已证实415文件/mode/tree等于固定上游commit。|可追溯地开始D1补丁评审。|
|本地Git HEAD/祖先与提交ahead/behind|[UNKNOWN] 无.git，未运行Git。|不能声称已验证本地提交历史；后续建立真实检出须另行操作。|
|Windows SDK5.1.0文件级锁定|[UNKNOWN] 包/头/DLL/.lib/签名/许可未取得。|**D0仍有这一交付缺口**；原生PCAN开发/分发前必须补，不影响无PCAN的A/B缺陷设计。|
|官方文档语义与硬件规格|[FACT] 已补listen-only、事件、32768、timestamp域/公式、overrun位、约42us等证据。|仅文档层确认，不等于实物支持/性能证明。|
|实际Qt并发/对象销毁/完整App构建|[UNKNOWN] 未执行。|D1修复验收门，不能由CLT替身测试替代。|
|Windows x64/真实PCAN/24h|[HARDWARE TEST REQUIRED] 未执行。|后端与长期采集验收门；D0未接实车或设备。|

[INFERENCE] 建议下一步由用户决定是否开始**D1-A、D1-B最小两项**，并同步明确Qt回归环境；C/D拆开后续。SDK原始文件与x64 ABI取证继续作为进入原生后端阶段的硬前提，当前不宣称整个D0取证闭环已经完成。

[FACT] 本轮到此停止；没有实施D1。正式目录为reports/，没有使用Documents或新增ZIP。

## 7. 交付索引

- 本报告：BlueV8_Phase2_D0.md（本轮唯一D0主报告）。
- 项目起止内容清单：BlueV8_D0_Integrity.json（排除reports/.git/Finder元数据）。
- 上游逐文件/mode/tree比对：BlueV8_D0_Upstream_Comparison.json；官方响应D0_evidence/QT6WIP_branch.json、QT6WIP_tree.json。
- PEAK来源与证据层级：BlueV8_D0_PEAK_Evidence.json；D0_evidence/build_peak_evidence.py为生成索引的辅助脚本，不是API实现。
- 独立C++结果：BlueV8_D0_Queue_Test_Results.json；输入与复现说明D0_tests/。
- 项目进度：BlueV8_Audit_Progress.md更新D0结果；Phase1历史报告及既有备份不作新的重复复制。

[FACT] 完整性最终结果与报告校验已补入BlueV8_D0_Integrity.json。正式成果文件在reports/内新增是本轮明确授权的写入范围，不应把报告新增当作SavvyCAN源码修改。

## 8. 本轮结束完整性与质量检查

[FACT] 2026-11-06T09:41:07+08:00 重新核算同一排除范围的415文件：新增0、删除0、内容变化0；起止规范SHA-256均为`a3bf362744c751bfefe8b6bfe9414dbc6d3c8d91d29a1f8ac270c0f32b6215d8`。12处明确源码路径/行号引用有效；4项独立C++测试在两种sanitizer构建下均有exit0记录。完整结果见BlueV8_D0_Integrity.json。

[FACT] reports/内新增的是已授权D0材料；原有历史报告/ZIP没有再次复制、删除。完整性范围排除reports/.git/Finder元数据，不把内容一致称为Git clean。D0研究完成但SDK原始文件锁定仍未完成；D1未开始。
