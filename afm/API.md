# AFM 模拟逻辑接口（sim.api 1）

本文说明采集器内嵌模拟模块（issue #4）实际实现的接口，由 Claude Code 编写。写有“不支持”的项目就是没有实现。示例逻辑见 [examples/threshold-example.js](examples/threshold-example.js)，它与引擎解耦，不含任何车型或 AFM 内容。

## 版本

| 项 | 值 |
|---|---|
| 逻辑接口 | `sim.api === 1` |
| 逻辑包格式 | `bluev8-afm-logic/1`（见 `tools/afm_logic_sign.py`） |
| 逻辑版本 | 1–4 段数字，如 `1.0.3`；更新只接受更高版本 |

## 运行模型

- 每次 Start 都新建一个 QJSEngine，脚本顶层代码执行一次。引擎不提供扩展：没有 console、定时器、文件、网络或 Qt 对象。
- 一次 Start 到 Stop 之间，全局变量会保留。Stop 后引擎销毁，下次 Start 从头开始。
- 逻辑在独立线程中运行，不阻塞界面。逻辑自己不保存 TRC，也不逐帧写盘。
- **日常用法：随采集运行（#4 7521941631、7522801141）。** 主窗口的 Trace Capture 是唯一的 Start/Stop。装了已验签的逻辑时，每次采集都在同一个 PCAN 会话里（只有一个读取线程，Trace 照常开）把每一帧交给逻辑，逻辑被动运行，什么都不发：
  - 每次采集开始时调用一次 `onStart`（第一帧之前），采集正常 Stop 时调用一次 `onStop`；FAULT 时不调用。
  - TRC 照旧录下全部帧。`onFrameFilter` 和逻辑出错都只影响逻辑本身，不影响 TRC 和采集；逻辑出错停止后，采集继续进行。
  - 没有已验签的逻辑时只采集，采集状态写明 `capture only, no logic running`。
  - 采集进行中可以 Update Logic，新逻辑从下一次采集开始生效；这次采集的记录仍写实际运行的版本。
  - 面板日常只显示逻辑版本、状态和 Update Logic。模式说明、“Run the logic (passive, nothing sent) with Trace Capture”勾选框和单独的 Start/Stop 是开发入口，设置 `AFM/DeveloperControls=true` 才显示，保护和限制不因隐藏而改变。
- 单独运行（开发入口）时不刷新帧列表；随采集运行时，帧列表照常刷新。
- 每次运行只有一种输入，由运行方式决定，两种输入从不混合：
  - **实时（live）**：随采集运行，或在 PCAN 发送会话上运行时，只送入本次运行开始之后、Stop 之前收到的帧。帧列表里已有的帧、上一次运行的帧都不会送入。
  - **回放（Replay）**：开发入口的 Start 一律回放：只送入 Start 那一刻帧列表的快照，按列表顺序和帧时间戳回放。不开 PCAN 会话，运行期间收到的实时帧不会送入。
  - start 记录的 `input` 和 stop 记录的 `input.source` 写明本次是 `live` 还是 `replay`。
  - #4 7537201658 删除了开发入口的 ACTIVE PCAN 台架、面板自己的 Trace 关实时输入会话（开发入口的 Shadow）和虚拟总线（Virtual bus）；开发入口的 Start 只回放。

## 回调（全局函数）

| 回调 | 必需 | 调用时机 |
|---|---|---|
| `onFrame(frame)` | 是，缺少时为 FAULT | 每个有效的 Classic CAN 接收数据帧调用一次 |
| `onTick(ms)` | 否 | 见下文“定时” |
| `onStart()` | 否 | 脚本加载后、第一帧前 |
| `onStop()` | 否 | 用户 Stop 或连接变化而停止时。FAULT 后和程序退出时不调用 |

`frame` 的字段：

- `id`：数字
- `ext`：是否扩展帧
- `bus`：总线编号
- `t`：微秒。回放时是帧时间戳；实时输入时是该帧到达本程序的时间，从本次 Start 起算（单调时钟，不受系统时间调整影响）
- `data`：字节数组，每个元素 0..255

**哪些帧送入 `onFrame`**

- 只送入接收帧。本机发送帧及其回显、日志中记录的发送帧都不送入。
- 只送入有效的 Classic CAN 数据帧（最多 8 字节）。以下帧不送入，分别计数，写入 stop 记录和停止状态：
  - CAN 错误帧、PCAN 状态帧：`errorFrames`；
  - 远程帧（RTR）：`remoteFrames`，即使它与数据帧同 ID；
  - CAN FD 帧、无效帧：`invalidFrames`。
- 长度不够的数据帧仍然送入，由逻辑判断是否输入不足（例如调用 `sim.flagInsufficient`）。
- 逻辑声明了 `onFrameFilter` 时，只有通过筛选的帧送入，见下一节。

## onFrame 输入预筛选（可选）

逻辑可以在脚本里声明全局变量 `onFrameFilter`，让 C++ 先按 CAN ID、ID 类型、DLC 筛掉不需要的帧，省掉这些帧的 JavaScript 调用。声明写在脚本里，逻辑包的 SHA-256 和签名照常覆盖它，包格式不变。示例见 [examples/filter-example.js](examples/filter-example.js)。

```js
var onFrameFilter = {
    mode: "INCLUDE",                                  // "ALL"、"INCLUDE" 或 "EXCLUDE"
    rules: [
        {id: "0x100-0x1FF", type: 11, dlc: 8},        // 同一条规则内各字段都要满足（AND）
        {id: ["0x7E8", "0x18DAF1xx", {value: "0x18DB0000", mask: "0x1FFF0000"}]}
    ]                                                 // 规则之间任一满足即匹配（OR）
};
```

- **不声明（或 `mode: "ALL"`）：** 所有帧照旧送入，旧逻辑包不受影响。
- **`INCLUDE`：** 只送入匹配任一规则的帧；**`EXCLUDE`：** 送入不匹配任何规则的帧。
- 每条规则至少写一个字段，只有三个字段：
  - `id`：一项或一个列表。每项可以是数字、`"0x7E8"`（精确值，字符串必须带 `0x`，按十六进制）、`"0x100-0x1FF"` 或 `{from, to}`（闭区间）、`{value, mask}`（`(id & mask) == value`），或十六进制通配 `"0x18DAF1xx"`（`x`、`X`、`?` 代表任意一位十六进制数，等价于 value/mask；没写出的高位为 0，例如 `"0x7Ex"` 只匹配 0x7E0–0x7EF）。
  - `type`：`11`（标准帧）或 `29`（扩展帧）。
  - `dlc`：数据长度 0–8，一项或一个列表；每项可以是数字、`"8"`、`"0-4"` 或 `{from, to}`。
- **加载时检查：** 规则在脚本加载时解析、预计算一次。写法不合法（未知的键或字段、ID 超过 29 位、`type: 11` 却写了不可能是 11 位的 ID、空列表、区间颠倒、value 有 mask 以外的位等；规则条数和 id/dlc 项数不设上限，#4 7535146172）时拒绝该逻辑：本次运行以 FAULT 停止，fault 为 `loading the logic: onFrameFilter: …`。
- **只影响 onFrame：** 被筛掉的帧照常被接收（`CAN_Read`、PCAN 会话的 `health.jsonl` 等计数）、显示和记录，诊断收发不受影响；它们同样推进逻辑时钟，`onTick` 的次数和时间与不筛选时相同。
- **计数分开：** 被筛掉的帧记入 stop 记录的 `input.filtered`，不算 `dropped`、`unprocessed`，也不算 `processed`（`processed` 只算送入 `onFrame` 的帧）。`input.onFrameFilter` 记录本次实际使用的规则（规范化文本，例如 `INCLUDE [id 0x100-0x1ff & type 11 & dlc 8] | [id 0x7e8]`）。所有帧都被筛掉时 verdict 为 `INSUFFICIENT: no input frames passed the logic's onFrameFilter`。
- 不能按总线或数据内容筛选；需要时在 `onFrame` 里判断。

**随采集运行的 PCAN 输入**（PCAN-Basic 采集连接，最多一个）：

- 采集的读取者（唯一的 `CAN_Read` 调用方）把每一帧直接交给模拟的有界输入队列（`CANConnection::LiveInputSink`），不经过显示队列。显示暂停或显示队列满时，丢失的只是显示（记入 `pcan.displayDropped`），模拟输入不受影响。模拟输入队列满时丢弃的帧记入 `input.dropped`。同一采集的帧不会经显示路径再送入一次。
- 采集启动失败、出错释放（例如 BUSOFF、读取错误）或结束时，模拟会自动停止。
- 这只是 Fake PCAN 测试过的软件路径。真实设备上的被动接收、实时性能都还没有验证。
- 面板自己的 Trace 关实时输入会话（“Start Capture”按钮显示“AFM Live Input”）已由 #4 7537201658 删除。

## 定时

`onTick(ms)` 按设置 *onTick period*（`AFM/TickUs`，单位 µs）调用：默认每 1 ms，最小 1 ms（1000 µs），没有上限（#4 7536403933、7537201658；原来写死每 10 ms）。`ms` 与 `frame.t` 使用同一时钟（毫秒），周期不是整毫秒时 `ms` 带小数。逻辑可以用 `sim.setTickMs(ms)` 改本次运行的周期（下一条）；每个报文的发送周期由逻辑自己按 `ms` 决定。

- `sim.setTickMs(ms)`（#4 7537201658）：本次运行从此按 `ms` 毫秒调用 `onTick`，不改设置。最小 1 ms，小于 1 按 1；返回实际用的周期。在 `onTick` 里调用，下一个 tick 是这个 tick 加新周期；在别处（`onStart`、`onFrame`）调用，已排好的下一个 tick 跟着提前或推后同样的差值。`ms` 不是大于 0、不超过 2147483647 的数字（字符串、NaN、Infinity、0、负数）是逻辑错误，运行停止。stop 记录的 `tickUs` 是最后用的周期（µs）。

- **实时输入**：模拟线程上的计时器按单调时钟推进 tick，没有帧到达时 tick 照常进行，所以逻辑能及时发现输入中断。帧按到达顺序处理，到达时间不变。有积压时，tick 只推进到已处理帧的到达时间；积压全部处理完（输入队列为空）后，才推进到当前时间。所以逻辑不会收到早于已执行 tick 的帧，模拟线程一时繁忙也不会被误判为输入中断；积压造成的延迟记入 `maxLatencyMs` 和 `latencyMs`。Stop 后不再有 tick。
- **回放**：按帧时间推进，只由输入帧推进，没有帧就没有 tick；按最快速度执行，不按真实时长等待。
- 两种输入下，时钟跳跃超过 1 s 时，中间的 tick 跳过不补，并计入 `tickGaps`；时钟倒退超过 1 s 时重新计时。
- 示例逻辑在输入超过 500 ms 未更新时，不再使用旧值作判断：报告输入不足，若处于 ACTIVE 则输出 `[0, 0xFF, 0xFF]` 回到 IDLE，等新输入到来后重新计时。
- 不支持：墙钟定时器、延时发送、按输出指定时间。

## 输出与状态

- `sim.output(id, data, extended)`：
  - `id` 为整数 0..0x1FFFFFFF；大于 0x7FF 时自动按扩展帧处理。
  - `data` 最多 8 个字节。
  - 参数不合法时抛出 RangeError。
  - 每次回调输出的帧数不设上限（原来 64，#4 7535146172 删掉）；输出队列满了才返回 `false` 并计数。
- `sim.flagInsufficient(reason)`：报告输入不足。默认最多 20 条（`AFM/MaxInsufficient`，见“运行参数”），重复内容只记一次。
- `sim.note(text)`：写入停止记录的说明。默认最多 50 条（`AFM/MaxNotes`）。
- `sim.setTickMs(ms)`：改本次运行的 onTick 周期，见“定时”。
- `sim.groupActive(name)`：发送组 `name` 现在开着没有，见下面的“发送组”。
- `sim.engaged()`：手动开关 **Engage** 现在按下没有（`true`/`false`），见下面的“手动开关 Engage”。

`flagInsufficient` 和 `note` 的内容各截断为 200 字。

## 发送组（#23 7803210799）

逻辑可以把自己发的东西分成几组，操作员在 Send Logic 面板 **Update AFM Logic** 旁边的 **Groups** 菜单里勾选哪几组开着。

- **声明：** 脚本顶层写一次组名列表，名字用双引号（JSON 写法），不能重复、不能是空的：

  ```js
  var sendGroups = ["Idle", "Cylinders", "Diagnostics"];   // var、let、const 都可以
  ```

  程序检查逻辑包时从脚本文字里读出这个列表（不运行脚本），所以没 Start 菜单就列得出来。写成别的样子（单引号、算出来的列表、写了两次、没写完）这个逻辑包不安装，状态行写原因，原来装的版本不变。注释里也不要再写一遍 `var sendGroups = [...]`。
- **判断：** `sim.groupActive("Cylinders")` 返回这一组现在开着（`true`）还是关着（`false`）。哪些报文、诊断请求属于哪一组，由逻辑自己在发之前问，例如：

  ```js
  function onTick(ms) {
      if (sim.groupActive("Idle") && ms - lastIdle >= 100) { sim.output(0x123, [0, 1, 2]); lastIdle = ms; }
      var cyl = sim.groupActive("Cylinders");
      if (cyl && !cylWasOn) step = 0;          // 刚打开：从头开始
      cylWasOn = cyl;
  }
  ```

  名字不在 `sendGroups` 里（例如拼错）抛 RangeError，本次运行 FAULT，fault 写 `sim.groupActive: "名字" is not a group in sendGroups`。
- **开关：** 菜单里点一下就开或关，菜单不关，可以连着点几组。正在运行时也一样：逻辑从下一次回调（`onFrame`、`onTick`、`onStop`、诊断回调）起看到新的状态。没有通知回调；要在开、关那一刻做事，像上面那样自己和上次比。
- **记住：** 关掉的组名存在设置 `AFM/GroupsOff`，下次打开程序还是这样。没关过的组（包括新版本逻辑新加的组）是开着的。没有声明 `sendGroups` 的逻辑，按钮写 *No groups in this logic*，逻辑整个照旧运行。
- **一次运行用开始时装的那个逻辑的组：** 运行中更新了逻辑，菜单仍列正在运行的逻辑的组，停了以后换成新装的。
- **检查：** 脚本载入后，逻辑自己的 `sendGroups` 必须和从文字里读出的列表一样（例如只写在注释里、载入时又 `push` 了），不一样就 FAULT，fault 以 `loading the logic: sendGroups:` 开头。
- **记录：** start 记录的 `groups.declared`、`groups.on` 是声明的组和开始时开着的组；stop 记录的 `groups.on` 是结束时开着的组，`groups.changes` 是运行中每次改动（`ms` 是本次运行的时钟，`on` 是改后开着的组）。没有声明组的逻辑不写这一段。

### 手动开关 Engage（#23 7804476605）

有的组开始采集就运行，有的组要等操作的人按了开关才运行。

- **声明：** 等开关的组写在 `engageGroups` 里，每一个都必须也在 `sendGroups` 里。写法和 `sendGroups` 一样，在脚本最外层写一次：

  ```js
  var sendGroups = ["Idle", "Cylinders"];
  var engageGroups = ["Cylinders"];   // Cylinders 等 Engage；Idle 开始就运行
  ```

  写错了（单引号、写了两次、列了 `sendGroups` 里没有的组），逻辑包不装，状态行写原因，例如 `engageGroups: "Cyl" is not in sendGroups`。
- **按钮：** Groups 下面的 **Engage**，可以按下、弹起。
  - 只在逻辑运行中、而且这个逻辑声明了 `engageGroups` 时才能按。
  - 每次开始运行都是弹起的。按下时按钮写 *Engaged*。
- **判断：** `engageGroups` 里的组，要菜单里勾着，**并且** Engage 按下，`sim.groupActive` 才返回 `true`；不在里面的组和以前一样，只看菜单。逻辑代码不用为开关改。要直接知道开关状态，用 `sim.engaged()`。和菜单一样，逻辑从下一次回调起看到变化。
- **菜单：** 等开关的组后面写 *(waits for Engage)*。
- **检查：** 和 `sendGroups` 一样，逻辑自己的 `engageGroups` 必须和文字里读出的一样，不一样就 FAULT，fault 以 `loading the logic: engageGroups:` 开头。
- **记录：**
  - start 记录的 `groups` 多两项：`engage` 是等开关的组，`engaged` 是开始时的开关（总是 `false`）。
  - stop 记录的 `groups.engaged` 是结束时的开关。
  - `groups.changes` 每按一次、弹一次都记一条，`on` 是改后实际开着的组，`engaged` 是开关状态。
  - 发送会话的 session.json `send_logic_groups` 也一样，每条都有 `engaged`（`docs/session-metadata.md`）。

输出去向取决于运行方式，Start 时确定，运行中连接变化会自动停止：

| 模式（记录的 `mode`） | 运行方式 | 输出 |
|---|---|---|
| REPLAY（`bench-offline`） | 开发入口的 Start | 只计数，不发送 |
| WITH TRACE CAPTURE（`shadow`，沿用旧名） | 主窗口的 Trace Capture，逻辑随采集运行 | 只计数，从不发送 |
| SEND SESSION（`send-session`） | PCAN 发送会话在运行（见下一节） | 交给该会话，由会话的规则决定发送 |

- 只发送逻辑用 `sim.output` 要求的帧，每帧一次，按顺序；输入帧本身从不转发。
- 只计数的模式下，输出在模拟线程上计数，不交给界面线程。
- 发送会话下，输出先进入有界队列（默认 4096 帧，可调，至少 16，见下面的“运行参数”），界面线程取出交给会话。界面繁忙导致队列满时，超出的帧计入 `queueDropped`；Stop 时队列里尚未交出的帧计入 `notSent`。
- 每次运行都满足：`produced = sent + sendFailed + notSent + queueDropped`，没有不计数的丢失。

回放和随采集运行的逻辑都不能向 PCAN 发送；只有 PCAN 发送会话（`docs/pcan-send-session.md`）会发出逻辑的输出。CAN FD、远程帧和多通道发送不在此接口范围。#4 7537201658 删除了 BENCH（虚拟总线，经 Qt virtualcan 发送）和 ACTIVE PCAN 隔离台架（逻辑直接 `CAN_Write`、`pcan-write-timeout` 记录），以及设置 *Bench CAN_Write timeout*（`AFM/BenchWriteTimeoutMs`）。

## 诊断协议接口（isotp / uds，#4 7528165437）

逻辑可以用 SavvyCAN 原有脚本接口的名字和参数发 ISO-TP / UDS 诊断请求。分帧、组帧、流控（FC）和诊断记录都由程序里现有的 C++ ISO-TP、UDS 处理器完成，JS 不用自己拼帧。原始 CAN 接口（`onFrame`、`sim.output`）不变。

**只在 PCAN 发送会话里发送：** 只有发送会话在运行时（主窗口勾着 **Send frames**（默认勾上）按 **Start**，#4 7534909702），逻辑才进入 `send-session` 模式，请求才发到该会话；同一次 Start 先启动会话（Trace 开、TRC 照常持续存盘），会话跑起来后自动在它上面启动逻辑，**Stop** 先停逻辑再停会话。不勾 Send frames：只采集（只听），逻辑随采集被动运行、不发送。没有模式选择和确认。每一帧（含 FC 和连续帧）都像 Frame Sender 那样交给会话，会话发任何合法的 Classic CAN 数据帧（`isolated-bench` 准入；UNKNOWN 关闭会话且不重发）。其他模式（回放、随采集运行）下，每个发送请求都回 `onDiagResult` `refused`（`detail` 以 "no PCAN send session" 开头），不建处理器、不收、不发 FC，被动采集行为不变。

### 函数（冻结的全局对象 `isotp`、`uds`）

| 函数 | 参数 | 返回 |
|---|---|---|
| `isotp.setFilter(id, mask, bus)` | 收 `(帧ID & mask) == id` 且在 `bus` 上的 ISO-TP 消息 | `true`；超预算 `false` |
| `isotp.clearFilters()` | 清除 isotp 的过滤 | 同上 |
| `isotp.setPaddingByte(byte)` | 单帧/连续帧的填充字节，默认 0xAA | 同上 |
| `isotp.setRxCallback(fn)` | 收到消息时调用 `fn`；`null` 恢复默认 `gotISOTPMessage` | 无 |
| `isotp.sendISOTP(bus, id, length, data)` | 发 `data` 的前 `length` 个字节（1..4095）作为一条 ISO-TP 消息 | 请求号（整数 ≥ 1）；超预算 `false` |
| `uds.setFilter(id, mask, bus)` / `uds.clearFilters()` | 同 isotp，只管 UDS 回调 | 同上 |
| `uds.setRxCallback(fn)` | 默认 `gotUDSMessage` | 无 |
| `uds.sendUDS(bus, id, service, subFuncLength, subFunc, length, data)` | 发 `service`（0..255）+ `subFunc` 的 `subFuncLength`（0..4）个字节（大端）+ `data` 的前 `length`（0..4095）个字节；`length` 为 0 时 `data` 可省略 | 同 sendISOTP |

- `bus` 是全局总线号，和 `onFrame` 里 `frame.bus` 一样；不在发送会话上的总线 → `refused`。
- `id` 大于 0x7FF 时按扩展帧发。参数不合法时抛 RangeError（`setRxCallback` 的参数不是函数或 `null` 时抛 TypeError），和 `sim.output` 一样会让本次运行 FAULT。
- 预算：每次回调里 `sim.output` 和 isotp/uds 调用的个数不设上限（原来合计 64，#4 7535146172 删掉）。
- 一次回调里的 isotp/uds 调用按调用顺序执行，在本次回调的 `sim.output` 帧之后。
- 和原 SavvyCAN 的差别：`sendISOTP` / `sendUDS` 返回请求号而不是状态字符串，发送结果和超时异步经 `onDiagResult` 给出；回调多一个参数 `info`。

### 回调（全局函数，都可以不定义）

- `gotISOTPMessage(bus, id, length, data, info)`：符合 isotp 过滤的完整 ISO-TP 消息（多帧已组好）。`data` 是整个负载。
- `gotUDSMessage(bus, id, service, subFunc, length, data, info)`：符合 uds 过滤的消息。`service` 是回答的服务字节（肯定回答为请求服务 + 0x40；否定回答 `7F xx NRC` 时为被拒的服务 `xx`，`subFunc` 为 NRC）；`data` 是整个 ISO-TP 负载（服务字节在最前，和原 SavvyCAN 相同）。
- `info = {request, attribution}`：`attribution` 为 `"matched"`、`"uncertain"` 或 `"unrelated"`。
  - `"matched"`：总线、ID 对、服务、时间都对得上本次运行的请求，肯定回答回显的请求参数也对得上（OBD-II 的 PID/TID/MID/InfoType，UDS 的子功能、DID、例程 ID；#4 7533156359 第 1 项），而且不会是之前还在响应窗口里的请求的回答。`request` 是它的请求号。
  - `"uncertain"`：可能是本次运行某个请求的回答，但不能确定，`request` 为 0。例如：ID 对不是已知的诊断地址对；回答太短，看不到回显的参数；之前被新请求替换、还在窗口里的请求也对得上（同一请求发了两次，或者否定回答只回显服务）。
  - `"unrelated"`：`request` 为 0。
- `onDiagResult(r)`：
  - 发送结果 `r = {request, protocol: "isotp"|"uds", event: "send", state, detail}`。`state` 为 `"queued"`（已进会话队列）、`"accepted"`（驱动接受）、`"refused"`（会话、处理器拒绝，或没有发送会话）、`"failed"`、`"not sent"`、`"UNKNOWN"`、`"late accepted"`、`"late failed"`。每个请求先来一次（通常 `queued` 或 `refused`），`queued` 的随后再来最终状态。多帧请求的状态是首帧的。之后传输中止时再来一次，`detail` 以 "ISO-TP transfer aborted" 开头，剩下的帧不发，这个请求不再等回答：
    - 有连续帧被会话拒绝时，`state` 为 `refused`。
    - 对方 1000 ms（ISO 15765-2 的 N_Bs；默认值，`Diagnostics/IsoTpFlowControlMs` 可调）内没回流控（FC）、回了溢出或无效的流控时，`state` 为 `failed`（#4 7533156359 第 3 项；原 SavvyCAN 等 200 ms 后照发）。流控帧在回答 ID 上，发多帧请求时 isotp 或 uds 的过滤要包含回答 ID。
    - 流控说等待时，再等最多同样的时间（默认 1000 ms）。
    - 上一个多帧请求还没发完就发下一个请求时，上一个剩下的帧不再发；上一个请求照下面的超时规则结束。
  - 超时 `r = {request, protocol, event: "timeout", detail}`：响应窗口（默认 5000 ms，可调，至少 50 ms，从驱动接受请求或调用 UNKNOWN 时算起，在发送队列里等的时间不算；ECU 回 `7F xx 78` 时顺延；#4 7533156359 第 2 项）内没有 matched 回答，或者回答前就发了下一个请求（同一时间只有最后一个请求等回答）。
    - 重发（#17）：请求有驱动的 echo（已确认发上总线）而窗口内没有回答时，立即重发同一请求，总共最多 *Diagnostic attempts* 次（Settings「Send and diagnostics」页，`Diagnostics/RequestAttempts`，默认 3，1–10，含首次）。每次重发先来一次 `send` 结果，`detail` 以 "attempt N of M (sent again: no answer to the previous one)" 开头；任何一次有回答，请求就结束；最后一次也没有回答才来 `timeout`，`detail` 为 "no answer within the response window (attempt M of M, confirmed sent on the bus)"。
    - 没有 echo 的请求不重发，`detail` 写 "no echo: not confirmed sent on the bus, not sent again"。被下一个请求替换的请求、会话已不收帧时（Stop、发送关闭）的请求也不重发。回答帧本身（如 0x7E8 的首帧、连续帧）也会进 `onFrame`：在 `onFrame` 里发请求的逻辑要先认清触发帧，否则多帧回答收到一半就发了下一个请求，前一个请求按超时结束、回答记为 unrelated。
- 回调里抛异常和其他回调一样：本次运行 FAULT 并停止。Stop 之后不再调用任何诊断回调，晚到的回答不处理、不发 FC。

### 记录

停止记录里有 `diag` 段（有诊断调用时）：`requests`、`refused`、`answered`（有 matched 最终回答的请求）、`timeouts`（给逻辑的 timeout 次数）、`resent`（#17：确认发出而没有回答后重发的次数）、`eventsDropped`（回调队列满而没送给逻辑的消息/结果）、`overflow`、`notSent`（运行的诊断已结束后才取到的请求）。请求和回答的原始字节在发送会话的诊断记录里（`docs/pcan-send-session.md`）。

### 示例：读 VIN（UDS 22 F190）

```js
var vinRequest = 0;
function onStart() { uds.setFilter(0x7E8, 0x7FF, 0); }
function onFrame(f) {
    if (!vinRequest) vinRequest = uds.sendUDS(0, 0x7E0, 0x22, 2, 0xF190, 0);
}
function gotUDSMessage(bus, id, service, subFunc, length, data, info) {
    if (info.request !== vinRequest || service !== 0x62) return;
    sim.note("VIN " + String.fromCharCode.apply(null, data.slice(3)));
}
function onDiagResult(r) {
    if (r.event === "timeout" || r.state === "refused") sim.note("VIN request " + r.request + ": " + r.event + " " + (r.state || "") + " " + r.detail);
}
```

OBD-II 也走 isotp，例如 `isotp.sendISOTP(0, 0x7DF, 2, [0x09, 0x02])`（功能寻址，窗口内每个 ECU 的回答都给 `gotISOTPMessage`）。

## 异常与停止

以下情况都会使本次运行以 FAULT 停止，原因记为 `logic fault`：

- 加载出错、未定义 `onFrame`、`onFrameFilter` 不合法；
- 任何回调抛出异常；
- 单次回调运行超过调用上限（默认 250 ms），被中断；
- 回调被中断后仍不返回，累计超过 2 × 调用上限 + 线程结束等待（默认 2 × 250 ms + 5 s = 5.5 s）。中断只能终止 JavaScript 代码，打断不了单个长时间的内置操作（例如灾难性回溯的正则匹配）。此时运行自行停止，fault 为 `a logic call did not return after it was interrupted`。

逻辑无法用 try/catch 吞掉这种中断，`onStop` 中的死循环同样会被中断。

其他停止原因：

- 用户点 Stop；
- 连接集合变化；
- 某个连接断开；
- 采集开始或采集状态 UNKNOWN；
- 随采集运行时，采集未能启动或已结束（含出错释放）。

模拟运行期间不能开始采集。采集未确认结束（包括 Trace OFF 或设备释放未确认）时不能 Start；有多个 PCAN 连接时也不能 Start。Stop 后关闭应用发送入口。

Stop 之后，只有以下两件事都确认完成，本次运行才算结束，才能再次 Start、开始采集：

1. 逻辑已停止（`onStop` 已执行或已中断），stop 记录已写入。Stop 后 2 × 调用上限 + 线程结束等待（默认 5.5 s）逻辑线程仍无应答时不再等它：按当时的计数写入 stop 记录（fault 为 `the logic did not end after Stop`，已接收而未确认送达逻辑的帧全部计入 `unprocessed`），该线程此后报告的任何结果都被忽略；
2. 模拟线程已结束。超过线程结束等待（默认 5 s）未结束时，状态显示线程尚未结束，继续等待，不会当作已空闲。

随采集运行时，采集归主窗口：逻辑停止后采集照常进行，由采集自己的 Stop 结束。原来的第 3 项（等面板自己的 PCAN 会话释放，写 `pcan-release` 记录）随该会话由 #4 7537201658 删除。


## 运行参数

在 **File → BlueV8 Settings…** 的 *Send and diagnostics* 页调（#4 7526447639、7533130257；发送会话窗口的 *Send settings (BlueV8 Settings)…* 也打开这一页）。框里空着就保留现有值（框里灰字是现在用的值、默认值和下限），只有填了的才改；按 *Save* 先检查全部填的值，有一个不是允许范围内的整数就什么都不存，不会截成别的值，空框也不会当成 0。保存后从下一次 Start（下载的两项：下一次下载）起生效；*Restore defaults* 把默认值填进框里，按 *Save* 才用。#4 7535146172 起没有上限（原来的上限是以前写死的值，已删掉）；7537201658 起维护者批了几项上限：输入、输出队列最多 1000000 帧，`sim.note`、`sim.flagInsufficient` 最多各 10000 条，超过不存。手改 QSettings 超出范围的值读取时提到下限或降到上限。调用上限填 0 表示不中断。

| 参数 | QSettings 键 | 默认 | 允许 |
|---|---|---|---|
| 调用上限（单次回调） | `AFM/CallLimitMs` | 250 ms | ≥ 0 ms（0 = 不中断） |
| 线程结束等待 | `AFM/ThreadEndMs` | 5000 ms | ≥ 100 ms |
| 输入队列 | `AFM/InputQueue` | 100000 帧 | 1000–1000000 帧 |
| 输出队列 | `AFM/OutputQueue` | 4096 帧 | 16–1000000 帧 |
| 下载空闲超时 | `AFM/DownloadIdleTimeoutS` | 30 s | ≥ 1 s |
| 下载总时限 | `AFM/DownloadDeadlineS` | 60 s | ≥ 1 s |
| isotp / uds 响应窗口 | `Diagnostics/IsoTpResponseWindowMs` | 5000 ms | ≥ 50 ms |
| isotp 等流控（N_Bs） | `Diagnostics/IsoTpFlowControlMs` | 1000 ms | ≥ 50 ms |
| `sim.note` 保留条数 | `AFM/MaxNotes` | 50 条 | 0–10000 |
| `sim.flagInsufficient` 保留条数 | `AFM/MaxInsufficient` | 20 条 | 0–10000 |
| 逻辑包最大 | `AFM/MaxPackageKiB` | 32768 KiB（32 MiB） | ≥ 1 KiB |
| 脚本最大 | `AFM/MaxScriptKiB` | 32768 KiB（32 MiB） | ≥ 1 KiB |
| onTick 周期（onTick period） | `AFM/TickUs` | 1000 µs（1 ms） | ≥ 1000 µs |

逻辑包或脚本超过上限（#4 7537201658 起默认 32 MiB）就拒收，现用的逻辑不变；`sessions.jsonl` 的 update 记录写 `rejected` 和原因，带大小和上限，例如 `Update rejected: package too large (40000 KiB; the limit is 32768 KiB, File > BlueV8 Settings)`。

tick 周期见上表（#4 7536403933 起可调，原来写死 10 ms）。单次回调不再限制输出帧数（#4 7535146172）。

## 记录

每次运行在 `<AppData>/afm-sim/sessions.jsonl` 写入一条 start 和一条 stop 记录，每次更新写一条 update 记录，不逐帧写入。start 记录的 `settings` 是这次运行实际用的运行参数：`callLimitMs`、`threadEndMs`、`inputQueue`、`outputQueue`、`tickUs`（onTick 周期），经 PCAN 发送会话运行时还有 `isotpResponseWindowMs`。stop 记录包含：

- `input`：`source`（live / replay）、`loadedFrames`、`liveFrames`、`processed`、`onFrameFilter`、`filtered`（被 onFrameFilter 筛掉、未送入 onFrame）、`dropped`（输入队列满而丢弃）、`unprocessed`（Stop 或 FAULT 时尚未处理）、`errorFrames`、`remoteFrames`、`invalidFrames`、`maxBacklog`（输入队列最大积压）、`maxLatencyMs`（实时帧从到达到处理的最大延迟）、`latencyMs`（实时帧延迟分布：`counts[i]` 为延迟大于 `bounds[i-1]`、不超过 `bounds[i]` 毫秒的帧数，最后一项为超过 1000 ms 的帧数；`bounds` 为 1、2、5、10、20、50、100、200、500、1000），以及 verdict；
- `output`：`produced`、`overflow`（原来单次回调超过 64 帧而拒绝；7535146172 起不再出现）、`queueDropped`、`sent`、`notSent`、`sendFailed`；
- `ticks`、`tickGaps`、`tickUs`（最后用的 onTick 周期，µs；#4 7537201658）、insufficient、notes、fault、逻辑版本和 SHA-256；
- 随采集运行时另有 `pcan` 段：采集的 Start 请求号，以及在模拟停止取帧那一刻、属于这次采集的计数（会话目录、显示队列丢帧、是否出错、健康摘要）。

verdict 不会把输入写成可靠：

- 没有输入时为 `INSUFFICIENT`（有帧但全部被 onFrameFilter 筛掉时另行注明）；
- 模拟输入队列满而丢帧时为 `INCOMPLETE`；
- Stop 时还有帧未处理为 `PARTIAL`；
- 只有加载帧时，注明源日志的完整性未经验证；
- 实时输入一律为 `UNKNOWN`：非 PCAN 实时输入没有丢失计数；PCAN 计数不可用、会话未启动、PCAN 报告错误、收到 CAN 错误/状态帧时写明原因；PCAN 实时输入即使没有计到丢失，也不能证明完整。显示队列丢帧不影响模拟输入，不算模拟丢帧。

## 离线测试（修改逻辑无需重新编译 EXE）

每个 `afm/examples/*.test.json` 是一组回放向量，格式如下：

```json
{"script": "x.js", "version": "1.0.0",
 "input": [[ms, "0x100", [bytes]]],
 "expect": {"outputs": [["0x200", [bytes]]], "insufficient": [], "notes": [], "ticks": 800, "fault": ""}}
```

测试 `bluev8_p1_afm` 的 `replayVectors` 用正式引擎（同一个 QJSEngine 运行时、同一套 tick 规则）回放向量，逐项断言输出、insufficient、notes 和 tick 数。向量按默认 onTick 周期（1 ms）回放，`ticks` 写的是 1 ms 时的 tick 数（#4 7536403933 起；原来按 10 ms）。`fault` 非空时，只断言 FAULT 包含该文本。示例有三组向量：`threshold-example.test.json`（正常判定）、`threshold-example-stale.test.json`（输入中断、恢复）和 `filter-example.test.json`（onFrameFilter；`expect.filtered` 为被筛掉的帧数，不写为 0）。

带发送组的逻辑照新装的程序回放：`sendGroups` 声明的组都开着（菜单里没关过），`engageGroups` 里的组关着（Engage 没按），例子见 `groups-example.js`。savvycan-cap#4：原来回放不传组，带 `sendGroups` 的逻辑载入就 FAULT。

向量在运行时读取，因此修改 `.js` 或 `.test.json` 后不需要重新编译。

- 本地运行：`bluev8_p1_afm.exe replayVectors`
- 指定其他目录：`BLUEV8_AFM_EXAMPLES=<目录> bluev8_p1_afm.exe replayVectors`
- Windows CI：Fork Build 的 TestP1 阶段已包含这项测试。

只改逻辑时，运行 `replayVectors` 即可。修改引擎或安全边界（`afm/*.cpp`、`mainwindow.cpp`）时，再运行完整的 `bluev8_p1_afm` / `bluev8_p1_afm_isolation`。

## 从测试通过到客户一键更新

1. 修改逻辑和回放向量，`replayVectors` 通过。
2. 人工审查，并取得用户批准。只发布合成、离线或台架测试逻辑，不发布未经审查的实车控制逻辑或敏感数据。
3. 签名：在维护者本地 Mac 上进行，步骤见下面的“签名、发布和换钥”。
4. 把 `afm-logic.json` 发布到更新渠道（命令见下面的“签名、发布和换钥”）。默认渠道是私有仓库 `amzzoo/savvycan-cap` 的 `main:afm-logic/afm-logic.json`（2026-12-08 起私有，#4 7523944624）。可在 SavvyCAN 设置（QSettings）的 `AFM/UpdateOwner`、`AFM/UpdateRepo`、`AFM/UpdateRef`、`AFM/UpdatePath` 改用其他渠道；无论用哪个渠道，验签规则都相同。
5. 程序每次启动时自动下载、验签一次（`AFM/UpdateOnStart`，默认开）；“Update AFM Logic”可以手动再取一次。下载用的 GitHub 凭据：先用用户手动设置的（GitHub 账号对话框里登录或粘贴的 token），没有就用本构建内置的只读 token（加密的，每台电脑第一次要输密码，见“默认凭据”），都没有就匿名访问（私有渠道会失败）。程序检查格式、SHA-256、Ed25519 签名和版本号，通过后才换用新版本；失败时保留本进程里已有的有效版本，没有有效版本就只采集。
6. 逻辑包和其中的 JS 只放在进程内存里：不写本地文件、日志或 ZIP。同一进程里多次 Start/Stop 都用这份已验证的逻辑；运行中取到的新版本从下一次 Start 起生效（记录里的 `logicVersion` 是那次运行实际用的版本）。旧版本留下的明文副本 `<AppData>/afm-sim/logic/afm-logic.json` 不再读取；启动时如果确认它是 BlueV8 逻辑包，就把它删掉（`logic` 文件夹空了一并删掉），其他文件一律不动。
7. 下载有上限：30 秒没有收到数据，或 60 秒还没下载完，就算失败，保留原来的逻辑（两个值见下面的“运行参数”，从下一次下载起生效）。下载中再点“Update AFM Logic”会重新下载，之前那次的结果不管什么时候回来都丢掉，不会盖掉新的结果（#4 7524658816）。
8. 主窗口 Start Capture 时（勾选了“Run the logic … with Trace Capture”）：
   - 本进程里没有已验签的逻辑（下载中、下载失败或还没下载）：先问是否只采集、不带逻辑；选 No 不启动。
   - 已有有效逻辑，但新版本还在下载：问“逻辑更新尚未完成，是否用当前已验签版本 vX 继续采集？”（界面是英文）。选 Yes 就固定用 vX，即使问的时候下载刚好完成；选 No 不启动。下载完成的新版本从下一次 Start 起生效（#4 7524744899）。
   - 不勾选那个选项就是只采集，不问。

### 默认凭据（#4 7523944624，#21 7745437398）

- 安装包带两样可撤销的默认凭据：只读 `amzzoo/savvycan-cap` 的 GitHub token；R2 专用的最小权限 key。**EXE 里只有密文**，没有密码、密钥和明文（维护者 2026-12-15，#21：「token是加密的 用密码解密 所以里面没有判断语句」；取代 #12 7532036517 的明文内置）。
- **加密：** `tools/ci/seal_credentials.mjs`，AES-256-GCM，密钥由 PBKDF2-HMAC-SHA256 从密码派生（60 万次，固定盐）。输出 nonce（12 字节）| tag（16）| 密文。程序端是 `r2client.cpp` 的 `BuiltInCredentials`（Windows CNG），盐和次数两边必须一致。密文公开，可以离线猜，所以密码要长、要随机；脚本拒绝 16 个字符以下的密码。
- **使用：** 每台电脑第一次需要时（启动时下载 AFM 逻辑、R2 上传或测试连接）弹窗问一次密码。解开后只把派生出的密钥存进这个 Windows 用户的凭据管理器（`BlueV8/BuiltInCredentials`），密码不存。装用同一个密码做的新版本不再问；密码换了才再问。取消不影响采集，只是没有 AFM 逻辑下载和默认 R2 key。
- **限制：** 知道密码的人，或能用一台已解锁电脑上那个 Windows 账号的人，可以取出凭据。要收回，就撤销 token 和 key，换新凭据和新密码再发新版。
- **本仓库的 Windows CI**（`fork-build.yml`）用四个仓库 Secret 生成密文，值不打印：`BLUEV8_CRED_PASSWORD`、`BLUEV8_AFM_TOKEN`、`BLUEV8_R2_ID`、`BLUEV8_R2_KEY`。密码要 16 个字符以上、随机。旧 Secret `AFM_CHANNEL_TOKEN`、`R2ID`、`R2KEY` 的值已随 installer-a3b4483 及更早的安装包以明文公开，不再用于发布；四个没齐或密码太短时，CI 用旧凭据和一次性随机密码跑通全流程，摘要标 **TEST ONLY**，那次的安装包不能发布。
- CI 每次报告两样凭据实际能访问的范围（step summary），用产品代码在 runner 上解锁一次，再检查装好的程序启动时自动下载、验签了逻辑。
- 构建时加入：`cmake -DBLUEV8_SEALED_CREDENTIALS_FILE=<脚本输出> ...`；普通构建没有默认凭据，也不问密码。没加密的文件 CMake 会拒绝。
- 用户手动设置的总是优先：GitHub 账号对话框里的 token，File → BlueV8 Settings… 里保存的 R2 key。清掉手动设置后，就回到默认凭据。凭据失效时，程序会提示，但不影响采集。
- 凭据由维护者创建和撤销：GitHub 用 fine-grained token，只授权 `amzzoo/savvycan-cap` 的 Contents: Read-only；R2 用单独的 API token，只授权采集桶（Object Read & Write）。
- 内置的 token 仅发送给 `https://api.github.com` 上的 `amzzoo/savvycan-cap`。
- Windows CI 的 `liveChannelUpdate` 也用这个只读 token 访问私有渠道。工作流没有 pull_request 触发，外部 PR 拿不到这些 Secret。

### 管理员手动配置可信公钥

在受控维护端设置 `AFM/DeveloperControls=true`，启动 SavvyCAN 后在 AFM 面板点 **AFM Signing Key…**。输入签名时使用的 Key ID 和 64 个十六进制字符的 Ed25519 公钥，保存并确认后重启。手动设置生效时仅信任这对 Key ID 和公钥。清空两项、确认并重启后恢复内置公钥。无效配置会拒绝加载逻辑，采集仍可运行。远端包和 JS 无权修改该设置。

### 签名、发布和换钥

发布逻辑包或换钥之前先读本节（AGENTS.md 有指向这里的指引）。私钥内容不写进本仓库或任何文档。

**密钥**（内置可信公钥见 `AfmLogic::builtInKeys()`）：

| 编号 | 公钥（Ed25519，hex） | 私钥保管位置 | 状态 |
|---|---|---|---|
| `bluev8-afm-2` | `653c7186b3c2abbdb1eee71f65c35289ac9288fe5947a6749fce5489b376b85c` | 维护者本地 Mac：`~/.bluev8-keys/bluev8-afm-2.key`（2026-12-08 由维护者生成，#4 7523653633） | 当前签名用 |
| `bluev8-afm-1` | `4484475e2aae8235a1c4252f77dfb166ba20442e37414d93fb1a9cb224d2a6f3` | 维护者旧 Windows 机器：`%USERPROFILE%\.bluev8-keys\bluev8-afm-1.key`（2026-12-06 由 Claude Code 生成），只作迁移备份 | 过渡兼容，按下面流程退役 |

私钥只在维护者本地 Mac 上。不进本仓库、`savvycan-cap`、AWS、Windows、CI 或聊天；任何会话都不生成别的密钥，也不索取私钥。私钥文件是一行 64 位 hex 种子，就是 `afm_logic_sign.py keygen` 写出的格式。

**签名工具**：Mac 上用 `~/.bluev8-keys/afm_logic_sign.py`，它就是本仓库的 `tools/afm_logic_sign.py`，纯 Python 标准库，不依赖第三方包。获取或更新方法：

```
curl -fsSL https://raw.githubusercontent.com/amzzoo/SavvyCAN-BlueV8/main/tools/afm_logic_sign.py -o ~/.bluev8-keys/afm_logic_sign.py
python3 ~/.bluev8-keys/afm_logic_sign.py selftest
```

**签名、验签、发布**（在本仓库 main 的工作副本根目录执行；`X.Y.Z` 必须高于渠道上的现有版本，脚本是 `afm/examples` 或私有仓库 `amzzoo/savvycan-cap` 的 `afm-logic/` 中已审查、带回放向量的逻辑；后者先下载到本机再签，例如 `gh api repos/amzzoo/savvycan-cap/contents/afm-logic/<文件> -H "Accept: application/vnd.github.raw" > /tmp/<文件>`，用 `shasum -a 256` 核对 SHA-256）：

```
python3 ~/.bluev8-keys/afm_logic_sign.py sign --key ~/.bluev8-keys/bluev8-afm-2.key --key-id bluev8-afm-2 --version X.Y.Z --script afm/examples/threshold-example.js --out /tmp/afm-logic.json
python3 ~/.bluev8-keys/afm_logic_sign.py verify --package /tmp/afm-logic.json --key-id bluev8-afm-2 --public 653c7186b3c2abbdb1eee71f65c35289ac9288fe5947a6749fce5489b376b85c
python3 -c 'import base64,json,sys; json.dump({"message":"AFM logic vX.Y.Z (bluev8-afm-2)","content":base64.b64encode(open("/tmp/afm-logic.json","rb").read()).decode(),"sha":sys.argv[1]},open("/tmp/put.json","w"))' "$(gh api repos/amzzoo/savvycan-cap/contents/afm-logic/afm-logic.json --jq .sha)"
gh api -X PUT repos/amzzoo/savvycan-cap/contents/afm-logic/afm-logic.json --input /tmp/put.json --jq .commit.sha
```

发布后在本仓库 main 上手动运行 Windows CI（`gh workflow run fork-build.yml --ref main`）。其中 `liveChannelUpdate` 会从渠道下载这个包，用内置公钥验签，并检查格式和脚本 SHA-256（不运行脚本，见下面“公开 CI”一段）。

发布的请求体从文件读（`--input`），不把 base64 后的包放在命令行上：macOS 一条命令的参数和环境变量合计不能超过 1 MiB（`ARG_MAX`），包大约超过 750 KB 时，原来的 `-f content="$(base64 -i …)"` 写法会报 `argument list too long`（savvycan-cap#4 7813321738：GM 逻辑 v1.9.0 的包约 970 KB）。

**换钥流程**（当前：`bluev8-afm-1` → `bluev8-afm-2`）：

1. 把新公钥加进 `builtInKeys()`，同时保留旧公钥，然后合并 main（本步，#4 7523653633）。这时用两把钥签的包都能安装。
2. 包含新公钥的客户端构建发给用户，并确认能用。在这之前，渠道上的包仍然用旧钥签，免得已安装的旧客户端更新中断。
3. 维护者在 Mac 上用新钥签名、发布一个更高的版本（命令见上），CI 的 `liveChannelUpdate` 通过。
4. 新包和新客户端都验证过以后，从 `builtInKeys()` 删除旧公钥，表格里改成“已退役”，再发新客户端。旧 Windows 私钥由维护者按已批准的计划处理。

**已发布**：`amzzoo/savvycan-cap` 的 `main:afm-logic/afm-logic.json`，内容是 `examples/threshold-example.js` v1.1.0（输入中断时不用旧值），用 `bluev8-afm-1` 签名，脚本 SHA-256 为 `8ef2fe8a…aa5d55`。此前为 v1.0.0（`b131cd11…f397ba`）。

以后修改逻辑只需重新签名并发布，不需要重新编译。只有换钥时才改 `builtInKeys()`，然后重新编译。

### 一键更新的自动验证

`bluev8_p1_afm` 的 `liveChannelUpdate` 使用程序的更新流程：

1. 用 CI 的只读 token（仓库 Secret `AFM_CHANNEL_TOKEN`，当作用户手动设置的 token）从私有渠道下载，不用点按钮，程序启动时自动下载。GitHub Actions 只把这个 Secret 交给 TestP1 步骤里的 AFM 测试；它需要 `amzzoo/savvycan-cap` 的 Contents 只读权限。
2. 用内置公钥验签，安装；
3. 检查装上的包：签名密钥是内置的、格式有效、脚本的 SHA-256 与包里记的一致；不运行它，也不显示内容；
4. 模拟再次启动程序：重新下载并验签，本地磁盘上不留逻辑文件。

这项测试需要联网，只在 `BLUEV8_AFM_LIVE_CHANNEL=1` 时运行；Windows CI 设置了这个变量，并把它列为必须通过的项目。

公开 CI 只验证采集软件能取到、验证并装上私有渠道里的包（#4 7524826583），不要求包里的脚本是 `afm/examples` 中的某一个，也不在公开 CI 里运行或输出业务逻辑。JS 引擎由 `afm/examples` 里固定的公开脚本和它们的 `.test.json` 输入/输出向量验证（`replayVectors`）。私有业务逻辑和它专用的功能测试，在私有仓库发布前独立验证；以后只更新签名逻辑包时，不需要重新编译采集软件。
