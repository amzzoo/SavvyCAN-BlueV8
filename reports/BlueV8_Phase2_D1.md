# BlueV8 Phase 2 D1 第一批最小修复

状态：本批实现、独立 C++ 回归与范围复核完成，提交用户复核后停止。真实 Qt 集成测试仍未执行；不进入 D2/D3。日期：2026-11-06。

本报告中的 [FACT] 指已读取的源码、保存的版本证据或实际执行结果；[INFERENCE] 指基于这些证据的工程推断；[UNKNOWN] 指尚未获得验证结果。替身测试不构成 Qt、Windows、PCAN 或车辆验证。

## 1. 版本与恢复基线

- [FACT] 以用户指定的上游 commit `b085b6f6379f69052a66c6e2d2db6f6cd46af249` 为内容基准；D0 已将本地 415 个项目文件的内容及执行位与该 commit 全部核对，tree 为 `0dbf466f2a11e1c701da683a9fbf13aaa78e641d`。证据：[D0 上游比较](BlueV8_D0_Upstream_Comparison.json)。本轮无本地 `.git`，没有本地 HEAD/ahead-behind 结论，也未运行 Git。
- [FACT] 修改前再次比对 D0 清单，并在独占新建目录 [D1_baseline_b085b6f6379f](D1_baseline_b085b6f6379f/README.md) 保存完整 415 文件源码/资源副本；未覆盖 Phase 1/D0 或用户原始备份。创建时间与逐文件 SHA-256、权限位见 [manifest.json](D1_baseline_b085b6f6379f/manifest.json)。规范内容清单摘要为 `a3bf362744c751bfefe8b6bfe9414dbc6d3c8d91d29a1f8ac270c0f32b6215d8`。
- [FACT] 收尾逐文件验证副本：415/415 哈希与权限位仍一致。原 415 文件仅下列 7 个生产文件变化，其余 408 个内容和权限均未变；新增 7 个测试文件，无源文件删除。详细起止哈希、文件清单、成果哈希见 [D1 完整性记录](BlueV8_D1_Integrity.json)。统计排除 reports/、Git 内部文件、Finder 元数据；不将 Phase 1 含元数据的 416 口径混入本次。
- 恢复方法：先校验上述副本清单，再比较当前文件与 D1 最终哈希；仅在确定没有后续用户修改时恢复相应文件。恢复路径和注意事项见备份 README。本轮未执行恢复、提交或历史变更。

## 2. 连接上下移：事实、修复与证据边界

[FACT] 原 `ConnectionWindow::moveConnUp()` / `moveConnDown()` 使用两次 `CANConnectionModel::replace()` 交换已拥有的指针。基线位置：`reports/D1_baseline_b085b6f6379f/source/connections/connectionwindow.cpp:825`、`:838`；model replace `connections/canconnectionmodel.cpp:146`；manager replace `connections/canconmanager.cpp:87`。manager 的相关逻辑是先取得 original、替换列表项及清理/重建状态映射，然后 **delete original**。这是 SavvyCAN 自己的显式销毁逻辑，不能归因于 QList::replace 自动删除 QObject。

[INFERENCE] 若两次调用都正常返回、期间无重入修改列表，则对原 `[A,B]` 的上移会先形成 `[B,B]` 并删除 A，再形成 `[B,A]` 并删除 B，最终持有两个悬空指针。实际 Qt 的模型复位会发出信号，观察者可能在中间状态访问对象并更早出错，故不宣称真实 Qt 每次都会走到相同终态。

[FACT] 新 `CANConManager::moveConnection()`（`connections/canconmanager.cpp:98`）验证两个索引后调用 `mConns.move(from,to)`，不调用 replace/delete/start/stop，不修改以指针为键的计数映射。新 `CANConnectionModel::moveConnection()`（`connections/canconnectionmodel.cpp:155`）对有效移动仅做一对 beginResetModel/endResetModel；无效索引返回 false，同位移动直接返回 true，不复位。

[FACT] 两个 UI 槽（`connections/connectionwindow.cpp:825`、`:834`）现在调用上述移动方法，成功后选择新行。下移增加 `selIdx >= 0`，避免无选中行进入移动。合法的相邻换位结果和依次按连接累计的全局 Bus 编号规则保持原有设计。

[FACT/官方文档] QList::move 对列表元素执行位置移动，要求 from/to 在界内；本次元素类型为原始指针。文档：[QList::move](https://doc.qt.io/qt-6/qlist.html#move)。[INFERENCE] 结合新增方法不做 QObject 父子关系操作和不显式删除对象，可推导排序应保留 QObject 及线程归属。此结论的本地运行证据仍局限于替身：**真实 Qt QObject 生命周期/模型信号及完整窗口运行效果为 [UNKNOWN]**。

[FACT/独立 C++] 基线原函数体在测试替身中触发 ASan heap-use-after-free；修复后上下移、边界、状态映射保留、复位配对和每个对象恰好析构一次均通过。并保留测试确认“真正替换连接”时原 replace 的销毁行为没有被取消。没有把该替身结果升级为完整 Qt 集成通过。

## 3. LFQueue 与发送回显

[FACT] `utils/lfqueue.h` 仍使用原来的 SPSC 双索引和 QAtomicInt acquire/release API，方法签名及有效容量 `N-1` 不变；未换队列、未增加锁或第三方依赖。

| 位置（修改后） | 修改及目的 |
|---|---|
| `LFQueue::LFQueue`，`utils/lfqueue.h:17` | 显式清零索引，建立空队列状态。 |
| `LFQueue::setSize`，`:22` | 非负调整时清零旧容量和索引；0 禁用，1 仍为零有效容量，负值返回 false 并保留原队列。只支持生产者/消费者均已停止时调用。 |
| `LFQueue::get/peek`，`:48`、`:72` | 无存储或容量小于 2 时返回 nullptr，避免无效访问及模零。 |
| `LFQueue::queue`，`:56` | 禁用状态直接返回；满队列在 Debug/非 Debug 构建都返回，不推进写索引。保留原 Debug 诊断。 |
| `LFQueue::dequeue`，`:80` | 禁用或空队列不推进读索引；保留原 Debug 诊断。 |
| `CANConnection::sendFrame`，`connections/canconnection.cpp:180`（赋值/提交在 194–199 行） | 仅成功 get 并赋值后提交回显；满队列时继续调用 piSendFrame，并原样返回其结果。 |

[FACT] 原 sendFrame 只有写槽赋值受 nullptr 判断保护，queue() 无条件执行。原 LFQueue::queue() 即使在 Debug 检测到满，也仅打印而继续推进。满队列写索引可能追上读索引，使未读帧看起来全部消失；基线回归实际复现该逻辑失败。

[FACT] 复查 connections/ 内全部 12 个 `.queue()` 调用点，其余生产者已有 get 成功后提交的条件保护；本次修复的是基础发送路径的遗漏。满队列检查本身不是 get/commit 预约协议：若 get 失败后消费者释放位置，无条件 queue 仍可能提交未写槽。因此 `send_full` 另外通过测试专用队列外观，在 get 返回 nullptr 前插入一次受控消费，验证发送函数本身没有再提交。该交错是 C++ 测试注入，不是 Qt 调度验证。

[FACT] 本轮没有改变成功发送/发送失败的既有回显语义：底层发送失败时已写入的尝试回显仍保留；满队列不会阻止底层发送，只会缺少该次本地回显。本批不新增 Overrun 计数、Health Log、发送权限控制或硬件后端。

## 4. 修改文件清单

生产代码共 7 文件，差异共增加 57 行、删除 21 行；可直接审阅 [完整代码与测试补丁](BlueV8_D1_Changes.patch)。根 CMakeLists.txt、SavvyCAN.pro、日志/时间戳/PCAN 后端及原有测试均未修改。

| 文件 | 修改理由 |
|---|---|
| `connections/canconmanager.h` | 声明非销毁移动接口，注明与 add/remove/replace 相同的所属线程约束。 |
| `connections/canconmanager.cpp` | 校验范围并移动列表项，保留对象和计数映射。 |
| `connections/canconnectionmodel.h` | 声明模型移动接口。 |
| `connections/canconnectionmodel.cpp` | 校验有效移动、配对模型复位。 |
| `connections/connectionwindow.cpp` | 上下移改走移动接口，拒绝无选中行下移。 |
| `connections/canconnection.cpp` | 仅在有效回显槽写入后提交，保留实际发送调用。 |
| `utils/lfqueue.h` | 满/空/禁用边界保护与停止状态调整容量后的索引复位。 |

新增测试文件共 7 个，均位于 `unit_tests/d1/`：

| 文件 | 用途 |
|---|---|
| `standalone.cpp` | 14 项真实 C++ 断言、对象析构检查、百万次 SPSC、受控 get 失败后消费交错。 |
| `standalone_shims/QObject` | 明确标注的 std::atomic QAtomicInt 替身；不验证 Qt 实现。 |
| `standalone_shims/QDebug` | 测试日志空接收器，支持 QT_DEBUG 分支编译。 |
| `run_standalone.py` | 编译/逐进程运行/超时保护，提取真实方法体并记录哈希与原始输出。Python 仅编排 C++ 测试，不是 Python 语义模拟。 |
| `CMakeLists.txt` | 隔离的真实 Qt 测试目标、AUTOMOC、独立 sanitizer 开关；不接入或修改主构建。 |
| `tst_d1_qt.cpp` | 9 项真实 Qt 回归的测试源；当前尚未编译/执行。 |
| `README.md` | 可复现命令、测试边界和使用约束。 |

## 5. 已执行的 C++ 回归

环境：[Apple clang 14 / x86_64 macOS 与依赖检查](BlueV8_D1_Environment.json)。正式运行命令：

```sh
python3 unit_tests/d1/run_standalone.py --baseline reports/D1_baseline_b085b6f6379f/source
```

编译使用 C++17、`-O1 -g -pthread`，构建文件只在临时目录。每项运行有超时；测试断言在优化构建仍有效。正式完整结果：[BlueV8_D1_Test_Results.json](BlueV8_D1_Test_Results.json)，包含编译命令、编译器、源方法体/文件/队列头哈希、退出码、stdout/stderr 及耗时。

| 修复版构建 | 不重复用例数 | 实际运行 | 结果 |
|---|---:|---:|---|
| ASan + UBSan | 14 | 14 | 全部 exit 0，无 stderr/sanitizer 报告 |
| ASan + UBSan，QT_DEBUG | 同一 14 | 14 | 全部 exit 0，无 stderr/sanitizer 报告；日志实现是替身 |
| TSan（独立构建） | 同一 14 | 14 | 全部 exit 0，无 stderr/sanitizer 报告 |
| 合计 | **14 个独立用例** | **42 次修复版运行** | 全部通过 |

| 用例 | 覆盖与判定（上述三个构建均执行） |
|---|---|
| queue_normal | N=4 可存 3 条，FIFO 顺序正确，排空后 nullptr。 |
| queue_full_commit | 连续 5 次满队列非法提交不改变 3 条未读内容。 |
| queue_empty_dequeue | 空队列多余消费不改变空状态，后续读写正常。 |
| queue_boundaries | 默认未分配、-1/0/1/2 容量、满/空操作安全。 |
| queue_resize_stopped | 停止状态有未读项时调整容量、禁用再启用、负值不破坏已有内容。 |
| queue_wraparound | N=7 共 1000 轮填满/非法提交/排空，6000 条保持顺序。 |
| queue_spsc | 两个真实 std::thread，100 万整数交换，FIFO/内容/结束空状态及超时检查；原子是 std::atomic 替身。 |
| send_full | 回显满时底层发送仍调用且结果保持；受控消费交错后不得发布未写槽。 |
| send_normal_and_failed | 正常/失败发送的返回值、底层调用次数及尝试回显兼容性。 |
| move_up_down | 三连接上下移、选择位置、状态映射、模型复位配对、最终每对象恰好析构一次。 |
| move_two_connections | 两连接互换再恢复，排序时不析构，最终各析构一次。 |
| move_ui_boundaries | 空列表、无选中行、单连接上下边界不移动、不复位。 |
| move_invalid_and_same | 负数/越界/INT_MAX 被拒，同位有效移动无复位/析构。 |
| replace_still_destroys | 真正 replace 仍销毁原对象，另两对象存活，最终三对象均恰好析构一次。 |

另用未修改基线编译 ASan/UBSan，执行 **5 个预期失败的负对照**，不是另外 5 项应用通过：

| 基线用例 | 实际观察 |
|---|---|
| queue_full_commit | exit 1，FIFO/未读帧断言失败。 |
| queue_empty_dequeue | exit 1，空状态断言失败。 |
| queue_boundaries | exit -6，UBSan division by zero，ASan FPE。 |
| send_full | exit 1，未读回显保留断言失败。 |
| move_two_connections | exit -6，UBSan invalid vptr 与 ASan heap-use-after-free。 |

负对照有外部 symbolizer 启动警告，不能宣称完整符号化堆栈；原始 sanitizer 诊断与提取方法的路径/行号/哈希均已保留。总口径为 **42 次修复版运行 + 5 次基线预期失败 = 47 次进程测试运行**。这与 Phase 1 的 48 条未来测试矩阵是不同统计集合，不应混算。`all_expectations_met=true` 表示修复版通过且负对照按预期失败。

### 测试证据的限制

[FACT] 独立目标编译实际 `utils/lfqueue.h`，并从受测生产文件逐字提取 manager/model replace、移动接口、UI 上下移和 sendFrame 方法体，不手抄这些算法。提取清单在结果 JSON。

[FACT] 独立目标不编译完整生产类；QObject/QList/QHash/模型复位/UI/QMetaObject/CommFrame 都是测试替身；CANConnection 的队列还带受控交错外观。真实 C++ 析构/堆访问/线程及 sanitizer 实际运行了，但**不等于真实 Qt 类、Qt 并发、事件循环、硬件驱动或应用整体验证**。TSan 无报告不是队列在任何调用契约下均安全的证明。

## 6. 真实 Qt 回归：已添加，未执行

[FACT] PATH 与所列常见位置未发现 Qt/CMake/ctest/qmake；检查结果详见环境 JSON，未安装或下载环境。原有全应用/Qt 测试无法构建。因此新增 Qt 目标**尚未配置、编译、链接或运行**，不能声称其编译通过。

`unit_tests/d1/CMakeLists.txt` 将完整生产 CANConnection/CANConManager/CANConnectionModel/CANBus 与真实 Qt Core/Test/SerialBus 链接，无 standalone_shims 搜索路径。测试源包含 9 项：queueNormalAndFull、queueBoundaryAndResize、queueSpsc、movePreservesQObject、moveBoundaries、replaceDeletesExactlyOnce、sendFullQueue、sendFailureAndNormal、sendFullQueueWorker。全部状态：**NOT RUN / [UNKNOWN]**。

这些测试准备验证真实 QAtomicInt + CommFrame/QByteArray、QPointer/QObject::destroyed/析构计数、模型 reset 信号以及真正 BlockingQueuedConnection 发送；使用无设备 TestConnection 子类，不调用 PCAN。测试清理器仅为夹具停止并送回线程后删除连接，不改变生产线程退出策略。完整 ConnectionWindow 不在该 Qt 目标内，真实 GUI 上下移还需手动/集成验证。

[FACT/官方文档] 现有生产构造函数 `connections/canconnection.cpp:60` 已依赖 moveToThread 的 bool 返回；Qt 6.7 前返回 void，因此隔离目标要求 Qt >=6.7。未修改主项目版本声明。证据：[QObject::moveToThread](https://doc.qt.io/qt-6/qobject.html#moveToThread)。真实 Qt 的复现命令、ASan/UBSan 与独立 TSan 构建方式见 [测试 README](../unit_tests/d1/README.md)。

## 7. 剩余风险及复核结论

| 风险/限制 | 本批状态与后续复核方法 |
|---|---|
| Qt 与完整应用未编译 | [UNKNOWN] 先在现成 Qt 环境构建/运行上述 9 项，随后验证真实窗口上下移、删除/重建连接及关闭应用；尚不能作为可发布版本。 |
| Windows/MSVC/PCAN | [HARDWARE TEST REQUIRED] Windows 应用编译、驱动/DLL、设备与车辆均未测试；模拟通过不得代替硬件证据。 |
| concurrent flush/resetTimeBasis | [FACT] `connections/canconmanager.cpp:46` 仍会 flush 已注册队列；本批没有增加生产者/消费者停止屏障。并发 flush/resize/destruction 仍不支持，需另批设计。 |
| SPSC 契约与槽指针 | [FACT] 仅支持单生产者/单消费者；调用者必须成功 get/write 后 queue，peek/read 后 dequeue。满/空保护不构成预约，不支持多生产者或重入提交。 |
| 无软件丢帧统计 | [FACT] 满队列仍可能丢弃新报文/回显，未增加计数或报警；本批修复索引损坏，不承诺无丢帧。 |
| 连接列表并发/重入 | [INFERENCE] 新移动操作沿用主线程模型约束，未加跨线程互斥；beginResetModel 发信号期间若任意观察者重入改表，需真实 Qt 试验。 |
| 原始指针与 replace 其它误用 | [FACT] manager 仍暴露可变列表；replace 仍按既有契约销毁旧对象，不支持无效索引/同一拥有对象替换。上下移已不走该路径，未全局重写所有权。 |
| Bus 重编号 | [FACT] `connections/canconmanager.cpp:119` 与 refreshConnection 仍依连接顺序累计 Bus；上下移仍会改变全局 Bus 对应关系，原有分析配置的体验需 GUI 验证。 |
| 线程关闭与阻塞发送 | [UNKNOWN] 本批未改 BlockingQueuedConnection、quit/wait、真实设备 piStop；模拟类析构通过不证明设备线程无死锁。 |
| 日志与时间戳旧风险 | [FACT] D0/Phase 1 已记录的 CSV/存盘/时钟等问题未处理，不能把 D1 两项修复解读为长期采集可靠性完成。 |

复核已检查新增接口调用点、两个 UI 槽、所有生产 queue 提交点、正常/满/空/容量边界及容量调整后的索引、真实替换路径、备份完整性及改动范围。本批不扩展为 PCAN、Writer、时间戳或安装包开发。

## 8. 交付与停止点

本批已完成：可恢复固定源码基线、7 文件最小生产修复、7 个测试支持文件、42 次修复版独立 C++ sanitizer 回归、5 项基线缺陷复现、代码补丁/完整性/进度记录。正式成果均在 reports/；测试源在 unit_tests/d1/；未写 Documents、未新建 ZIP、未运行 Git、未安装软件、未开发 D2/D3。

未完成：真实 Qt 9 项构建与运行、完整 GUI 验证、Windows/MSVC 应用编译与 PCAN 实物测试；以上均没有通过结论。建议复核本次补丁后，先安排真实 Qt 及窗口验证，再另行决定后续批次。本轮在此停止，等待用户复核。
