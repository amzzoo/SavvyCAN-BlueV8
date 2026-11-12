# BlueV8 D2 第一批实际开发

公开整理说明（2026-11-07T13:29:10+08:00）：本文中的`${PROJECT_ROOT}`和`${D1_TEST_RUN_TMP}`分别代指本机项目根与当时D1临时运行目录；只对可读报告的机器路径作匿名化，原报告写前副本及逐字命令/失败原件仍在本机保存。旧Mac报告链接中的原始附件未整批上传；本分支可直接审查D2提交，以及Windows_CI下逐项检查后的必要原始产物。最新Windows实际结果见文末，前文保留原批次时点。

日期：2026-11-07（Asia/Shanghai）。执行：Codex，具体会话 ID UNKNOWN；Context 占用 UNKNOWN。用户明确授权本批编码、实际 CMake 编译及模拟测试，并明确当前只有 Mac、没有 Windows 电脑或 PCAN-USB。

本批已实施代码并完成 Mac 编译和 Fake API 验证；**D2 未完成 Windows/实机验收，状态 PARTIAL**。没有 Commit、Push、触发 Actions 或启用自动备份。

## 基线与交付位置

- 基线：main/C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`；复用 D0/D1，不重新初始化 Git、联网核验历史或审计全部上游。
- 共享操作锁按 AGENTS 获取，负责人 Codex UNKNOWN。原工作区两份交接文档已有修改、“试试看”缺失、空文件 main 均保护。
- 隔离源码：[workspace](Development/backup-runtime/d2-20261107/workspace/)。由 Git archive C4 建立，不移动开发 HEAD、暂存区或既有测试 worktree。此目录中的旧状态文件只是归档基线；唯一有效 Checkpoint 为根 PROJECT_STATUS.md。
- 可审补丁：[BlueV8_D2_Changes.patch](BlueV8_D2_Changes.patch)，16 文件，1009 行新增、42 行删除。`git apply --check` 及 whitespace 检查通过，但**没有应用到原 Mac 生产源码目录**。
- [逐文件旧/新哈希](Test_Evidence/D2/source_manifest.json)、[完整命令/输入哈希与退出码](Test_Evidence/D2/commands.jsonl)、[结果计数](Test_Evidence/D2/results.json)、[证据哈希](Test_Evidence/D2/evidence_manifest.json)。补丁 SHA-256 `b057d316c3fd334ce885f481317be73f205a1211a9e98ce1acef7c05fcfa0cdc`。

## 实际代码与行为

1. `connections/pcanbasicconnection.h/.cpp`：继承 CANConnection，单通道 PCAN_USBBUS1、Classic CAN。官方原生头文件定义接口；Windows 通过绝对应用目录 PCANBasic.dll 路径动态加载六个 API 入口，无 Qt PeakCAN 插件、无发送/Reset API。
2. 初始化前检查通道可用，设置并回读 Listen-only，Initialize 后再次确认。失败停止；CAUTION 即使表示初始化产生不规则结果也拒绝采集，并释放已初始化资源。启用并回读 Error/Status Frame 接收配置。
3. 接收只由现有 Qt 工作线程中的一个 `CAN_Read()` 调用点消费。Windows 接收事件配合 QWinEventNotifier；每轮最多 4096 条后投递续排空，保留停止/监控机会。250 ms watchdog 检查 Trace/设备状态并补排空。Mac Fake 目标实际验证线程、队列和定时器，Windows 分支仍未编译运行。
4. 复用原 LFQueue 和 CommFrame。显示暂停/队列满时继续接收与官方 Trace，原子 `displayDroppedFrames` 累计丢弃的显示记录。连接表显示被动类型、完整性状态和显示丢帧数。没有 RawQueue、自定义 Writer、过滤、DBC 或额外分析。
5. 每次采集独立 UUID 目录，保存 events.txt；默认位于 Qt AppLocalDataLocation/captures，测试显式使用临时根目录。设置 PCAN_TRACE_LOCATION、100 MB/卷、TRACE_FILE_SEGMENTED；Classic Initialize 对应官方 TRC 1.1，接受 100 µs 文件分辨率。启用/回读并定时、停止时检查 PCAN_TRACE_STATUS。
6. 记录控制器/驱动溢出、Bus-off、设备断开、Trace 和资源释放异常；保存 UTC、单调经过时间、数值错误码及可用的健康帧原始八字节和硬件时间字段。硬件丢失条数 UNKNOWN，不把状态次数换算成丢帧数量。
7. 基础 `CANConnection::sendFrame/sendFrames` 在跨线程派发和 Tx 回显之前拒绝 PCAN_BASIC；不影响旧后端既有发送行为。故障完整性状态在会话内保持；Bus-off、断开、Trace/事件日志故障停止；普通溢出保留失败标记并继续接收。
8. 停止会做有界尾排空、关闭 Trace、注销事件和 Uninitialize，再关闭 Windows HANDLE。失败准确记 UNKNOWN；析构对失败的 Uninitialize 再尝试一次，不重启控制器。若驱动持续拒绝释放，资源释放仍 UNKNOWN，不声称成功。
9. `framefileio.cpp` 最小修复 TRC 1.1 的 RTR（兼容旧 R）、Warng 和 Error；保留 Rx/Tx、最大扩展 ID、时间/DLC，拒绝损坏记录。健康记录映射为 ErrorFrame/UnknownError，八字节 opaque payload = 原始四字节大端 ID/code + 原始四数据字节，FFFFFFFF 前缀标识 Warng；不把它们当普通 CAN ID 或猜测信号。导入测试同时检查 CommFrame::isValid。未实现 TRC 3.0。

额外修改仅为必要接入：连接模型类型/安全提示、新建对话框声明、D1 提取测试替身识别新增类型、D2 测试目标与说明。CMake 最低 Qt 调整为 6.7，因为现有 CANConnection 已使用 QObject::moveToThread 的 bool 返回值；Windows 后端仅在 Windows x64 且提供官方头时启用，Mac 默认排除。

## 实际测试结果

环境：macOS 12.7.6 x86_64；Apple clang 14.0.0；CMake 4.4.4；Qt 6.8.3；SDK 头来自官方 PCAN-Basic 5.1.0.1194。CMake/Qt 工具装在 /private/tmp，属于临时环境，系统清理后须重建。

| 检查 | PASS | FAIL | NOT RUN/SKIP | 证据与准确范围 |
|---|---:|---:|---:|---|
| Mac 完整应用配置、编译和链接 | 1 | 0 | 0 | build-app.log 全量构建 exit0；最终 build-app-final.log 再链接 exit0 |
| D1 真实 Qt 功能用例，ASan/UBSan | 9 | 0 | 0 | test-d1-qt-final.log；QtTest 总计 11 PASS，含 init/cleanup |
| D2 Fake 功能用例，ASan/UBSan | 40 | 0 | 1 | test-fake-trc-validity.log；QtTest 总计 42 PASS，0 FAIL，1 Windows 事件 SKIP |
| D1 独立替身 14 用例 × 3 变体 | 首轮41；定向重跑1 | 首轮1；未解决0 | 0 | 保留初始失败；相同二进制 SPSC 重跑 PASS；另 5 个旧基线预期失败均复现 |
| Windows x64 完整应用/事件/DLL | 0 | 0 | 全部 | 未找到 MSVC/MinGW/Wine；没有已部署本批代码的 Actions 环境 |
| PCAN-USB 实际采集与一小时连续运行 | 0 | 0 | 全部 | 用户明确没有硬件；没有实车或台架采集 |

Fake 覆盖 15 组启动失败条件、10000 条积压与显示背压、监听、Trace 参数和独立会话、收发隔离、溢出/Bus-off/拔出、状态及 Error/RTR 原始数据、watchdog、显示暂停、被动配置保护、事件文件写失败和资源释放、TRC 正常/损坏导入。Windows 事件用例在 Mac 明确 QSKIP。

首轮独立 SPSC 在 20.385 秒失败，断言合并了超时/数据顺序/队列尾状态，原件无法单独证明是哪一项。与用例 20 秒期限及同期多目标构建相符，资源竞争为推断；相同二进制定向重跑约 2.7 秒 exit0，真实 Qt SPSC 也通过。没有改测试期限或删除失败。

实际编译还发现一处 const PCANBasicConnection 调用非 const 基类 getStatus 的错误（build-fake-3.log，exit2）。已改用既有非 const conn_p，build-fake-4 及后续构建/测试通过。Qt 安装的权限路径及包名失败日志也保留。原 D0/D1 历史结果未被覆盖。

## 实际执行命令

下列工作目录是隔离 workspace；完整 argv、源码哈希、起始时间、退出码和原始输出见 commands.jsonl。下面保留实际本机路径，未运行的 Windows 命令另列在测试 README。

```sh
/private/tmp/bluev8-d2-tools/bin/cmake -S . -B /private/tmp/bluev8-d2-app -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/private/tmp/bluev8-d2-qt/6.8.3/macos -DUSE_LIBUSB=OFF
/private/tmp/bluev8-d2-tools/bin/cmake --build /private/tmp/bluev8-d2-app --parallel 3

/private/tmp/bluev8-d2-tools/bin/cmake -S unit_tests/d2 -B /private/tmp/bluev8-d2-fake -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH=/private/tmp/bluev8-d2-qt/6.8.3/macos -DPCAN_BASIC_INCLUDE_DIR=${PROJECT_ROOT}/reports/Development/backup-runtime/d2-20261107/sdk/Include -DBLUEV8_ASAN_UBSAN=ON
/private/tmp/bluev8-d2-tools/bin/cmake --build /private/tmp/bluev8-d2-fake --parallel 2
/private/tmp/bluev8-d2-tools/bin/ctest --test-dir /private/tmp/bluev8-d2-fake --output-on-failure -V

/private/tmp/bluev8-d2-tools/bin/cmake -S unit_tests/d1 -B /private/tmp/bluev8-d2-d1 -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH=/private/tmp/bluev8-d2-qt/6.8.3/macos -DBLUEV8_ASAN_UBSAN=ON
/private/tmp/bluev8-d2-tools/bin/cmake --build /private/tmp/bluev8-d2-d1 --parallel 2
/private/tmp/bluev8-d2-tools/bin/ctest --test-dir /private/tmp/bluev8-d2-d1 --output-on-failure -V

python3 unit_tests/d1/run_standalone.py --baseline ${PROJECT_ROOT}/reports/D1_baseline_b085b6f6379f/source --output ${PROJECT_ROOT}/reports/Development/backup-runtime/d2-20261107/d1-standalone-results.json
${D1_TEST_RUN_TMP}/asan_ubsan/regression queue_spsc
```

最终摘要：`Built target SavvyCAN`；Fake `Totals: 42 passed, 0 failed, 1 skipped`；D1 Qt `Totals: 11 passed, 0 failed, 0 skipped`。这些是 Mac 结果。

## 官方 SDK Delta 与边界

仅为本批原生接口实现补齐所需输入，没有重做 D0 全部研究。[SDK 哈希清单](Test_Evidence/D2/sdk_manifest.json)记录官方包、头、x64 DLL/.lib、ReadMe 和格式 PDF 的实际字节；原件保留在本机忽略的 runtime/sdk，补丁不分发 SDK。ReadMe 声明 V5.1.0.1194；DLL 文件识别为 PE32+ x86-64。签名、Windows ABI/执行和二进制再分发审查仍未完成。

复用 R-PCAN-03/04/06 与 D1 队列修复；官方参数 PDF SDK 内 Appendix B 确认 Classic 使用 1.1；[官方 TRC 格式](https://www.peak-system.com/produktcd/Pdf/English/PEAK_CAN_TRC_File_Format.pdf)确认 RTR、Warng、Error。没有把 Mac scalar shim 当 Windows ABI，也没有把注入接口当原 DLL。

## 尚未验收与停止点

- Windows x64 编译/链接、原生 DLL 缺失及导出、Windows HANDLE/QWinEventNotifier、官方 Trace 实际格式/分卷/磁盘故障传播均 NOT RUN；Mac 构建不代表其通过。
- Fake 验证 Trace 配置与状态处理，没有官方 DLL 实际写出的 TRC 文件；实物监听、不 ACK、拔出、驱动溢出与一小时连续运行仍 NOT RUN。
- 停止尾队列与初始化到 Trace 启用之间没有端到端完整性证明，UI/日志始终 UNKNOWN 或 FAILED/UNKNOWN，不输出完整成功。Trace 状态轮询有 250 ms 观察间隔。
- 完整 GUI 操作与既有分析器/其他导入格式运行回归未执行；没有发布、部署或版权/监管验收。
- 本地无 Windows 工具链；现有远程代码不包含此隔离补丁。若通过 GitHub Actions 继续，需要先获得具体 Commit/分支 Push/Workflow 授权，本批没有进行这些动作。

本批交付停在代码与 Mac/Fake 证据归档；不进入 D3 或扩展 Writer/RawQueue/分析。接续先核对根 Checkpoint、隔离源码和 manifest，不重开 D2、不覆盖原工作区、不自动应用补丁。

## Windows 验证准备与独立 Git worktree（2026-11-07 后续任务）

本节为上一批之后的新授权增量。用户要求安全应用既有补丁、检查实际构建、准备最小 Actions Windows 验证方案，并要求批准前不 Push、不合并 main、不启用备份。负责人 Codex UNKNOWN；未增加采集功能。

### 分支、文件与保护

- 独立分支 `codex/d2-windows-validation-20261107`，HEAD 仍为 C4，**无新 Commit**；真实 [Git worktree](Development/backup-runtime/d2-windows-20261107/worktree/) 建在项目内忽略 runtime。原 Mac 根工作区与旧 D2 归档目录保留。
- 原16文件补丁已实际 `git apply --whitespace=error`，exit0；应用后16个哈希全部等于上一批 source_manifest。此为应用当时的核验，不把后续测试/说明增量称为仍完全相同。
- 新增 [6文件 CI增量补丁](BlueV8_D2_Windows_CI_Changes.patch)，SHA-256 `9a9dfbba15fff7904740ebba69f18d0b920cb2ba2e75bc6224a8f7fec754dc19`，基于已经应用的16文件状态。该增量在新worktree通过反向 `git apply --check --whitespace=error`；未撤销修改。
- 6文件为：现有 `.github/workflows/fork-build.yml`、新 `tools/ci/pcan-sdk-lock.json`、`prepare_pcan_sdk.py`、`run_d2_windows.ps1`，以及D2测试源和README。与原16文件合计 **20个候选路径**；[逐文件基线/交付/最终哈希](Test_Evidence/D2/Windows_Preparation/source_manifest.json)区分两批。生产采集源码沿用上一批，没有额外功能修改。
- 第一轮 Git worktree 写入因沙箱只读 `.git` 未成功；按用户明确的分支/worktree授权，经工具自动审查允许后建立。没有抢占其他锁或改写 main。根状态/交接写前副本保存在本轮 runtime/before；原“试试看”缺失和空main仍保留。

### 可审构建方案

1. 复用现有 `fork-build.yml` 的 `workflow_dispatch`。只读 GitHub 连接器已确认默认分支 main 上存在此文件和手动入口（blob `41ab0e859c1df952a84d79a83c8230a5e1a86829`），没有修改远程。默认分支入口与选择运行分支的规则来自 [GitHub官方说明](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow)。不需要为本方案先合并 main；实际 Actions 开关、额度和运行权限尚未执行验证。
2. 在 `codex/d2-windows-*` 分支上仅由手动调度选中 `d2windows`，旧Linux/打包任务跳过，原 `fork-ci` Push 过滤不变。D2 job 的 token 仅 contents:read，checkout 不保留凭据，不发布 Release 或发送通知。
3. 沿用 Windows 2022 runner 和 Qt 安装 action；D2明确选 Qt **6.8.3 / win64_msvc2022_64**、SerialBus/SerialPort，[参数与环境变量由安装action原仓说明支持](https://github.com/jurplel/install-qt-action)。用现有 CMake 项目和 [VS 2022 `-A x64` 生成器](https://cmake.org/cmake/help/latest/generator/Visual%20Studio%2017%202022.html)构建完整应用（BLUEV8_NATIVE_PCAN=ON）、D2 Fake、D1真实Qt。该最小验证禁用可选libusb，不沿用安装器/打包步骤。
4. SDK下载URL沿用上一批官方入口，ZIP SHA `22745ffb13e7e96185de8003cd93f2b3b62b8bfb939efdf6954cdd5ed2c28852`，版本5.1.0.1194。Python预检同时校验官方头、x64 DLL、ReadMe和AMD64 PE machine；下载字节改变就失败，不自动换版本。CI构建目录仅提取这三个输入；不提取或链接.lib。
5. ABI声明直接使用同包官方PCANBasic.h和Windows类型；Windows不定义Mac scalar shim。源码用QLibrary/SDK decltype动态解析，**PCANBasic.lib不是链接依赖**。DLL复制到应用和测试exe旁；新增 opt-in `windowsNativeDllLoader` 用例在 `BLUEV8_PCAN_DLL_SMOKE=1` 时要求实际 NativeApi/QLibrary装载并解析六入口。它不调用 start/CAN_Initialize/CAN_Read；其余采集用例继续注入Fake API。实际Windows HANDLE/QWinEventNotifier用例也在该目标中运行。
6. 全部编译结束后才串行运行两个CTest目标；任一失败原样停止，不在CI中循环重跑取成功。保存命令、退出码、JUnit、SDK/产物哈希、工具/构建元数据及实际Windows Authenticode观察结果。只上传日志目录，不上传SDK/Qt DLL、应用exe或安装包；签名观察不等于再分发许可或设备验证。

准备好的入口命令（**未执行**）：

```sh
gh workflow run fork-build.yml --repo amzzoo/SavvyCAN-BlueV8 --ref codex/d2-windows-validation-20261107
```

GitHub UI也可在 Fork Build (Linux + Windows) → Run workflow 中选此分支；[官方CLI分支参数](https://cli.github.com/manual/gh_workflow_run)支持该命令。远程尚无本轮分支代码，须先获得具体 Commit/Push/手动运行授权。

### 本轮实际结果与保留失败

| 检查 | 实际结果 | 原始记录 |
|---|---|---|
| 新worktree Mac CMake全量配置/编译/链接 | PASS，exit0 | Windows_Preparation/build-mac.log，约583秒 |
| D2 Fake ASan/UBSan | 40功能PASS；QtTest总42PASS、0FAIL、2 Windows SKIP | test-fake.log；新增跳过项为实际DLL loader，原Windows事件仍跳过 |
| D1真实Qt ASan/UBSan首轮 | 8功能PASS、1 FAIL；QtTest总10PASS/1FAIL | test-d1-qt.log；`!timeout`断言明确失败，30秒用例期限 |
| 编译结束后SPSC定向及整组重跑 | 定向1功能PASS；整组9功能PASS（QtTest总11）、0FAIL/0SKIP | test-d1-spsc-after-build.log、test-d1-qt-after-build.log |
| SDK本地已归档ZIP预检 | PASS；错误输入按预期exit1被SHA拒绝 | sdk-prepare-local.log、sdk-reject-changed-input.log；拒绝前未创建输出目录 |
| workflow检查 | actionlint1.7.12首轮发现两处旧checkout@v3，改v4后PASS | actionlint.log、actionlint-fixed.log |
| PowerShell7.4.13脚本及两个inline块解析 | PASS；在Mac实际执行平台guard时按预期拒绝 | powershell-parse-final.log、inline解析与windows-platform-guard.log |
| Windows x64应用/Fake/事件/DLL/签名 | **全部NOT RUN** | 尚未提交、Push或调度Actions，不能以解析/本地成功代替 |

以上新原件位于 [Windows_Preparation](Test_Evidence/D2/Windows_Preparation/)，详见 [计数/限制](Test_Evidence/D2/Windows_Preparation/results.json)和[逐条实际命令](Test_Evidence/D2/Windows_Preparation/commands.jsonl)。工具/产物实际路径与哈希已保存；/private/tmp内容可被系统清理。

本次真实Qt SPSC失败与上一批独立替身SPSC失败是不同run。新失败明确为超时断言，但根因仍UNKNOWN；与并行编译重叠是观察事实，资源竞争只是推断。未修改队列实现、D1测试或期限；定向与整组重跑沿用原编译产物，首次失败不删除。上一批全部原件/补丁保持，未重做D0/D1研究或重新运行旧standalone全套。

### 批准前停止点与剩余阻碍

- 本地分支仍为未暂存候选代码；建议获批后做两个小提交：原16文件D2实现，再6文件CI验证增量。仅推送 `codex/d2-windows-validation-20261107`，不合并 main，然后手动运行一次该分支Windows job；需要用户明确批准，**本轮未执行**。
- Windows runner的实际MSVC编译/链接、SDK下载可达性、QLibrary/DLL依赖与签名、Fake/事件用例仍待第一次真实run。Actions权限/策略/额度也以实际run结果为准；没有用macOS PowerShell解析宣称Windows通过。
- 若官方SDK入口更新导致SHA变化，必须另行记录SDK Delta并重新核对，不绕过锁定。无驱动/PCAN-USB，CI仅编译和无硬件验证；官方Trace真实写盘、监听电气行为及一小时实机仍不在本轮结果内。
- 当前有可复现失败证据但无确定的SPSC根因结论；Windows job将如实失败并保存原件，不因历史重跑通过而跳过该测试。完整GUI、发行/安装和设备合规边界保持，D2总体仍PARTIAL。

## 真实Windows CI投递（2026-11-07T13:19:47+08:00；运行中）

已获用户明确授权继续20候选文件、正常Commit/Push及Windows CI；历史请批文字保留为原时点。实现 `5c5cba8` 和CI `6253fe1` 精确匹配既有manifest。现有凭据的Actions API GET403，未执行dispatch POST；以最小增量 `fdbaa76` 为指定D2分支增加Push触发，fork-ci行为不变，文档/证据Commit使用 `[skip ci]`。

真实 [run 42341771664](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42341771664) 当前运行中；Qt6.8.3与锁定SDK准备成功，Windows构建/测试结果待定。原始CI入口和API失败摘要见 [Windows_CI](Test_Evidence/D2/Windows_CI/)。本次不重跑旧Mac/审计；后续真实结果追加，不把运行中记录当PASS。

## Windows首次失败与定向修复（2026-11-07T13:29:10+08:00）

[run 42341771664](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42341771664)，输入fdbaa76：Qt6.8.3与锁定SDK准备、应用CMake配置PASS；应用构建exit1，framefileio.cpp:1517的numeric_limits max调用被Windows宏展开，MSVC C4003/C2589/C2059。原生后端源码已编译到，但应用未链接成功，Fake/D1未执行，不能称Windows通过。DLL Authenticode观察Valid，非分发批准。

原始12项产物逐项复核后已随 `0c0c79a` 正常Commit/Push，含[编译失败](Test_Evidence/D2/Windows_CI/run-42341771664/build-app.log)、命令/退出码、公开工具版本与托管Windows OS/架构、SDK哈希/签名；完整job环境日志及artifact ZIP仅本机保留，SHA见[结果](Test_Evidence/D2/Windows_CI/results.json)。此前91路径全量历史材料Push被自动审批拒绝，未提交；没有删去任何本地历史/失败原件。

修复 `9cc730f13c985df3281557c9d097998986dda6ff` 仅将max成员调用加括号，不改数值上界、队列、测试期限或用例。[修复后run 42342696162](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42342696162) 当前运行中；最终输出到齐后追加结果，不重跑旧Mac/审计或实物。

## Windows验证收尾（2026-11-07T13:41:27+08:00）

[修复后run 42342696162](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42342696162) 实际结论 **SUCCESS**，输入 `9cc730f13c985df3281557c9d097998986dda6ff`。Windows2022托管x64，MSVC19.44.35229.0/Windows SDK10.0.26100.0/Qt6.8.3/CMake3.31.6，Release无sanitizer。完整应用、D2 Fake、D1真实Qt三个目标配置/编译/链接均exit0。

CTest结果：Fake目标1/1 PASS（1.5405秒）；D1目标1/1 PASS（0.229711秒），两份JUnit均0失败/0目标跳过。Qt没有逐功能stdout/XML，因此**逐Qt用例计数UNKNOWN**，不把Mac的42/11计数迁移到Windows，也不宣称44/11通过。Fake源码包含Windows事件/HANDLE和实际NativeApi/QLibrary六导出用例，脚本开启BLUEV8_PCAN_DLL_SMOKE=1、默认整程序执行且exit0；这是目标级实际结果，单项日志没有独立输出。没有调用原生Initialize/Read或连接硬件。

DLL签名观察Valid；SDK和三个exe哈希见[原始产物](Test_Evidence/D2/Windows_CI/run-42342696162/)。17个必要构建/测试/JUnit/命令/退出码/哈希记录逐项检查后随收尾同步；完整job环境日志、ZIP和CMakeCache保留本机，身份哈希与两次run关联见[结果](Test_Evidence/D2/Windows_CI/results.json)。旧Mac原始成功/失败证据仍在主工作区，未整批上传。所有原失败均保留。

后续文档/证据Commit与已验证9cc730f的20源码路径无差异，因此使用[skip ci]，不再次运行已通过目标。没有重跑旧Mac产品测试、D0/D1研究、审计或许可检查。D2整体仍PARTIAL：真实Trace写盘/分卷/磁盘故障、PCAN-USB监听不ACK/拔出/一小时、全GUI与完整性端到端均未验收；SPSC历史超时根因仍UNKNOWN。本批完成已授权Windows软件CI及交接，不进入D3或实物测试。

## D2-B2 Windows无硬件可靠性补验（2026-11-07T14:44:31+08:00，最新GUI/释放增量待CI）

基线7b4613b；用户明确授权本批检查/必要修复及Windows CI，Codex UNKNOWN执行。首个源码64032fc的[run42346420737](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42346420737) SUCCESS；最新b0981e7的[run42348094247](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42348094247)运行中。以下区分事实，不把首个通过当作最新版本通过。

| 分类 | 证据与处理 | 当前边界 |
|---|---|---|
| 已修复/无须再改 | 基线max宏修正、发送前拒发、QAtomicInt状态、初始化/Trace失败维持NOT_CONNECTED均已存在 | 不重做旧D0/D1、审计、Mac测试 |
| 实际Bug | manager.resetTimeBasis在GUI写生产者mWIdx；确定性交错复现发布旧槽；改为消费者discardPending快照 | 实际PCAN工作线程保留槽+GUI Reset/后续环绕在首轮QtTest PASS，Trace未重启 |
| 实际Bug | failed getBusSettings使250k的GUI Reset回落500k、状态表速度失真 | requestedBitrate保留意图，仍不把对象非空/参数可显示等同初始化；最新真实窗口用例待CI |
| 释放所有权风险 | 旧stop释放UNKNOWN仍先create新会话再delete旧对象，旧析构重试可能关掉新会话 | 原子release-UNKNOWN并阻止Reset替换，显示FAILED/UNKNOWN和Reset blocked；最新窗口/HANDLE用例待CI |
| 接收契约缺口 | 锁定SDK允许预置总接收OFF，RTR也可关闭；原仅设置/读回Error/Status | 补RECEIVE_STATUS和RTR ON设置/读回；关闭初值及各项失败/错读Fake用例首轮PASS；非实车漏帧证据 |
| 设计限制 | Fake在Initialize期间制造Trace前到达；停止5000条积压只读4096，剩904 | 原始journal明确pre-Trace间隔/尾到达不保证，completeness仍UNKNOWN，不引入Writer/RawQueue |
| 历史未决 | 旧Qt命中30s超时断言；旧替身20.385s失败合并断言 | 原件冻结，历史根因UNKNOWN；资源重叠仅相关，孤立SPSC无manager/reset，不能把新Reset Bug当旧根因 |
| 硬件待验 | 原生驱动Initialize/Read、官方Trace实际写盘分卷/磁盘故障、不ACK/拔出/一小时 | 全NOT RUN；Fake与Windows HANDLE/QLibrary通过不替代 |

百万SPSC保留1,000,000条及30秒；诊断先输出timeout/首次顺序错/尾残留、两端进度、等待次数和elapsed，再分别断言。首轮真实输出：生产/消费均1,000,000，timeout=0、order_error=0、tail_nonempty=0，184ms；单次当前PASS不能证明历史根因。

Windows QtTest改用显式txt和JUnit文件，脚本在CTest失败时也保存并打印原始文件，解析实际testcase而非推算数量；ReceiveEvent、DLL六导出加载和queueSpsc必须单独PASS，缺失/SKIP即失败。首轮真实Qt结果：Fake 71 PASS/0FAIL/0SKIP，D1 11 PASS/0FAIL/0SKIP，含生命周期、数据行和旧flush反例记录；ReceiveEvent与DLL加载单项PASS。原始Qt txt/XML/summary、命令/退出码及SDK/产物哈希保存在[B2原件](Test_Evidence/D2/B2/)，[结果](Test_Evidence/D2/B2/results.json)与[输入/历史证据解释](Test_Evidence/D2/B2/inputs.json)保持关联。

最新窗口用例编译生产ConnectionWindow/NewConnectionDialog/模型/PCAN工作线程，仅在工厂的SDK边界注入Fake，使用隔离QSettings且关闭发现UDP监听；无真实CAN初始化。新增原生Windows HANDLE在Uninitialize失败时仍有效、确认释放后移除的检查。最终只发布逐项复核的必要技术结果/原始产物，不上传SDK/Qt/应用二进制或全量环境日志。

B2后续实际失败Delta（2026-11-07T14:56:40+08:00）：b0981e7的run42348094247完整应用构建PASS，真实GUI Fake目标因NewConnectionDialog的两处PicoFlexRay静态发现函数未链接而FAIL（LNK2019/LNK1120），所有Qt测试尚未运行。原始[链接输出](Test_Evidence/D2/B2/run-42348094247/build-fake.log)/退出码及完整job/ZIP保留。db0a076仅向测试目标补上应用已有PicoFlexRay/parser源码，HAVE_LIBUSB关闭（静态发现false/空列表），没有改生产逻辑或放宽断言。修复后run42349055085正在运行；首次64032fc的71/11通过不代表新GUI版本通过。

### D2-B2最终实际结果（2026-11-07T15:11:30+08:00）

[run42349055085](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42349055085)，输入db0a0760ec6894f73a79c26721c901a1b218a545，**SUCCESS**。完整应用、真实GUI/Fake目标及D1配置/编译/链接均exit0；Windows2022 x64/MSVC19.44.35229.0/Qt6.8.3/CMake3.31.6，Release无sanitizer。

实际QtTest txt/JUnit/summary交叉一致：PCAN 76 PASS/0FAIL/0SKIP，D1 11 PASS/0FAIL/0SKIP（含生命周期、数据行及旧flush反例，不声称76个独立生产功能）。真实窗口四种创建/Reset状态、释放UNKNOWN保留旧对象、生产者保留槽/GUI时间重置、关闭接收初值/设置错读拒绝、Trace前缺口/停止尾队列、异常释放/实际events写失败、Windows ReceiveEvent和实际DLL六导出装载均单项PASS。

百万条/30秒原样保留，本次生产消费均1,000,000、timeout0/order_error0/tail0，248ms；原始SPSC诊断含侧别、首次错序/尾状态、等待和elapsed，不从重跑洗掉失败。历史Qt30秒只证明超时，旧替身20秒合并断言无法拆分；历史根因仍UNKNOWN，编译重叠仅相关，manager reset并未被独立SPSC用例调用。

B2三次run顺序为64032fc功能首验PASS → b0981e7真实GUI测试漏链接FAIL（应用PASS，所有Qt未运行）→ db0a076仅补测试链接后PASS；失败job/ZIP/链接原文和退出码保留，未跳用例/改阈值。新建连接对象非空不会覆盖NOT_CONNECTED/FAILED状态；失败250k请求在真实GUI Reset后保留；释放未知时实际没有创建第二个会话，旧对象留存，行文字Reset blocked。

本批停在无硬件软件补验；Trace启动间隙/4096停止上界留下904条的Fake证据仍记UNKNOWN，真实SDK写盘/分卷/磁盘故障、硬件监听不ACK/拔出/一小时及全GUI验收仍NOT RUN，持续驱动释放失败不能声称已释放。无Writer/RawQueue/新架构、D3、Mac重测或旧研究/审计。必要[真实原件及输入/失败/修复关联](Test_Evidence/D2/B2/results.json)和当前Checkpoint/交接随独立分支同步；完整job环境/ZIP和旧Mac原件仅本机保留。
