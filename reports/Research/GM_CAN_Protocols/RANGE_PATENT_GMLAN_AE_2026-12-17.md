# Range 专利与 GMLAN $AE 公开资料调研

- 日期：2026-12-18。只用了公开网页，没有向任何车辆或设备发过任何东西。
- 可信度标记：
  - **【一手】**：我直接读过原始文件，例如 USPTO 专利 PDF 或 GMW3110 原文。
  - **【二手】**：来自转述页面、搜索引擎摘要、经销商或论坛页面，或者原文打不开、只看到摘要。
  - **【推断】**：我根据上面两类资料做的推论，没有直接出处。
- 本文**不是法律意见**。第 4 节只列技术上的异同，不对侵权问题下任何结论。
- 调研：Claude Code 子代理（Opus 5.5），2026-12-17 UTC，Windows 会话 job 1434a78f；维护者决定见 DECISION_LOG「DEC-RANGE-RESEARCH」（savvycan-cap#4 7822877499）。
- 主会话抽查：US 8,718,905 Claim 1 与 USPTO 图像 PDF 逐字一致；GMW3110 §8.20 的 CPID 定义（$01–$FE、5 个控制字节）、P3C 5000 ms、All-Node CAN Id $101 / 功能地址 $FE 与公开副本一致。
- 原始文件没有放进仓库：专利 PDF 按上面的 USPTO 链接取；GMW3110 是 GM 有版权的规范，只引用链接。

---

## 1 Range 专利

### 1.1 Range Technology 是谁：128 Combustion → Powerteq → Holley

| 事实 | 出处 | 可信度 |
|---|---|---|
| CARB 豁免令 D-751（2015-09-22）写的是："Range AFM Plus, part number RA001, produced and marketed by 128 Combustion (dba Range Technology)"。也就是说，Range Technology 是 128 Combustion 的经营名称。 | https://ww2.arb.ca.gov/sites/default/files/aftermarket/devices/eo/d-751.pdf （直接下载返回 403，内容来自搜索引擎对这份 PDF 的摘要） | 二手（一手文件的摘要） |
| 四件专利的申请人都是 128 Combustion（LLC/Inc.，Park City, UT）。发明人是 Kendall J. Mosher（Fort Collins, CO）、Chester J. Silvestri（Los Gatos, CA）、Adam Raper（Park City, UT）、David R. Emberson（Santa Cruz, CA）。 | 各专利首页，USPTO PDF：https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8718905 等 | 一手 |
| CB Insights 把 Range Technology 的总部列在 Los Gatos, CA（15732 Los Gatos Blvd），成立于 2010 年，产品是 GM/Ford 的 AFM、DFM、Start/Stop 禁用模块。发明人 Silvestri 也住在 Los Gatos。 | https://www.cbinsights.com/investor/range-technology （直接打开内容为空，来自搜索摘要） | 二手 |
| Google Patents 上 US9488116B2 的法律事件：<br>• 2014-12-17：128 Combustion, LLC 转让给 128 Combustion, Inc.<br>• 2020-04-01：发明人权益转让<br>• **2020-05-06：128 Combustion, Inc. 转让给 Powerteq LLC**<br>• 2021-11-19：Wells Fargo 登记担保权益，担保人包括 Holley Performance Products、Powerteq 等<br>• 2021-11-24：UBS 和 AEA 解除对 128 Combustion Inc 的担保<br>当前权利人：Powerteq LLC。 | https://patents.google.com/patent/US9488116B2/en （本次会话早些时候用抓取工具读过一次，后来 Google 返回 503） | 二手 |
| Range 现在作为 Holley 的品牌在卖（Holley 上有 RA003B 产品页；JEGS 把 RA003R/G 挂在 Edge Products 名下，Edge 属于 Powerteq）。 | https://www.holley.com/products/tuners_and_programmers/obd-ii_modules/afm-dfm_disabler/parts/RA003B ；https://jegs.com/i/Edge-Products/367/RA003R/10002/-1 （搜索结果） | 二手 |
| 经销商页面上 Range 的宣传语："Our patented technology is the only product that will disable Active or Dynamic Fuel Management … without reprogramming the factory ECU"，以及 "The Range AFM/DFM Disabler does not reprogram your factory ECU."。**页面上没有专利号。** | https://www.lsxceleration.com/range-technology-afm-dfm-fuel-management-disable-module-blue-ra003b/ | 二手（厂商宣传） |
| rangetechnology.com 和 holley.com 都被 Cloudflare 挡住，返回 403。**没能找到 Range 或 Holley 的 "virtual patent marking" 页面**，所以不知道 RA003 官方标注的是哪个专利号。 | — | — |

**结论【推断】**：Range 所说的 "patented"，最可能指 128 Combustion 的这个专利家族（见 1.2）。理由有三：公司身份对得上（D-751），发明人所在地对得上，专利权利最后转到了 Powerteq/Holley。但"RA003 对应哪个专利号"没有公开的官方对照。

### 1.2 专利家族与相关专利一览

| 号码 | 标题 | 申请号 / 关系 | 申请日 | 公告/授权日 | PTA / 期限说明 | 权利要求数 | 估计到期 | 状态 |
|---|---|---|---|---|---|---|---|---|
| **US 8,738,270 B2** | Method and apparatus for improving the fuel economy of a variable displacement engine | 13/233,599（家族最早的非临时申请）；公开号 US 2013/0073169 A1（2013-03-21） | 2011-09-15 | 2014-05-27；2014-09-02 发更正证书（claim 1 第 5 行删去 "and"） | PTA 422 天 | 17 | 约 2032-11-10【推断：2031-09-15 加 422 天】 | 没能核实（Google 503） |
| **US 8,718,905 B2** ← 与 AFM 禁用最直接相关 | Supplementing engine control via a diagnostics port | 14/076,499，是 13/233,599 的 CIP；临时申请 61/865,419（2013-08-13）；公开号 US 2014/0067231 A1（2014-03-06） | 2013-11-11 | 2014-05-06（首页注明有 terminal disclaimer） | PTA 0 天 | 21 | 约 2031-09-15【推断：按 35 USC 154，从最早非临时申请日 2011-09-15 起算 20 年】 | 没能核实 |
| **US 9,488,116 B2** | Supplementing engine control via a diagnostics port | 14/219,890，是 14/076,499 的 continuation；公开号 US 2014/0207351 A1（2014-07-24） | 2014-03-19 | 2016-11-08 | PTA 108 天 | 14（**内容是 start/stop，不是 AFM**） | Google 估计 2032-01-01 | Google 显示 Active；第 4 年费 2020-04-23 已缴（并有 2020-11-05 获准的年费请愿），第 8 年费 2024-04-18 已缴【二手】 |
| **US 9,989,005 B1** | Method and apparatus for modifying an automobile engine control unit | 15/637,263（首页没有相关申请）；PCT 为 WO 2019/005472 A1（2019-01-03） | 2017-06-29 | 2018-06-05 | PTA 0 天 | 22 | 约 2037-06-29【推断】 | 没能核实；PCT 的国家阶段没查到 |

以上书目信息来自 USPTO 原版 PDF 首页【一手】：

- https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8738270
- https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/8718905
- https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/9488116
- https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/9989005

家族里的其他文件：Google Patents 上 US9488116B2 的 "Cited by" 列出了 US9989005B1、WO2019005472A1（128 Combustion），以及 Powerteq 的 US10800418B2、US10906482B2【二手】。**我没找到这个家族在 9,488,116 之后的其他 continuation。** 但 Google Patents 在会话后半段一直返回 503，所以检索不完整。

**排除或不属于 Range 的专利**：

- **US 10,240,541 B2**："Methods and systems for overriding automotive computer controlled cylinder management"，发明人兼权利人是个人 Brock Matthew Eastman，优先权日 2017-01-11。做法是用数字电位器改传感器电压，例如 ECT，以此禁止 VCM/ECO。**不是 Range 的专利**，方法也完全不同。来源：https://patents.google.com/patent/US10240541B2/en 【二手】。
- **US 10,800,418 B2**（Powerteq LLC，申请日 2018-08-31，授权日 2020-10-13）："mode expansion module"，用车上原有的开关选择工作模式，并修改 ECM 发出的命令或传感器信号。它属于 Powerteq，但不是专门针对 AFM 的专利，本次没有细读。来源：首页【一手】，https://image-ppubs.uspto.gov/dirsearch-public/print/downloadPdf/10800418 。

### 1.3 独立权利要求原文（逐字转录）

转录说明：以下文字是从 USPTO 原版图像 PDF 逐字人工转录的，个别字符可能有误，以 PDF 为准。原文本身的语法瑕疵照原样保留，例如 "no modification of the factory ECU are required"、"operate at in a full"。

#### US 8,718,905 B2（共 21 项；独立权利要求为 1、10、11、14）【一手】

**Claim 1**
> 1. An electronic device comprising:
> a housing;
> a processor and a memory disposed within the housing;
> a connector arranged to couple the electronic device to a diagnostic port associated with a vehicle having a factory engine control unit (factory ECU) that includes ECU memory and ECU control algorithms, the factory ECU being arranged to direct operation of an engine in a plurality of different displacement modes; and
> an interface that allows the processor and the memory to communicate messages to the factory ECU through the diagnostics port;
> wherein the processor is configured to send a control command message to the factory ECU while the vehicle is being driven, wherein the control command causes the factory ECU to direct operation of the vehicle in a selected one of the plurality of different displacement modes that is different than the displacement mode that the factory ECU would otherwise direct operation of the vehicle in, without requiring any modification of the factory ECU.

**Claim 10**
> 10. An electronic device comprising:
> a dongle style housing;
> a processor and a memory disposed within the housing;
> a connector arranged to couple the electronic device to an OBD-II diagnostic port associated with a vehicle having a factory engine control unit (factory ECU) that includes factory ECU memory and factory ECU control algorithms, the OBD-II diagnostics port being coupled to a CAN compliant vehicle communications bus;
> an interface that allows the processor and the memory to communicate messages to the factory ECU through the diagnostics port and the CAN compliant vehicle communications bus;
> a CAN-controller; and
> a CAN transceiver for sending and receiving messages on a CAN compliant vehicle communication bus through the diagnostics port; and
> wherein the processor is configured to communicate using a CAN communication protocol and to send a control command to the factory ECU via the diagnostic port while the vehicle is being driven, the control command being arranged to sometimes instruct the factory ECU to direct operation of the vehicle in a first displacement mode different than a second displacement mode that the factory ECU would otherwise direct operation in at that time without requiring any modification of the factory ECU memory and without requiring any modification of the factory ECU control algorithms, and wherein both the first and second displacement modes are supported by the factory ECU.

**Claim 11**
> 11. A method of directing the displacement of a vehicle having a variable displacement engine and a factory engine control unit (factory ECU), the method comprising:
> sending a displacement control command from a device coupled to a diagnostic port associated with the variable displacement engine to the factory engine control unit while the vehicle is being driven, wherein the displacement control command directs the factory engine control unit to cause the engine to operate at a designated displacement that is at least sometimes different than a second displacement that the factory ECU would otherwise direct operation of the vehicle in at the time the displacement control command is sent, and wherein no modification of the factory ECU are required to enable the factory ECU to direct operation at the designated displacement, and wherein both the designated displacement and the second displacement are displacements supported by the factory ECU.

**Claim 14**
> 14. A non-transitory computer readable medium suitable for use in conjunction with an automobile having a variable displacement engine and a factory engine control unit (factory ECU), the computer readable medium comprising programmed instructions configured to:
> send a displacement control command from a device coupled to a diagnostic port associated with the variable displacement engine to a factory ECU while the vehicle is being driven, wherein the displacement control command directs the factory ECU to cause the engine to operate at a designated displacement that is at least sometimes different than a second displacement that the factory ECU would otherwise direct operation of the vehicle in at the time the displacement control command is sent, and wherein no modification of the factory ECU are required to enable the factory ECU to direct operation at the designated displacement, and wherein both the designated displacement and the second displacement are displacements supported by the factory ECU.

**与"禁用 AFM"直接相关的从属权利要求（原文）**
> 6. The electronic device of claim 1, wherein: the vehicle includes a variable displacement engine; and the processor is arranged to direct the factory ECU to maintain the engine in a full displacement mode even when the factory ECU might otherwise determine that transitioning to a partial displacement operating mode is appropriate.
> 7. The electronic device of claim 6, wherein the processor is further configured to repeatedly issue the control command to maintain the engine in a full displacement mode while the vehicle is being driven.
> 12. A method as recited in claim 11 further comprising repeatedly issuing the displacement control command during operation of the engine, wherein the displacement control command directs operation in a full displacement mode, whereby the variable displacement engine is caused to substantially always remain in the full displacement mode while the vehicle is being driven.
> 16. A computer readable medium as recited in claim 14 wherein the displacement control command directs operation in a full displacement mode, whereby the variable displacement engine is caused to substantially always remain in the full displacement mode while the vehicle is being driven.
> 18. A computer readable medium as recited in claim 14 wherein the programmed instructions are arranged to at least sometimes direct the engine control unit to enter a diagnostics mode and the displacement control command is sent when the engine control unit is operating in the diagnostics mode.

其余从属权利要求的要点：

- 2/3：诊断口符合 OBD-II，或 JOBD/EOBD。
- 4/5：dongle 形态，由诊断口供电，或内置电源。
- 8/9：命令用于改变排量模式；9 增加"为提高燃油效率反复发出"。
- 13/17：在 ECU 本来要用全缸时，改为指令部分排量。
- 15：指定排量至少有时不同于 ECU 自己的决定。
- 19/20/21：做成 dongle，或 OBD-II 口上的部件。

#### US 8,738,270 B2（共 17 项；唯一独立权利要求为 1）【一手】

**Claim 1**（按印刷原文；2014-09-02 的更正证书要求删去第 5 行的 "and"，即 "processor and to communicate" 改为 "processor to communicate"）
> 1. An electronic device comprising:
> a housing;
> a processor and a memory disposed within the housing;
> an interface that allows the processor and to communicate with a vehicle controller associated with a vehicle having a variable displacement engine, the vehicle controller arranged to direct operation of the vehicle in a plurality of different displacement states;
> a connector that allows the electronic device to be coupled to a diagnostic port associated with the vehicle;
> wherein the processor is configured to 1) receive from the vehicle controller, power train state data characterizing a current displacement state of the vehicle, 2) based upon the power train state data, determine whether to send a control command recognized by the vehicle controller wherein the control command is sent through the diagnostics port and affects the displacement of the vehicle while the vehicle is being driven and wherein the control command is arranged to direct the vehicle controller to direct operation of the vehicle in a selected one of the plurality of different displacement states that is different than the displacement state that the vehicle controller would otherwise direct operation in; and 3) when the control command is sent, receive a message from the vehicle controller indicating whether the control command has been implemented or rejected by the vehicle controller.

从属权利要求 17 原文："The electronic device of claim 1 wherein the control command is self-test or diagnostic command."

#### US 9,488,116 B2（共 14 项；独立权利要求为 1、14；内容是 start/stop）【一手】

**Claim 1**
> 1. An electronic device comprising:
> a housing;
> a connector that allows the electronic device to be coupled to a network port associated with a vehicle having a factory engine control unit (ECU) arranged to direct operation of the vehicle, wherein the factory ECU is arranged to at least sometimes implement a start/stop feature in which an engine is automatically turned off in selected circumstances during normal operation of the vehicle; and
> a processor and a memory disposed within the housing, wherein the processor is configured to send a control command message to the factory ECU through the network port as the vehicle is being driven, wherein the control command is configured to direct the factory ECU not to utilize the start/stop feature to automatically turn off the engine in the selected circumstances during normal operation of the vehicle.

**Claim 14**
> 14. A non-transitory computer readable medium suitable for use in conjunction with a vehicle having a factory engine control unit (ECU) arranged to direct operation of the vehicle, wherein the factory ECU is arranged to at least sometimes implement a start/stop feature in which an engine is automatically turned off in selected circumstances during normal operation of the vehicle, the computer readable medium comprising programmed instructions configured to:
> send a control command message to the factory ECU through a diagnostics port as the vehicle is being driven, wherein the control command is configured to direct the factory ECU not to utilize the start/stop feature to automatically turn off the engine in the selected circumstances during normal operation of the vehicle.

从属权利要求的要点：

- 2：不修改 ECU，也不伪造发给 ECU 的信息。
- 5：同时禁用 hill holding。
- 10：命令只禁用 start/stop，不改别的设置。
- 13：行驶中反复发出命令。

#### US 9,989,005 B1（共 22 项；独立权利要求为 1、16；内容是临时改写 RAM）【一手】

**Claim 1**
> 1. An electronic device for modifying a controller of a vehicle, the electronic device comprising:
> a housing;
> a processor and a memory disposed within the housing;
> an interface that allows the processor and the memory to communicate with the controller;
> wherein the processor is configured to 1) detect whether an ignition of the vehicle has been enabled, 2) when the ignition has been enabled, query the controller for information about the vehicle, 3) establish a session with the controller in order to communicate with the controller, and 4) temporarily reprogram the controller by using a different substitute command set to operate the vehicle, wherein an original command set is intercepted and replaced with the different substitute command set when the original command set is being loaded to RAM of the controller.

**Claim 16**
> 16. A method for temporarily reprogramming a controller of a vehicle using a secondary control unit, the method comprising:
> inserting the secondary control unit into a diagnostic port of the vehicle before an ignition of the vehicle has been powered on;
> receiving at the secondary control unit from the controller information about the vehicle to determine memory location in RAM of the controller for an operation for controlling the vehicle to be modified;
> establishing a session with the controller in order to establish communication between the controller and the secondary control unit;
> and
> when a command set for the operation for controlling the vehicle is being loaded to RAM of the controller, replacing the command set for the operation for controlling the vehicle with a substitute command set that is different from the command set for the operation for controlling the vehicle, wherein replacing the command set with the substitute command set temporarily reprograms the controller.

从属权利要求的要点：

- 8/20：替换后的命令集让可变排量发动机不再切换，或者一直用全部气缸。
- 10：禁用 start/stop。
- 21/22：熄火后替换失效，并被擦除。

### 1.4 这些权利要求在保护什么

**US 8,718,905（与 AFM 最相关）**【一手，原文概括】

- 核心内容：一个插在诊断口（OBD-II）上的设备，在**车辆行驶时（while the vehicle is being driven）**，通过诊断口给**原厂 ECU** 发一条"控制命令"或"排量控制命令"，让 ECU 按一个与它自己本来会选的不同的排量模式运行。这样做**不需要修改 ECU**（独立权利要求 10 还专门写明不改 ECU 存储器、不改控制算法），而且两种排量模式都是原厂 ECU 本来就支持的。
- **独立权利要求里没有限定下面任何一项**：
  - 具体的诊断服务（没出现 GMLAN、$AE、Mode $08、"output control"、"device control"、CPID 这些词）
  - 具体的报文字节或 CAN ID
  - TesterPresent
  - 读取 VIN 或 PID
- 独立权利要求也**没有要求周期性重发**。周期重发只出现在从属权利要求 7、9、12 里。
- 从属权利要求 18 增加了"先让 ECU 进入 diagnostics mode，再发命令"这一步。
- 独立权利要求 10 另外要求：dongle 外壳、OBD-II 口、CAN 控制器和收发器、使用 CAN 协议。
- 方法权利要求 11 和介质权利要求 14 的对象是 "variable displacement engine"，要求是"至少有时（at least sometimes）"不同于 ECU 自己的决定。

**说明书里的实施方式**（只是例子，本身不构成权利要求的限制）【一手，8,718,905 第 5–8、17–21 栏】

- 设备发送的是车上控制器"已经支持的 self-test / diagnostics 命令"，通过双向通信收到确认、拒绝（可能带原因）或数据。设备可以先识别车型，再自动配置。协议举例里写到了 "CAN, SAE J1939, GMLAN, OBD II, SAE J1587 and LIN"。
- FIG. 8（方法 500）：
  - 先判断发动机是否在运转，例如转速 > 100 RPM。
  - 发送 "all cylinder operation mode command"，等 ACK，没收到就重发。
  - 间隔约 100–150 ms（举例约 110 ms）后重复。
- FIG. 9：
  - 上电后先延时约 5 s。
  - 查询发动机转速和车速（data queries）。转速阈值举例 300 RPM，车速阈值举例约 9 MPH。
  - 先发 "diagnostic mode command"（616/617），再发 "diagnostic command instructing the ECU to stay in all cylinder operation"（618），之后延时 50–100 ms（619）。
  - 原文提到 "certain GM specs call for a timeout of on the order of 2-3 seconds"，因此需要一个诊断模式计时器。
  - 停车时停止发送，让诊断模式 "lapse"（自然失效）。
  - 查询间隔 5–10 s，停车时 15–20 s；可以睡眠，用约 15 s 的唤醒定时器。
- 全文没有出现 "$AE"、"DeviceControl"、"CPID"、"TesterPresent"、"Mode $08" 这些词。我逐页看过第 5–8 栏和第 17–21 栏，并对照了早先 Google Patents 页面的摘要【一手+二手】。

**US 8,738,270**：独立权利要求 1 要求三步。

1. 从车辆控制器接收"描述当前排量状态的动力总成数据"。
2. 根据这些数据决定是否发送"车辆控制器能识别的控制命令"（行驶中，经诊断口），让控制器换到与它本来决定不同的排量状态。
3. 发出后接收控制器的"已执行或已拒绝"回复。

这一件的方向是提高燃油经济性，也可以用于强制部分排量。【推断】它和 RA001 "AFM Plus" 在用途上对得上。

**US 9,488,116**：行驶中通过网络口或诊断口发控制命令，让 ECU 不使用 start/stop。与 AFM 无关。

**US 9,989,005**：建立会话后，在命令集加载到 RAM 时用替换命令集"临时重编程"控制器，例如替换成"不切换排量"。这是改写内存的路线。

---

## 2 GMLAN $AE（DeviceControl）和 CPID

### 2.1 GMW3110 原文怎么规定（2010-02 版的公开副本）【一手】

来源：GMW3110-2010 "GMLAN Enhanced Diagnostic Test Mode Specification"，公开副本在 https://www.docdroid.net/zTNov8C/gmw3110-2010-pdf 。相关章节是 §8.20 DeviceControl（第 237–242 页）、§6.2.4 P3C、§8.15 TesterPresent、§8.2 InitiateDiagnosticOperation、附录 B。

- **用途**："The purpose of this service is to allow a test device to override normal output control functions in order to verify proper operation of a component or system, or to reset/clear variables used within normal control algorithms."
- **报文格式**：
  - "Each device control message shall fit in a single frame and as such contains a maximum of six data bytes after the service Identifier byte. The first data byte (after the service identifier) of a device control request message is a Control Packet Identifier (CPID). The remaining five bytes are used to provide output control information."
  - "Valid CPID numbers can range from $01 thru $FE. Corporate common CPIDs shall be defined starting at CPID $FE and numbered sequentially backwards… A $00 in place of the CPID number in the request message is used to completely cancel all active device controls."
- **CPID 是什么**：CPID 是"控制包标识"。同一个 ECU 里不同的输出控制包用 CPID 区分，每个 CPID 内部的位和字节含义由该 ECU 自己定义。原文："Device control is performed by manipulating predefined bits and/or bytes within a message to indicate to the device which output(s) or control function(s) the tool wants to override."
- **CPID 定义写在哪里**：具体 ECU 的 CPID 定义、限制条件和 $E3 代码都要求写在 "CTS, SSTS, or supplemental diagnostic specification"。这些是 GM 内部文件，**不在 GMW3110 里**。GMW3110 只在附录 B 公开了公司通用的 CPID $FE（Theft Deterrent Relearn / EEPROM Access）和 $FD（Disable All System Outputs / ECU Reset / Learned Source ID Reset 等）。
- **正响应**：`$EE` 加上 CPID 回显（表 210、211）。所以抓包里的 `02 EE 10` 就是对 CPID $10 的正响应。
- **负响应**：
  - `$12`：没有 CPID，或者"报文长度与该 CPID 期望的长度不符"。
  - `$31`：不支持该 CPID，或者是安全 CPID 而 ECU 仍处于锁定状态。
  - `$78`：响应等待中。
  - `$E3` DeviceControlLimitsExceeded，后面再带 2 个字节的限制代码，可以作为非请求消息主动发出。
- **TesterPresent 保持**："This service requires that a TesterPresent ($3E) service be sent at least once every P3C ms or the device will cancel all active device controls and resume normal control of its outputs."
  - P3C 名义值 5000 ms，最大 5100 ms。
  - 规范建议 "the tester transmits a TesterPresent request message every 2 s"。
  - 功能寻址的 TesterPresent 帧在表 157 里正好是 **`$101 $FE $01 $3E`**，不需要响应。这与抓包里三款设备每约 2 s 发一次的帧完全一致。
  - P3C 超时后，ECU 执行与 $20 ReturnToNormalMode 相同的逻辑。
- **会终止所有 DeviceControl 的情况**："A TesterPresent (P3C) time-out occurs. / A device control request is received with a CPID number of $00. / A device control limit is exceeded… / A ReturnToNormalMode($20) request message is received. / The device is powered down."
- **DTC 抑制**："Upon receiving a DeviceControl request message, an ECU shall normally inhibit the setting of Diagnostic Trouble Codes (DTCs)… Once DTCs are inhibited, they will remain inhibited until a TesterPresent ($3E) timeout occurs or until a ReturnToNormalMode ($20) service request is received."
  - 只有在 $AE **之前**先发 `$10 $03`（InitiateDiagnosticOperation, enableDTCsDuringDevCntrl），DTC 算法才会继续运行（§8.2）。
- **安全与限制**：ECU 内置 DeviceControl 限制，超限时退出并回 `$7F $AE $E3 xx yy`。制造工序可以通过 $27 的专用等级绕过部分限制。
- **规范自带的例子**：发往 PCM（$241）的 `07 AE 01 00 03 00 00 78`，回复 `$641 02 EE 01`；以及 `06 AE 02 01 00 80 00`。例子里的 CPID $01（IAC）和 $02（EGR）**只是示例**，并不是真实 ECU 的定义。

### 2.2 用规范去解读抓包帧（技术解读）

- `7E0: 07 AE 10 00 00 00 10 00`：
  - PCI=07，单帧，7 字节；SID=$AE；**CPID=$10**；CB1..CB5 = `00 00 00 10 00`，即只有第 4 个控制字节的 bit4（0x10）置位。【一手：格式依据 GMW3110】
  - 这个位代表什么，**取决于目标 ECM 自己的 CPID $10 定义，公开资料里没找到**【未找到】。
  - ECM 回 `02 EE 10` 说明它接受了这个 CPID 和这个长度。按规范，长度不对会回 $12，CPID 不支持会回 $31【推断，依据规范】。
- `07 AE 31 06 00 00 00 00`（Carbyte 偶尔发）：CPID=$31，CB1=$06，其余为 0。**含义未找到。**
- `101: FE 01 3E`：与 GMW3110 表 157 的功能寻址 TesterPresent 逐字节一致，用来让 DeviceControl 在 P3C（约 5 s）内不超时【一手】。
- 由此推出的规范层面结论【推断，依据规范】：
  1. 拔掉设备后，最迟约 5.1 s 发生 P3C 超时，ECM 应恢复正常输出控制。这和厂商说的"拔下即恢复"一致。
  2. 抓包里的设备在 $AE 之前没有发 `$10 $03`，所以按规范，DeviceControl 激活期间 ECM 应抑制 DTC 的设置。实际 E38/E92 等 ECM 的实现是否完全如此，没有公开资料可以验证。

### 2.3 其他公开资料里的 $AE 和 CPID

| 内容 | 出处 | 可信度 |
|---|---|---|
| openECU（Saab 9-3 Trionic 8，GMLAN）文档写的帧格式是：请求 `0x7E0: 07 AE [CPID] [B1]..[B5]`，期望回复 `02 EE [CPID] …`，释放用 `02 AE [CPID] …`。T8 的 CPID 表是空的（占位）。依据是台架诊断和抓包。 | https://github.com/jbsanderson92/openECU | 二手（社区资料，不是 GM ECM） |
| 同一作者的 openDDM 和 openPDM 有车门模块的 9 项 CPID 表，与发动机无关。 | https://github.com/jbsanderson92/openDDM ；https://github.com/jbsanderson92/openPDM | 二手 |
| pcmhacking.net 的教程和工具帖把 mode $AE 称为 "Request Device Control"，属于 Class 2 / GMLAN 时代的叫法。有帖子说：没有 device control 安全访问时，ECM 会拒绝"发动机运转中用 mode AE 控制起动继电器"的请求。 | https://pcmhacking.net/forums/viewtopic.php?t=6730&start=70 ；https://pcmhacking.net/forums/viewtopic.php?t=7040 （页面 403，内容来自搜索摘要） | 二手 |
| Go 库 gocan 的 gmlan 包定义了 DEVICE_CONTROL = 0xAE。 | https://pkg.go.dev/github.com/roffe/gocan/pkg/gmlan | 二手 |
| Vector CANdesc 的 GM 技术参考（公开在 GitHub Pages 上的 GM EPS 工程文档）列有 DeviceControl (Sid $AE) 和 "EnableDTCsDuringDeviceControl ($10 $03)"。 | https://c4atchm3n0w.github.io/ElectricPowerSteering_RH850_GM_T1XX_website/... （搜索摘要；直接打开 404） | 二手 |
| 一篇论坛转贴的 GM AFM 维修手册原文（E38 时代）写道："The scan tool output control is used to deactivate half of the engine cylinders, V4 mode, by commanding all of …"。其中的 "Cylinder Deactivation Inhibit Reasons" 列表据说包括"通过扫描工具输出控制让所有气缸工作"。也就是说，原厂工具有"强制 V4"和"强制全缸"这类输出控制，但**没有给出对应的 CPID 或报文**。 | https://chevroletforum.com/forum/tahoe-suburban-25/2009-suburban-burns-oil-57281/page5/ （页面 403，内容来自搜索摘要） | 二手，没能核对原文 |
| 2024 Silverado（DFM）维修手册的 "Conditions for DFM Operation" 和抑制原因列表里**没有**"扫描工具"这一项。 | https://static.nhtsa.gov/odi/inv/2025/INRD-PE25001-11969.pdf | 一手（只针对 DFM 这段节选） |
| HP Tuners 和 EFILive 公开讨论的都是**改标定**来关闭 AFM/DOD（DOD/AFM 使能标志、P3400 段 DTC 等），不是 $AE/CPID。 | https://forum.hptuners.com/showthread.php?p=704153 ；https://www.corvetteforum.com/forums/c7-tech-performance/4956475-afm-dod-disable-with-hpt.html （搜索摘要） | 二手 |

**在 E38/E92/E78/E80/E90 上找 CPID $10 或 `00 00 00 10 00` 的含义：没找到。**

- 我试过的搜索词包括："07 AE 10"、"AE 10 00 00 00 10"、"$AE $10"、"CPID $10"、"AE 31 06"、"CPID $31"，以及 AFM、DeviceControl 与 E38/E92 的各种组合。
- 涉及的来源包括 GitHub、pcmhacking、HPT、EFILive、维修手册转贴，都没有命中。
- 也没有找到任何 GM 发动机 ECM 的公开 CPID 表。

---

## 3 其他闭缸器的公开资料

| 品牌 | 公开说法 | 出处 | 可信度 |
|---|---|---|---|
| Range（RA003 等） | • "patented technology"，"does not reprogram your factory ECU"，"Unplug it to return to factory settings"<br>• 官方 FAQ（搜索摘要）称模块在发动机启动前是 "silent"，不影响遥控启动<br>• 老款不支持 2022 改款卡车和 2021+ SUV，新款支持 2023–2026 卡车和 2021–2026 SUV<br>• 经销商建议长时间停放时拔下，以免耗电 | https://www.lsxceleration.com/range-technology-afm-dfm-fuel-management-disable-module-blue-ra003b/ ；https://www.rangetechnology.com/support/faq/ （403，搜索摘要）；https://www.rangetechnology.com/platform/chevrolet/silverado-1500/2023-2026/ （搜索摘要）；https://realtruck.com/p/range-active-fuel-management-disable-device/ | 二手（厂商） |
| Carbyte（OBD Solutions/OBDLink） | • "disables the AFM/DFM system and keeps the engine firing on all cylinders, all the time"<br>• 兼有 start/stop 禁用和 OBD 扫描工具功能（配合 App）<br>• 支持 2021+ SUV 和 2022+ 卡车<br>• 页面写 "**patent-pending technology**"，没有号码<br>• 不说明工作方法 | https://www.obdlink.com/products/carbyte/ | 二手（厂商） |
| Boost | • "connects directly to the vehicle's OBD-II port and disables cylinder-deactivation operation … without … reprogramming the factory ECU"<br>• "begins operating within seconds"<br>• 熄火时耗电 0.71 mA<br>• 不适用于 10 速变速箱、C8、2022 及以后车型<br>• 不禁用 start/stop<br>• 不说明工作方法 | https://www.michiganmotorsports.com/tuning-mail-order-and-hp-tuners/boost-afm-dod-dfm-disabler-2006-2020-gm-5-3l-6-0l-6-2l-made-in-usa-silverado-sierra-tahoe-yukon-suburban-avalanche-camaro-corvette-escalade-envoy-trailblazer-g8-caprice/ | 二手（经销商） |
| MaxCylinder | 只找到电商列表，例如 2007–2022 Silverado/Sierra。论坛用户称它比 Range 便宜约 70 美元。没有官方技术说明。 | https://www.corvetteforum.com/forums/c7-tech-performance/4895790-c7-afm-disabler.html （搜索摘要） | 二手 |
| 泛泛的厂商博客 | 说法互相矛盾，可信度低：<br>• "sends a passive signal on the data network that keeps the engine computer from ever commanding the deactivation cycle"<br>• "intercepts the deactivation command"<br>• "simulates the resistance of the solenoid valves"<br>• "a disabler that simply broadcasts the same override command continuously can create conflicts on the CAN bus" | https://eircore.com/blogs/news/how-does-an-afm-disabler-work ；https://www.trucktokforum.com/threads/is-an-afm-dfm-disabler-worth-it-for-your-gm-truck.477/ （搜索摘要） | 二手，低可信 |
| 论坛轶事 | • 插着 Range 时，排放 readiness monitor 的标志一直不完成，拔下后才陆续完成<br>• Range 用户报告用 Autel 扫描工具时要先拔掉 Range<br>• 有用户说用了约 2 周后开始报码 | https://www.tahoeyukonforum.com/goto/post?id=1534459 ；https://www.gmtruckclub.com/threads/afm-dfm-disabler.1482020/ （搜索摘要；原页面 403 或 tollbit 付费墙） | 二手，轶事 |

- **公开资料里没找到任何一款（Range、Boost、MaxCylinder、Carbyte、BlueV8）的拆解、CAN 抓包或协议说明，也没有任何来源说它们用的是 $AE DeviceControl。**
- readiness 不完成的轶事与 GMW3110 "DeviceControl 激活期间抑制 DTC" 的规定方向一致。但这只是【推断】，原帖没有解释机理。
- 我找到的 CARB 豁免令只有 Range RA001（D-751）这一份；**没有找到 RA003 或其他品牌闭缸器的 CARB EO。**

---

## 4 技术对比（只列技术异同，不是法律意见）

对比对象：US 8,718,905 的独立权利要求 1、10、11、14 和几项从属权利要求，以及 US 8,738,270、US 9,989,005 的独立权利要求。另一边是背景里已经核实过的台架抓包行为。下表只说明"权利要求文字里写了什么"和"抓包里观察到了什么"。**某个要素是否"满足"，要看权利要求解释，不在本文范围内。**

| 权利要求要素（原文要点） | 抓包观察 | 技术异同 |
|---|---|---|
| 插在诊断口（OBD-II）上、有外壳、处理器和存储器的设备（8,718,905 cl.1）；dongle、CAN 控制器和收发器、CAN 协议（cl.10） | 四款都是 OBD 插头设备，在 CAN 上向 0x7E0 发诊断请求 | 物理形态和总线类型同类 |
| 向原厂 ECU 发 "control command"（cl.1、10）或 "displacement control command"（cl.11、14），且这个命令让 ECU 按不同于它本来决定的排量模式运行 | 发一帧 GMLAN $AE、CPID $10、控制字节 `00 00 00 10 00`，ECM 回正响应 | 抓包证明发了 DeviceControl 请求并被接受。至于它是否改变排量模式：CPID $10 的含义没有公开，台架模拟也看不到发动机实际效果，**无法用公开资料证实** |
| "while the vehicle is being driven" | 设备在能和 ECM 通信时发 $AE（台架上是一上电或一有 ECM 就发）。没响应时每 2.5、6.2 或 10 s 重发；有正响应后不再发 $AE，只发 $3E 保活 | 说明书实施例是在行驶中按 50–150 ms 反复发命令，停车时停发。抓包的时间模式明显不同：命令一次，之后靠 TesterPresent 维持。"命令只在启动时发一次"算不算 "while being driven"，是解释问题，本文不判断 |
| 不修改 ECU（cl.1）；不改 ECU 存储器和控制算法（cl.10） | 没看到 $34/$36/$3B/$A5 等编程或写内存服务，只有 $AE 和 $3E（Carbyte 另有 Mode 01/09 读取） | 一致的一面：没有写内存。与 9,989,005（改写 RAM 中的命令集、建立会话、按车辆信息定位 RAM 地址）是**不同路线** |
| 从属 cl.7、12、16：反复发命令，保持全排量 | $AE 不周期重发（只在没响应时重试）；周期发的是 $3E | 差异：周期性的是保活帧，不是控制命令本身 |
| 从属 cl.18：先让 ECU 进入 diagnostics mode，再发命令 | 发 $AE 之前没有 $10、$28、$A5 等进入诊断模式的请求 | 差异：没有单独的"进入诊断模式"步骤。不过按 GMW3110，$AE 本身会建立一个靠 $3E 维持的状态，这是否等同于 "diagnostics mode" 是解释问题 |
| 说明书实施例：周期查询转速和车速，按阈值决定何时发送 | 三款只发 $AE 和 $3E；Carbyte 只在开始时读一次 Mode 01 PID 00/20/40/60、1C 和 VIN（09 02） | 差异：没有观察到按转速或车速决定发不发的逻辑。Carbyte 读的是支持位图和 OBD 标准类型，用途更像识别车辆 |
| 8,738,270 cl.1：接收描述当前排量状态的动力总成数据 → 据此决定是否发命令 → 接收"已执行或已拒绝"回复 | 收到了 `02 EE 10`（可以看作"已接受"的回复）；没有观察到读取排量状态的数据 | 第 3 步有对应的报文；第 1、2 步在抓包里没有观察到 |
| 9,488,116：禁用 start/stop 的命令 | 帧里是否包含 start/stop 控制位：未知 | 无法判断 |
| 权利要求没有限定具体服务、报文或 CPID | 抓包使用 $AE、CPID $10 | 权利要求文字对"用哪种诊断服务"没有限定；说明书提到 GMLAN 和 "self-tests and diagnostics" 命令 |
| 期限 | — | 按 20 年规则估算：8,718,905 约 2031-09-15，8,738,270 约 2032-11，9,488,116 约 2032-01-01（Google 估计）；9,989,005 约 2037-06【推断】。年费状态只核实了 9,488,116 |

---

## 5 没找到的和下一步

**没找到，或没能核实的：**

1. CPID $10 和控制字节 `00 00 00 10 00` 在 E38、E92、E78、E80、E90 上的含义。没有任何公开的 GM 发动机 ECM CPID 表。
2. CPID $31 加数据 `06`（Carbyte）的含义。
3. 任何一款闭缸器（Range、Boost、MaxCylinder、Carbyte、BlueV8）的公开拆解、CAN 日志或厂商技术说明，以及"它们用 $AE"的公开说法。
4. Range 或 Holley 官方的专利标注（virtual marking）：RA003 对应哪个或哪些专利号，没找到。rangetechnology.com 和 holley.com 都返回 403。
5. US 8,718,905、US 8,738,270、US 9,989,005 的官方法律状态（年费是否缴纳、是否失效）和当前权利人。Google Patents 在会话后半段持续返回 503；USPTO Patent Center 和年费页面需要浏览器 JS。现在只有 9,488,116 的状态有二手信息。
6. WO 2019/005472 的国家阶段（CA、AU、EP 等），以及 128 Combustion 或 Powerteq 在 2019 年后有没有专门针对 DFM 或 2023+ 车型的新申请。
7. Carbyte 所说 "patent-pending" 的申请号。
8. 涉及这些专利的诉讼：搜索里没看到。只找到 Definitive Holdings v. Powerteq（D. Utah 2:18-cv-00844），那是另一件调校相关专利的案子，与本主题无关。
9. GM 维修信息里 AFM "scan tool output control" 的原文（只有论坛转贴的搜索摘要），以及 GDS2/Tech2 输出控制项名称与 CPID 的对应关系。

**建议的下一步（都只是查资料，不涉及车辆）：**

- 用浏览器打开 USPTO Patent Center，查 14/076,499、13/233,599、14/219,890、15/637,263：
  - 年费和失效状态
  - 审查档案（file wrapper），特别是 14/076,499 的授权理由（Reasons for Allowance）和审查意见答复。这对弄清 "while the vehicle is being driven"、"control command" 在审查中是怎么被理解的最有用。
  - 再到 USPTO Assignment Search 核对权利人链条。
- 在 Google Patents 等恢复后，检索所有主张 61/865,419 或 13/233,599 优先权的公开文本，以及 Powerteq、Holley、OBD Solutions 名下 2019–2026 年的申请。
- 查看手头 Range 实物或包装、说明书上有没有 "Pat."、"US x,xxx,xxx" 字样或标注网址。
- 如果需要做 FTO 或侵权判断，请把本文第 1.3 节的原文和第 4 节的技术事实交给专利律师。本文不提供这类意见。
