# BlueV8 — ChatGPT 浏览器会话交接补充资料

记录日期：2026-11-06（北京时间）
性质：**会话上下文补充资料，不是第二套项目 Checkpoint；不得取代 `PROJECT_STATUS.md`。**
来源：本次 ChatGPT 对话、用户上传的 `AGENTS.md`、`PROJECT_REQUIREMENTS.md`、`PROJECT_STATUS.md`（最后更新 2026-11-06 15:07:34 +08:00）、用户提供的项目目录截图及旧会话部分摘录。对无法访问的 Mac 实际源码和新 Codex 运行结果不作推测。

## 1. 项目与用户意图

- 项目名称：BlueV8；本次工程工作区为 Mac 上 `~/SavvyCAN-BlueV8/`。ChatGPT 浏览器会话不能直接访问此 Mac 目录。
- 工程任务：基于 SavvyCAN QT6WIP 开发 Windows x64 专用增强版，原生接入 PEAK PCAN-Basic API；用于 CAN 被动采集、分析、稳定持续存盘、健康监控、时间戳、事件 Marker、错误识别及原始证据归档。不是最终 AFM OBD 固件本身。
- 当前没有 GM 目标实车，先做官方文档、公开资料、软件模拟与分级台架测试；公开/模拟/替身测试不等同实车或 PCAN 硬件实测。
- GM 长期研究面向适用的老款传统 AFM 车辆（GMT900、K2XX 及适用的早期 T1，按年份、RPO、VIN/模块标定逐车确认）；不研究 Global B；不研究或复现 Range 专利 Output Control 实施路线。
- 对 CAN 报文研究要保存原始 ID、payload、周期、counter、checksum/CRC、状态关联、证据来源及可信度；未经证实的位定义不能当事实。被动分析软件默认 fail-closed，禁止静默丢帧后仍标记为可靠采集。

## 2. 已确定的五个 Codex 任务会话

- D0-Research：PCAN-Basic、SavvyCAN 现有架构、SDK/API、日志和错误分类等只读研究。
- D1-Bugfix：既有源码缺陷修复与测试。
- D2-PCAN：原生 PCAN-Basic 接入（尚未获准开始，按 15:07 状态）。
- D3-Capture：独立接收/采集、原始字段和统一时钟设计与验证。
- D4-Logging：独立 Writer、连续日志、异常恢复、Health Log、Marker。

所有会话共用同一工作区，禁止未经协调的重叠写入；须遵循已有任务登记、共享操作锁和授权停止点。D2–D4 为会话划分/任务方向，不代表已实现。

## 3. 三层资料架构（继续沿用）

**第一层**：根目录 `PROJECT_STATUS.md` 为唯一当前 Checkpoint，只记录当前进度、已验证测试、未完事项、限制、下一步和证据入口。

**第二层**：`reports/Research/RESEARCH_INDEX.md` 和现有专题报告、`reports/Development/DECISION_LOG.md` 保存研究、分析、失败路径、技术决策、争议、Delta 和后续研究入口；优先检索索引，避免重复阅读全部历史。

**第三层**：源码/Git 差异与提交、SDK 文件版本与哈希、测试命令和原始输出、CAN 原始日志、邮件/厂商文档及 `reports/IP_Evidence/` 相关证据。摘要不替代原件，不得删除失败记录或虚构历史。

会话恢复先读取 `AGENTS.md` → `PROJECT_STATUS.md` → `reports/Development/SESSION_HANDOFF.md` → 与当前任务对应的 `PROJECT_REQUIREMENTS.md` 段落、研究索引及证据。不要为新会话另外建立正式状态文件。

## 4. 截至已上传 PROJECT_STATUS.md 的真实工程状态

基准文件更新时间：2026-11-06 15:07:34 +08:00。

- D1 第一批两项修复已有代码实现；独立 C++ 替身测试的历史结果为 14 项 × 3 构建 = 42 次 PASS，另有 5 次基线预期失败。**真实 Qt 9 项、完整 GUI/Windows/MSVC/PCAN/ABI/耐久等仍为 NOT RUN。**
- D1 不得标为完整验收通过；最新状态要求暂不进入 D2。
- 15:07 的 Codex 任务是尝试核查此前无法读取的 ChatGPT 历史会话。结果：目标聊天正文读取 0 条，不能声称已取得完整历史或完成其 Checkpoint；本轮没有产品测试/代码变更。
- 当时 `.git` 已存在，但仓库 `main` **没有 commit**，HEAD 校验失败，文件均未跟踪。不能称 Git clean 或已有 Git 备份；上游固定内容基准不是本地 HEAD。首次 GitHub push 和 launchd 启用仍须单独确认。
- 报告/索引/锁情况以 Mac 最新真实工作区为准。已有资料例：`reports/BlueV8_D1_Test_Results.json`、`reports/BlueV8_D1_Integrity.json`、`reports/Development/SESSION_HANDOFF.md`、`reports/Development/TASK_AND_SESSION_RECORD.md`、`reports/Research/RESEARCH_INDEX.md`。

## 5. 本次 ChatGPT 新窗口接续前发生的新事件

- 用户已明确表示：**已经给一个 Codex 会话分配任务，该会话正在执行。**
- 上个 ChatGPT 回复曾提供“给新 Codex 的只读接续指令”，要求核对真实状态、D1 剩余 9 项 Qt 测试及其环境与授权，不修改文件、不执行产品测试、不进入 D2。
- **尚不知用户实际给该 Codex 会话粘贴的是哪一版指令，也尚未收到此次 Codex 的执行结果。** 不得假设它已经停止、加锁、完成任务或修改文件。
- 用户要求为达到上下文上限的旧 ChatGPT 浏览器会话建立必要的跨窗口交接资料，并希望放在项目目录。当前生成的这份文件是单独提供给用户的交接补充资料；本 ChatGPT 无法直接写入用户的 `~/SavvyCAN-BlueV8/`。如需放入项目工作区，建议待当前 Codex 操作结束/交接并确认无冲突后，由用户手动复制到 `reports/Development/`，不覆盖已有状态文件；或直接将文件上传到新 ChatGPT 窗口使用。

## 6. 新 ChatGPT 窗口的下一步

1. 读取本文件及用户提供的最新 `PROJECT_STATUS.md`、`AGENTS.md`、`PROJECT_REQUIREMENTS.md`，将本文件视为上下文补充，而非状态权威。
2. 等当前 Codex 任务实际结束后，索取它的终端结果/变更说明（而不是要求重跑）；若它有文件更新，优先读取更新后的 `PROJECT_STATUS.md` / `SESSION_HANDOFF.md` 并核对测试证据。
3. 在未获新的明确授权前，不指挥另一个 Codex 修改同一共享工作区；不重做 D0，优先规划/核对 D1 的真实 Qt 验收。
4. 若测试需 Windows CI 或依赖安装，先明确执行范围、成本和副作用，再请用户决定；软件替身测试不能冒充 Qt/PCAN 实测。
5. 当前最关键的未知项：正在运行的 Codex 的准确任务与产物、最新锁/工作区状态、D1 的真实 Qt 验收条件、Git 备份下一步是否获准。

## 7. 操作边界

- 不自动覆盖 `PROJECT_STATUS.md`，不清理他人 operation.lock；不抢其他会话写权限。
- 不自动 Git commit/push、force push、reset --hard、启用 launchd；这些另按项目现行授权处理。
- 不向未接实车的软件模拟推断 CAN 控制或排放合规已验证。
- 只在新任务需要时读具体专题，不加载全部几十个历史文件；历史结论有冲突时记录 Delta，不能静默改写。

**交接结论：现在可立即开启新的 ChatGPT 浏览器会话；不必等待 Codex 才能使用本文件。对于往 Mac 共享工作区写入/更新，则先等待现有 Codex 任务结束与安全交接。**
