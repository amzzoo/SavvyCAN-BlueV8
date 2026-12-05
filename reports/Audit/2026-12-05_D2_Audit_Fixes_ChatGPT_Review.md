# D2 审计修复增量复核（ChatGPT，2026-12-05）

- 审查人：ChatGPT 浏览器会话，实际会话 ID UNKNOWN，无子代理。
- 审查基线：`e1baad8cab46c3ba3130cf6c07d7119e276e3d59` → `03b0d634112a13580a2bf90c97345b3a97cd8126`（`codex/d2-windows-claude-audit-fixes-20261205`，4 个新增提交）。
- 用户授权：提交本次独立复核发现；仅新增本报告，不修改生产源码、测试、主工作区 Checkpoint，不触发 CI。

## 新发现 P2：后端错误提示新增 GUI → Reader 的阻塞依赖

**源码事实**：`mainwindow.cpp:62–73` 的无 context QObject::connect lambda 在信号发射线程同步获取 `CaptureErrorSlot::mutex`；`mainwindow.cpp:153–157` 中 GUI 持同一锁进行翻译、字符串格式化与拼接。启动新会话时 GUI 亦获取该锁清空辅助状态。Reader 的 `fail()`、最终排空上限路径等同步发射 `CANConnection::error`（`connections/pcanbasicconnection.cpp:512–521,1011–1030`）。因此代码注释中“a stalled GUI never blocks the emitter”这一保证不成立。

**触发与影响**：GUI 在持锁时被调度暂停或阻塞，同时 Reader 发出错误，会等待 GUI 释放锁；正常情况下持锁很短，风险较低。若等待过长，可能延迟 CAN_Read，进而影响依赖读取的原生 Trace；没有实际丢帧证据，不升级为 P0/P1。此风险与此前解除 GUI 对接收线程依赖的目标冲突。

**最小修复建议**：先将 GUI 锁内操作限制为复制 text/count，解锁后格式化。若要求辅助错误提示绝不阻塞 Reader，发射线程采用非阻塞获取锁或等效最小机制；竞争失败可以跳过辅助最新错误文本更新，但原有异常锁存、Health 计数与诊断证据不得被跳过；辅助计数须明确其语义，不冒称记录了全部错误。不要重构接收或存储架构。

**最低成本验证**：复用 `unit_tests/p1/tst_logging.cpp:704` 的 `captureNonFatalFailureHeadline`，增加最近后端错误可见性断言；如改为非阻塞路径，定向验证 GUI 持有辅助锁时 Reader 发射错误仍能继续，且原有异常锁存不丢失。不需要新一轮全面回归审计。现有该用例没有验证最近后端错误文字，也没有覆盖上述竞争路径。

源码链接：[错误槽](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/03b0d634112a13580a2bf90c97345b3a97cd8126/mainwindow.cpp#L69)、[GUI 读取](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/03b0d634112a13580a2bf90c97345b3a97cd8126/mainwindow.cpp#L153)。

## 复核结论与停止点

最终排空 4096 次读取上限异常锁存、存盘可疑首行显示、非致命异常后继续采集状态及新增 CTest 注册的主逻辑未发现新的 P0/P1 阻塞缺陷。已核对 Windows CI [Run 47464888444](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47464888444/job/145499125723) 成功，正式应用构建、D2 Fake/原生 DLL smoke、D1、P1 集成与隔离、二进制哈希记录步骤均成功；未下载完整原始测试输出，未独立重跑测试。原生 PCAN/TRC 硬件验证仍 UNKNOWN，软件 CI 不替代实车前台架验收。

建议只做上述局部处理，避免新一轮全量审计。Windows 睡眠、低帧率存盘误报等此前 Fable 已记录的事项不重复立项。此次未修改生产代码、未运行测试或触发 CI。
