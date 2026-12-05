# D2 独立审查与定向复现（2026-11-07）

审查输入：C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be` → D2 `088063dcf59dd69eb66b8a736df5d846ba00f646`。Reviewer 为 GPT-6.1 Sol/xhigh，Tester 为 GPT-6.1 Sol/high。当前会话命名角色调用曾返回不可用，实际按项目 TOML 职责及显式模型参数兼容创建独立专员；未冒称命名角色解析成功。旧 Astra 审查因额度中断，未作为完成结论。

| 级别 | 缺陷与触发条件 | 证据与最小修复建议 |
|---|---|---|
| P2 | 已连接 PCAN 拒绝运行时设置时，events 写/flush 失败后仍保持 CONNECTED、Trace ON，未在该路径释放 | `connections/pcanbasicconnection.cpp:344–352`，`piSetBusSettings` 忽略 `event()` 返回。检查返回，失败调用 `release()` 并返回。本项已做真实 Qt/Fake SDK 单例复现。 |
| P2 | PCAN 初始化失败后保存请求 250k 的连接，下次恢复变成 500k | `connections/connectionwindow.cpp:778`，`saveConnections` 保存速度0；经 `loadConnections:736`、`canconfactory.cpp:39`、`pcanbasicconnection.cpp:67`、`canconnection.cpp:45` 保留 `canbus.cpp:7` 的默认500000。未配置 PCAN 应保存 `requestedBitrate()`。源码确定，未动态复现。 |
| P2 | 曾保存 PCAN 会话、启用恢复，然后使用关闭原生后端的同平台构建时空指针崩溃 | `canconfactory.cpp:41` 返回nullptr；`connectionwindow.cpp:736–738` → `canconnectionmodel.cpp:145–151` → `canconmanager.cpp:73–77` 无检查加入列表；20ms路径 `refreshCanList:160–161` → `refreshConnection:198` 解引用。恢复入口拒绝空工厂返回并提示后端不可用。源码确定，未动态复现。 |

## 本次实际执行

仅执行新单例 `PcanTest::settingsRejectionJournalFailureStopsCapture` 一次，未修改生产/仓内测试/CI；临时派生夹具位于本机忽略 runtime。macOS12.7.6/x86_64、AppleClang14、真实Qt6.8.3、ASan/UBSan、锁定官方头，SDK调用为Fake。配置/构建退出0；测试退出1。功能用例0PASS/1FAIL/0SKIP；含初始化/清理的Qt记录为2PASS/1FAIL/0SKIP。

真实诊断摘录：`capture_failure=1 connected=1 trace_status=1 uninitializes=0`。首个断言期望NOT_CONNECTED(0)，实际CONNECTED(1)；后续断言未执行，其状态来自断言前独立诊断。清理阶段可释放对象，不代表故障触发路径已停止。无sanitizer错误观察，不能据此称功能通过。

原始失败、命令/退出码、环境、输入及临时夹具差异保留在主工作区同目录的 `repro-qt.txt/xml`、`reproduction-results.json`、`reproduction-commands.jsonl`、`reproduction-inputs.json`、`reproduction-fixture.diff`。原始txt SHA256：`a2affbc148ffb9bbcded99b06ae4a5b9e3dc3a106b65335cec2015989c9b70d6`。本次Git同步仅含本摘要，不默认上传含本机绝对路径的原始日志；摘要不替代原件。

既有Windows run42349055085的PCAN76/D1 11 PASS依据输入未变而复用，本次未重跑；不覆盖以上新组合。Windows/HANDLE、真实SDK设备与Trace写盘/硬件均NOT RUN。三项未修复，D2整体仍PARTIAL，无阶段推进。
