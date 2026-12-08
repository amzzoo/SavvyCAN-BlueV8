# AFM 输入/逻辑与 PCAN 发送路径性能 Profile（issue #4 7515041492）

日期：2026-12-08　执行：Claude Code（Opus 5.5）　分支：`codex/d2-windows-claude-issue4-profile-20261208`（基于 `b0306c9`）

范围：只做测量，没有改生产代码和架构。只用离线合成帧和 Fake PCAN API，没有接硬件，没有接车，也没有在车上执行任何操作。
原始数据：`reports/Development/afm_profile_20261208/run1.json`、`run2.json`（同一程序连续跑两次，下文写成「两次的范围」）。

## 0. 结论

1. **8000 帧/s 远没到瓶颈。** 实时链路（Fake PCAN 读取 → AFM 队列 → JS onFrame）每帧耗进程 CPU 9.3–12.2 µs，整个进程占一个核的 7.4–9.8%。期间零丢帧，99.9% 以上的帧在 1 ms 内送进 onFrame。500 kbit/s 总线跑满 8 字节标准帧大约是 3,700–4,500 帧/s，8000 帧/s 是它的 1.8–2.2 倍。
2. **每帧开销主要在 C++↔JS 边界，不在逻辑本身。** 空 onFrame 时（真 worker 每帧 4.57 µs）：
   - 把帧转成 JS 对象和数组：约 48%；
   - 取回输出（collect）：约 37%；
   - 调用 onFrame：只占约 8%。
3. **C++ 预筛选确实有收益，但现在不需要。** 逻辑只关心 3 个 ID（占流量 7.5%）时，worker CPU 从 940 ms 降到 82 ms（每 20 万帧），降了 91%；筛选本身每帧只花约 5 ns。但不加筛选时也只用了一个核的 5.6–5.8%。
4. **最小优化建议（都没有实施）：** 首选 collect 快路径：逻辑这次调用什么都没产出时，不再调用 `take()`、也不再读那几个属性。预计每帧省 1.2–1.5 µs（约 30%），而且不改任何语义。预筛选只在以后流量或逻辑数明显增加时再考虑，做法见 §5。
5. **发送路径不是瓶颈。** `PcanSendSink::submit` 平均 3.3 µs。设备线程每帧（取队列、Fake `CAN_Write`、写记录）1.2 µs CPU。每秒 1000 帧时，提交到 `CAN_Write` 的 p50 是 19 µs，p99 是 43–56 µs。吞吐量的上限是设计好的限速器（每秒最多 2000 帧），不是代码。真实驱动 `CAN_Write` 的耗时本测试量不到。

已有的长测直接引用，没有重跑：Windows CI run 47683721372，8000 帧/s 连续 4000 s，32,008,064 帧零丢失，99.993% 在 1 ms 内，最大延迟 5.8 ms（#4 评论 7463423683）。

## 1. 环境与方法

| 项 | 值 |
|---|---|
| 主机 | AWS，Intel Xeon Platinum 8259CL 2.5 GHz，2 vCPU，3.8 GB 内存 |
| 系统 | Ubuntu 24.04.5，Linux 7.0.0-1018-aws |
| 工具链 | Qt 6.8.3（gcc_64），GCC 13.3，Release（-O3），Ninja |
| 工具 | `tools/profile/afm_profile.cpp`。可选目标 `bluev8_afm_profile`，由 `unit_tests/d2/CMakeLists.txt` 里的 `-DBLUEV8_AFM_PROFILE=ON` 打开，默认关闭；它不是测试，也不进 CI |
| 运行 | `bluev8_afm_profile --frames 200000 --seconds 10 --json out.json`（`--only notify,segments,replay,prefilter,live,send` 可以只跑其中几段） |
| 进程峰值内存 | 62 MB（RSS） |

**为什么不用采样 profiler：** 本机 `perf_event_paranoid=4`，又没有 sudo 和 valgrind。所以改用进程内计时：
- 墙钟用 `steady_clock`；
- CPU 用 `CLOCK_THREAD_CPUTIME_ID`，在每个线程上读它自己的值。

**分段计时怎么拿到：**
- 生产代码里没有加探针。
- 工具在一个 QJSEngine 上照 `AfmSimWorker::deliver/guarded/collect` 的步骤逐段计时。这个 QJSEngine 跑的是生产 runtime：配置时由 CMake 从 `afm/afmsimworker.cpp` 原样截出 `Bootstrap`，所以两边永远一致。
- 这份副本和真 worker 对照过（§3）：副本每帧 4.22–4.28 µs，真 worker 4.53–4.65 µs，副本解释了约 93%。剩下约 0.3 µs 是 deliver 里的类型检查、runTicks、计数和 `std::function` 包装。

**合成总线：**
- 40 个标准 ID（0x0C0–0x7E9）轮流出现，每帧 8 字节数据。
- 时间戳按 8000 帧/s 递增。
- 「感兴趣 ID」是其中 3 个，占流量 7.5%。

**逻辑脚本：**

| 名称 | 内容 |
|---|---|
| `empty` | 空的 onFrame |
| `empty+tick` | 再加一个 onTick |
| `output` | 就是 P1 sustainedLiveLoad 用的脚本：每帧调一次 `sim.output` |
| `interest` | 在 JS 里先按 ID 筛选，再解码，每 64 帧输出一次 |

**测量开销：**
- 一次 `steady_clock` 读数 24 ns。分段计时每帧读 5 次，约 0.12 µs，相对每帧 4–7 µs 小于 3%。分段之和与整段计时的差也在这个量级。
- 一次线程 CPU 时钟读数 0.67 µs。只在每段测量的开头和结尾各读一次，不进每帧循环。

## 2. 各段结果

### 2.1 接收队列（读取线程）

实时运行，8000 帧/s，每个脚本 10 s，约 8 万帧。

| 量 | 两次的范围 | 边界 |
|---|---|---|
| `AfmSimShared::offer` 每帧 | 平均 0.44–0.62 µs；最大 0.04–2.6 ms | 只计 offer 调用本身（复制帧、加锁、入队、打时间戳、必要时唤醒）。最大值是单次，2 vCPU 上被抢占很常见 |
| 读取线程每帧 CPU | 2.07–2.20 µs | 包括 Fake `CAN_Read`、`accept()`、健康计数、显示队列和 offer。offer 约占 21–30% |
| 读取线程占一个核 | 1.7–1.8% | |
| 最大积压 | 22–33 帧 | 输入队列上限 100,000 |

说明：
- Fake API 的 `CAN_Read` 基本不花时间，所以这里是 BlueV8 自己的代码，不含真实驱动。
- 显示队列在工具里没有 GUI 去消费，被丢的显示帧和模拟输入无关（与 sustainedLiveLoad 相同）。
- 注入器每 2 ms 在读取线程上补帧，然后直接调一次 `drain()`，模拟 Windows 接收事件。这是借用测试钩子 `BLUEV8_PCAN_TEST_HOOKS`；Linux 上原本只有 250 ms 一次的 monitor 轮询，不是生产路径。

### 2.2 跨线程通知

`AfmSimWorker::wake` 用的机制是 `QMetaObject::invokeMethod(lambda, Qt::QueuedConnection)`。下面是发 2 万次到一个空闲 QThread 的结果：

| 量 | 平均 | p50 | p99 |
|---|---|---|---|
| 发送方开销 | 3.76–3.88 µs | 3.8 µs | 5.2 µs |
| 从发出到对方开始执行 | 13.3–13.6 µs | 13.1 µs | 21.0–21.6 µs |

worker 正在处理时不会重复发：`mScheduled` 保证只排一次。所以每帧摊到的通知开销取决于每批有多少帧。

### 2.3 每帧的 C++→JS 转换、onFrame 调用和 collect

每个脚本 20 万帧，回放模式（不按实时节奏，帧时间轴）。单位 µs/帧。

| 脚本 | 转数组 data | 转对象 frame | onFrame 调用（含业务） | collect | 整段（副本） | 真 worker CPU |
|---|---|---|---|---|---|---|
| empty | 0.98–0.99 | 1.20–1.22 | 0.34–0.35 | 1.69–1.72 | 4.22–4.28 | 4.53–4.65 |
| output（每帧 1 个输出） | 1.02–1.03 | 1.35 | 2.03–2.14 | 2.33–2.38 | 6.79–7.15 | 7.11–7.23 |
| interest，全量输入 | 0.98 | 1.17–1.18 | 0.48 | 1.75 | 4.35–4.38 | 4.66–4.79 |

各段占比（真 worker 每帧 CPU 为 100%）：

| 段 | empty | output |
|---|---|---|
| 数组和对象转换 | 48% | 33% |
| collect | 37% | 33% |
| onFrame 调用 | 8% | 29%（`sim.output` 在 JS 里校验、复制字节） |
| 其余（deliver 检查、runTicks、计数、watchdog 时间戳） | 7% | 5% |

**collect 为什么贵：** 每次 JS 调用之后，不管产出没产出，都要：
- 调一次 `take()`，它新建 1 个对象和 3 个空数组；
- 读 6–7 个属性。

**onTick：** 帧时间轴上每 10 ms 一次。20 万帧有 2,499 次 onTick，空 onTick 每帧摊 0.08–0.16 µs，可以忽略。

**begin()（建引擎、载入 runtime 和逻辑）：** 1.2–1.4 ms，每次运行只有一次。

### 2.4 实时链路合计

8000 帧/s，每个脚本 10 s：

| 脚本 | worker 每帧 CPU | worker 占一个核 | 进程每帧 CPU | 进程占一个核 | ≤1 ms | 最大延迟 | 丢帧 | 停止时未处理 |
|---|---|---|---|---|---|---|---|---|
| output | 9.75–9.86 µs | 7.8–7.9% | 12.1–12.2 µs | 9.7–9.8% | 99.89–99.99% | 1.03–2.67 ms | 0 | 0 |
| interest | 6.96–7.22 µs | 5.6–5.8% | 9.25–9.66 µs | 7.4–7.7% | 99.97% | 1.10–1.12 ms | 0 | 0 |

计数：输入 80,016–80,055 帧，处理数等于输入数；tick 都是 1,000，间隙 0；output 的输出数等于帧数，interest 输出 93 条。

**实时比回放每帧多 2.3–2.6 µs：** 这是按批的开销，每 2 ms 一批、约 16 帧：
- 跨线程唤醒；
- `take`/`hasInput` 加锁；
- 读运行时钟、统计延迟桶；
- 每 10 ms 一次的 run clock 定时器。

合起来每批约 40 µs。在真实硬件上，接收事件把批切得更小，这部分摊到每帧会更大，但仍然在几十 µs/批的量级。

### 2.5 通用发送队列（PcanSendSink）与 Fake SDK

真实的 `PCANBasicConnection` 设备线程加上 Fake `CAN_Write`，在 IsolatedBench 模式下跑。设置：每秒最多 2000 帧，队列 4096。

| 量 | 两次的范围 |
|---|---|
| `submit()`（GUI 线程，7,000 次） | 平均 3.25–3.27 µs；p50 3.7；p99 9.4–9.6；最大 53 µs |
| 每秒 1000 帧，5 s：提交 → `CAN_Write` | p50 19.2 µs；p99 43–56 µs；最大 1.2–1.6 ms |
| 每秒 1000 帧：设备线程 CPU | 14.7–14.8 µs/帧，占一个核 1.5%。每帧单独唤醒一次设备线程，所以主要是事件循环和唤醒的开销 |
| 突发 2000 帧：设备线程 CPU | 1.22–1.23 µs/帧，这是取队列、Fake 写入、`writeFinished` 记录的纯开销 |
| 突发 2000 帧：排空 | 2.60–2.66 ms，相当于每秒 75–77 万帧；提交到写入平均约 0.6 ms，是排队时间 |
| 计数 | 提交 7,000，排队 7,000，接受 7,000；限速拒绝、队列满、失败都是 0 |

说明：
- Fake `CAN_Write` 只记一个时间戳。真实驱动加上 USB 的耗时不在这次测量范围内，要等台架。
- GUI 线程 CPU 里有工具自己的节拍循环，不能当成发送窗口的成本。

## 3. 全量输入与只含感兴趣 ID 的对照（评估 C++ 预筛选）

`interest` 脚本跑 20 万帧回放，流量相当于 25 s。

| 输入 | 送进 onFrame 的帧数 | worker CPU | 输出 | tick |
|---|---|---|---|---|
| 全量（40 个 ID） | 200,000 | 940–944 ms | 234 | 2,499 |
| 只含 3 个感兴趣 ID | 15,000 | 81–82 ms | 234 | 2,499 |
| C++ 按 ID 判断的成本（3 个 ID 的有序表二分查找） | — | 每帧 4.5–5.3 ns，20 万帧约 1 ms | — | — |

- 两种输入的业务结果完全一样（输出 234 条、tick 2,499 次），worker CPU 降了 91%。
- 实时 8000 帧/s 下估算：worker 每帧从 7.1 µs 降到约 2.8 µs，占一个核从约 5.7% 降到约 2.2%。
- 判断：收益真实存在，但当前负载下不必要。只有出现以下情况之一时才值得做：多条总线同时运行、1 Mbit/s 满载、同时跑多个逻辑，或者逻辑本身变重。

## 4. 主要瓶颈（按每帧成本排序）

1. **C++→JS 转换（2.2 µs/帧）。** 每帧新建 1 个对象和 1 个数组，设 13 个属性。这是 API 形状决定的（frame 对象和 data 数组）。改成类型化数组或复用对象会改变逻辑看到的对象，不建议现在动。
2. **collect（1.7 µs/帧，没有产出时也付）。** 见 §5 的第 1 条建议。
3. **实时按批开销（每批约 40 µs）。** 包括唤醒、加锁和定时。目前每帧摊到 2.3–2.6 µs，不需要处理。
4. **逻辑本身。** `output` 脚本约 2 µs/帧，取决于写逻辑的人。

## 5. 最小优化建议（只是建议，没有实施）

1. **collect 快路径**（首选：改动小、语义不变）。
   - runtime 维护一个「本次调用有没有产出」的标记：output、flagInsufficient、note 调用过，或 overflow 大于 0。`call()` 把它和异常描述一起返回，比如没有产出就返回 `undefined`、有产出就返回 `true`。
   - C++ 只在有产出时才调 `take()`。
   - 预计每帧省 1.2–1.5 µs，空 onFrame 时约 30%，所有逻辑都受益。
   - 要补的测试：现有的输出、溢出、标记、备注用例全部不变；再加一个「无产出调用不调 take」的计数用例。
2. **可选的 onFrame ID 订阅预筛选**（到 §3 说的条件出现时再做）。
   - 逻辑可以声明自己要哪些 ID，例如全局 `var onFrameIds = [...]`，只在 begin 时读一次；没声明就照旧把全量送进去。
   - 筛选只决定「要不要调 onFrame」，下面这些都保持不变：底层接收、AfmSimShared 队列、原始记录和健康统计、显示、诊断路径。
   - 被筛掉的帧必须照常推进 `runTicks(timeUs)`。回放时 onTick 由帧时间驱动，否则 tick 次数会变；实时模式由 run clock 驱动，本来就不受影响。
   - 计数分开：新增 `filtered`，不并入 `inputDropped`、`unprocessed` 或 `inputFrames`；停止报告同时给出「送进 onFrame 的帧数」和「被筛掉的帧数」。
   - 预计效果：只用 7.5% 流量的逻辑，worker CPU 降 90% 左右（§3）。
3. **发送路径：不建议改。** 单帧唤醒的成本（每秒 1000 帧时占 1.5% 核）远小于限速器允许的上限。

## 6. 复现

```sh
cmake -S unit_tests/d2 -B build-prof -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64 -DPCAN_BASIC_INCLUDE_DIR=<PCAN SDK Include> -DBLUEV8_AFM_PROFILE=ON
cmake --build build-prof --target bluev8_afm_profile -j1   # 3.8 GB 主机：-j1，约 10 分钟
build-prof/bluev8_afm_profile --frames 200000 --seconds 10 --json run.json
```

- 一次完整运行约 2 分钟。
- 结果是单机、单次运行的量级。2 vCPU 的虚拟机上，最大值和 p99 会受抢占影响。
- 跨平台的结论以已有的 Windows CI 长测为准。
