# BlueV8 Git 初始化与备份准备

## 最新许可与文件审查：U-LICENSE-004（2026-11-06T19:24:31.875611+08:00）

输入tree65bc6a81f71e88f7794a37b2eefa9ef97086fb52的511项已逐项分类/检查。407上游原样、8已知D1/.gitignore修改、95BlueV8材料、1origin文件。详见[组件报告](../IP_Evidence/THIRD_PARTY_COMPONENTS.md)与[逐文件清单](../IP_Evidence/THIRD_PARTY_FILE_REVIEW.json)。本轮补四个LICENSES文本/notice和一份逐文件证据；不改代码/原测试，不删换未知素材。没有缓存/临时/秘密规则或>5MiB命中；3个上游VIN样式fixture及2个聊天链接证据已逐项分流为私人源码/证据用途。

**当前判断**：保留所有声明并采用开放源码归档条款，可准备私人Git归档的本地commit；Qt原复制版本、单项图标授权和toolbar来源限制继续记录，不冒称完整权利链/公开或二进制发行审查通过。上轮“许可OPEN故一概不能首次归档”不再是当前限定结论，旧记录保留在下文/恢复报告前序会话。

拟定顺序（均未创建commit）：

1. M0：parents=[fd9fe5714c49c40b23f608389eb21a579dffc640,b085b6f6379f69052a66c6e2d2db6f6cd46af249]，tree=a847ba9e642ff50f1950b05028bde780d82125ce（416项），保留origin“试试看”和完整固定上游祖先。
2. C1 parent=M0：D1七生产修改+七测试（14明确路径），无新源码功能；保留真实替身/Qt未运行的边界。
3. C2 parent=C1：原31路径的阶段报告与原始证据归档，不复制415源码备份和ZIP。
4. C3 parent=C2：治理/研究/合规/权属与许可；在旧37路径基础上纳入四个LICENSES和一份511文件审查JSON（共42明确路径），不把AI内容称人工原创。
5. C4 parent=C3：旧21路径Git/备份/交接/证据材料与.gitignore；最终tree应等于新收据冻结的516文件快照。分组所指文档时间是真实归档时间，不回填成开发日期。

最终逐文件SHA/字节及M0/C1–C4各阶段tree和parent方案在`backup-runtime/license-review-004/candidate-tree.json`；它在正式文档冻结后生成，避免自引用SHA。旧tree003与所有历史ref保留；本轮只生成新review/tree-004，不移动HEAD/真实index，不创建commit。实际commit日期/作者/消息必须生成时复核；tree和计划不是实际commit。

首次push仍未授权。待生成真实commit、确认实际tree及预期origin/main未变、审查实际可达历史/无新增未审内容后，再请求首次单ref正常push确认。没有实际commit时不提供虚构SHA或网络传输量。自动备份白名单/激活与launchd均须以后独立审查/确认；旧GIT_BACKUP_AUDIT不是新许可。


## 最新接续：U-GIT-RECOVERY-003（2026-11-06T18:55:18.090578+08:00）

本节取代下文002的网络/认证阻碍作为当前事实；旧失败原件和历史判断保留，不回写为通过。

- Codex已独立从GitHub新clone完整QT6WIP，11.133306秒、10,330对象、14.04MiB、1.60MiB/s，HEAD及源库fsck通过。此轮直接复用/tmp/bluev8-codex-qt6wip.git，不重复网络测试。
- 本轮通过Clash127.0.0.1:7897，显式仅使用osxkeychain/amzzoo，非交互origin认证通过；origin/main确认为fd9fe5714c49c40b23f608389eb21a579dffc640。没有提取/输出Token、没有改全局配置；先前失败不能作为当前Codex无法下载的依据。
- 两端真实对象已进入现有BlueV8对象库，新增upstream/QT6WIP与origin/main。固定基准b085b6f/tree 0dbf466f2a11e1c701da683a9fbf13aaa78e641d确认；目标库fsck exit0。origin是独立根提交，upstream祖先1946提交，merge-base exit1是无共同祖先的实际结果。
- origin唯一文件“试试看”27字节，blob 01ed7c69afa4481f99dd41376264ca89bd1de388，内容/哈希已核对，无路径重叠。临时index中的416文件纯合并预览tree为a847ba9e642ff50f1950b05028bde780d82125ce；隔离recovery/bluev8-20261106仅指向原origin，**不是合并完成**。
- 扫描全部可达10330对象（1947commit/3213tree/5170blob）并重算Git哈希，缺失/秘密规则/受限路径命中均0。检查645历史路径；当前上游415文件无遗漏，工作树生产差异仅D1七项和.gitignore；大小写/Unicode/文件目录冲突0。有限规则检查不等于绝对无秘密或许可清算。
- 提交方案：审查闭合后先建parents=[origin,固定upstream]的真实双parent合并，再按D1/阶段证据/管理与备份分组做小提交。当前QCustomPlot/QMQTT/Qt与资源许可和权属审查未闭合，不强行创建合并commit。最终511文件候选tree及逐文件SHA/字节/预览pack见被忽略的backup-runtime/git-recovery-003/candidate-tree.json；报告不在自身内容中循环记录自身tree SHA。
- HEAD仍为无提交main，真实index和工作文件不检出、不覆盖。origin试验文件只保留在真实Git对象与候选tree内；以后正式工作树接入仍需协调。原不完整tmp_pack原样保留。GIT_BACKUP_AUDIT.json仍是历史清单，不能用其激活备份。
- 本地技术恢复/候选tree准备已具备条件；完整许可审查、真实候选commit、最终tree/祖先复核及用户首次push确认尚缺。没有push（含dry-run）、自动备份启用或产品测试；停止在本地审查方案。


## 2026-11-06 接续 Delta（本次用户授权 U-GIT-RECOVERY-002）

本节取代下文历史准备命令作为当前执行入口；下文保留旧环境、失败与方案记录。实际 Checkpoint 以 PROJECT_STATUS.md 为准，证据见 [GIT_HISTORY_RECOVERY.json](GIT_HISTORY_RECOVERY.json)。现有 `.git` 必须保留，旧 `tools/bluev8_git_prepare.py` **只读、不执行**：它的流程会建立 main 和真实索引，与本次保护当前 HEAD/真实索引的要求不符。

- 已登记 Codex/会话ID UNKNOWN，持有共享锁；开始为 main 无提交、无真实 index、509 个未跟踪文件。恢复前文件哈希及待编辑文档副本保存在被忽略的 `backup-runtime/git-recovery-2026-11-06/`；不是第二套 Checkpoint。
- 普通权限不能查看进程，扩展权限只读检查可用；初始仅见本会话 Codex，未见其他 Git/测试写入。直连 GitHub 超时；发现系统现有 HTTP(S) 代理 127.0.0.1:7897，按命令临时指定后 upstream 访问成功，没有修改全局/仓库代理设置。
- origin 原生 HTTPS 认证不可用；禁交互检查返回 exit128，未读取/输出 Token、未索要密码、不重复同一失败命令。GitHub 连接器只读可确认 private 仓库及指定提交 fd9fe5714c49c40b23f608389eb21a579dffc640（增加“试试看”）；连接器结果不是原生 Git 认证、完整对象或 main 精确SHA证明。
- upstream 尝试无 depth/filter 的完整 fetch（18:00:12+08:00 在300秒边界 TIMEOUT，exit -15；并未成功建立refs），预定分支进入 `refs/remotes/upstream/*`，标签进入 `refs/bluev8/recovered/upstream/tags/*`，不写开发HEAD/真实index，不 checkout、不覆盖工作文件。未完成临时pack 6,168,575字节保留；count-objects确认0个完整对象/pack，两个指定commit均不可用。未创建隔离分支、临时index或commit；这些不能标通过。
- origin 对象尚不可得，双历史关系/merge-base和最终合并均不能称通过。工作树扫描和建议分组已保存；upstream完整验证、本地候选commit尚未完成。不得用手工复制内容或构造同名根提交冒充 origin 真实历史。
- 首次正式push禁止，launchd安装/启用禁止；本轮没有执行任何push（含dry-run）。只推送未来经审查的单一候选分支到main，不推送抓取的其他分支/标签；认证、双历史和最终上传量未齐备前不请求首次push批准。


本轮范围：恢复真实上游 Git 历史、检查本机认证与待提交材料、准备每日 09:00/21:00 备份。用户明确要求首次 GitHub push 与 launchd 安装/启用另行确认。Codex 参与工具与文档生成；D1 产品开发未继续。

## 实际结果与限制

- 工作区开始时无 `.git`。D1 清单 422 项、原始恢复基线 415 项、98 项最新既有证据内容哈希均匹配。
- `git init -b main` 实际失败：`.git: Operation not permitted`。当前执行器不能写项目受保护 Git 元数据。本轮没有绕过此限制，也没有在其他目录伪装成项目已初始化。
- 对官方 upstream 与私有 origin 的 `git ls-remote --symref ... HEAD` 均 exit 128，原因为 `Could not resolve host: github.com`。因此没有实际 fetch、上游历史恢复、GitHub receive-pack dry-run、项目 commit 或正式 push。
- SSH 的 GitHub DNS 检查失败；读取 SSH agent 身份列表 exit 2，`Operation not permitted`，没有读取私钥。未找到 gh/Git Credential Manager；系统有效 Git credential helper 为 **osxkeychain**（不是未配置任何 helper），未执行会输出凭据的 `credential fill`，未查询或导出钥匙串秘密。
- GitHub 连接器已重新确认账户 amzzoo、仓库 private、admin/push/pull 权限。该连接器权限不代表本机 Git 认证已经可用；API 返回 default_branch=main、size=0，但实际远程 refs 状态仍 UNKNOWN，不能据此认定远程完全空白。
- 用户提交身份：name=amzzoo；邮箱由用户从 GitHub Settings → Emails 复制提供。现有连接器没有 Emails 设置接口，返回的普通邮箱未用于配置。没有自行构造 noreply；实际仓库级身份配置仍因 `.git` 阻碍而未执行，未修改全局 Git 配置。
- 本机 `/bin/ps` 检查被执行器拒绝。备份遇到无法检查活动进程时会停止；本轮不能声称已全局确认无其他开发/测试进程。

结构化检查见 [GIT_CONNECTION_CHECKS.json](GIT_CONNECTION_CHECKS.json)。当前 Checkpoint 只在根 [PROJECT_STATUS.md](../../PROJECT_STATUS.md)。

## 安全恢复历史与本地身份

已准备 [bluev8_git_prepare.py](../../tools/bluev8_git_prepare.py)。它尚未在本项目成功执行；需要可写 `.git`、可正常访问 GitHub 的 Mac 终端和现有安全认证。

用户已授权本地初始化，不必再次授权此步骤；当前限制需要更换为有相应权限的执行环境。由用户在项目根的正常 Mac 终端执行：

```sh
cd ~/SavvyCAN-BlueV8
python3 tools/bluev8_git_prepare.py --verified-email '125923619+amzzoo@users.noreply.github.com'
```

流程：取得共享操作锁 → 检查 D1/恢复副本 → 初始化元数据 → 配置 upstream/origin、仅本仓库 name/email/useConfigOnly → 使用现有 credential helper → `ls-remote upstream` → 无 depth/filter 的完整分支和 tag fetch → 固定 commit/tree 验证与 `fsck --full` → 建立 main 指向真实基线 → `read-tree` 仅初始化索引、不带 `-u` → 重验原文件 → `ls-remote origin` → 单一 main ref 的 `push --dry-run`。脚本不创建 commit、不执行真实 push，也不安装软件或定时服务。

基线 commit 为 `b085b6f6379f69052a66c6e2d2db6f6cd46af249`，tree 为 `0dbf466f2a11e1c701da683a9fbf13aaa78e641d`。完整上游分支/tag在本地保留；首次仅考虑 main，禁止 `--all`、`--mirror` 或未经审查推送 tags。不能只把415个文件重建为一个冒充上游的根 commit。中途失败保留事实及现场；发现已有分支或暂存内容时停止，不覆盖。

`push --dry-run`不发送更新，但不能证明真实 push 会通过所有服务器保护或钩子；这一区分依据 [Git 官方文档](https://git-scm.com/docs/git-push)。当前连该 dry-run 也尚未执行。

## 待提交内容、许可与原件保护

精确候选路径、字节数和 SHA-256 见 [GIT_BACKUP_AUDIT.json](GIT_BACKUP_AUDIT.json)。清单自身不包含自己的哈希；报告中的总量为当前工作树候选文件原始字节加清单自身，不是 Git pack/网络传输量。完整上游历史尚未取得，历史对象大小与历史敏感/SDK审查 **UNKNOWN**。本报告不是首次 push 申请。

包含：完整上游当前源码/许可/原图资源、7项D1生产修改与7项新增测试、D0/D1报告和原始结果、AGENTS/STATUS/REQUIREMENTS、研究/合规/权属档案、原始备份README及manifest、新备份工具和本轮证据。上游图像/示例仅保留可核对的既有来源，不能称为BlueV8原创。

排除且保留本地：完整源码恢复副本 `reports/D1_baseline_*/source/`、历史ZIP、系统元数据、编译产物、凭据目录/文件、SDK/受限材料、私有合同/实车采集目录和 `backup-runtime/`。未发现新增原生 PCAN SDK 包；仍不能以此认定整个上游历史不含受限材料。没有删除旧报告、ZIP或恢复副本。

`.gitignore`已补充防护，但不影响已跟踪文件；必须额外审核实际 tree/index。扫描只报告风险路径/规则，不输出疑似秘密原文。候选扫描未命中配置的秘密模式，只是规则检查，不是人工审核或绝对无敏感信息的保证。

根MIT和所有既有文件头保留。QCustomPlot GPL、QMQTT许可差异、图像/示例来源及PCAN再分发缺口沿用 [THIRD_PARTY_NOTICES](../../THIRD_PARTY_NOTICES.md) 和既有组件档案，本轮没有认定发行许可已完备。私有备份不改变权属或许可义务。

建议真实当前日期的小提交顺序（均未执行）：

1. D0分析/官方来源/既有研究归档；标明实际归档时间，不把文档时间当commit时间。
2. D1两项修复、14个增量文件及对应报告/结果；保留42次替身通过、5次预期失败和9项Qt未执行的准确表述。
3. 工程管理、研究/合规/权属索引；记录Codex参与，不伪造人类作者或劳动关系。
4. 本轮Git安全规则、备份工具、测试、方案及状态更新。

每次只用经审查的明确路径，不 `git add .`；查看 staged diff/文件列表/字节量、真实作者和许可证后再 commit。对所有拟推送可达历史执行路径/对象体积和秘密/SDK审查。历史若存在不可上传内容，先报告与用户决定，不能自行改写真实历史。

## 自动备份方案（未启用）

候选 [LaunchAgent plist](launchd/com.amzzoo.bluev8.backup.plist)仅存在项目内，`Disabled=true`，`RunAtLoad=false`，未复制到 `~/Library/LaunchAgents`，未调用 launchctl，未创建 activation.json。调度使用两项 StartCalendarInterval：09:00、21:00（系统本地时间；方案预期UTC+08:00）。调度依据 [Apple 官方说明](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/ScheduledJobs.html)。

[bluev8_backup.py](../../tools/bluev8_backup.py)使用独立远程 `backup/automatic` 分支、本地 `refs/bluev8/automatic-backup` 和临时 Git index；不移动 main/开发HEAD、不修改真实暂存区。不能把它理解为自动将研发main提交推送到origin/main；正式研发提交及主线集成仍按人工任务处理。

运行条件与停止行为：

- 必须有单独人工确认的激活记录，确认首次push、协作锁接入、runner/审核清单哈希、origin及已核实本地邮箱哈希。脚本及plists的存在不能触发激活；没有提供“一键自动启用”入口。
- 每个开发/测试/Git写入会话都先持共享锁；原AGENTS已添加同一协议。已有锁、Git锁/冲突/rebase、用户暂存内容、非main开发分支时停止；遗留锁不自动清除。外部工具也须遵守协议，不能宣称能约束不配合的进程。额外进程检查保守检测Codex/Git/编译测试工具；即使Codex只是打开也可能跳过。无法查看进程也停止，不终止任何进程。
- 先 `ls-remote`，要求origin/main是本地HEAD的祖先或相同，且backup分支等于上次确认成功SHA；远程ahead/diverged、别人改动、上次push中断、异常本地ref均停止。复查fetch/push目的地相同。普通非force的单ref push，禁用继承配置中的followTags/mirror，不覆盖其他远程分支。
- 只使用经用户复核的精确文件白名单；新未知文件停止等待清单复核。默认单文件上限5MiB，受限/敏感/临时路径跳过且记录，疑似秘密停止。任何已审二进制内容变化需重新审核。许可/notice不可缺失。
- 审核工作树后再验证**实际暂存blob**与审核字节一致，防止Git clean filter等替换内容；写入前复核工作树/HEAD未变化。snapshot tree无变化时不创建空commit。提交消息明确自动快照不表示人工审查/测试通过。
- 仅在push返回成功且再次读取远程SHA吻合后记 `PUSH_CONFIRMED`。创建commit后push失败会保留 `PENDING_PUSH` 和本地ref，下轮停止，等待核验，不自动改写/重试已不明的外部动作。

运行日志在 `reports/Development/backup-runtime/`：events.jsonl、last_run.json、state.json、launchd.stdout.log/stderr.log；包含真实运行时间、head/commit/pushed SHA、结果与错误。它们明确不入自动commit，避免“日志变化导致每轮空转提交”。当前没有实际定时运行或备份成功日志。

每次实际运行按激活/上次尝试时间枚举已过的09:00/21:00槽，超过5分钟宽限的记 `MISSED_OR_DELAYED`，原因无证据为UNKNOWN；不补造每个槽的commit或成功时间。睡眠、关机、未登录、网络断开、锁冲突或未触发期间都不能承诺备份成功；只能在下次实际运行后记录观察到的间隔。程序本轮只在临时本地仓库验证，未做真实launchd/休眠/关机/钥匙串交互试验。

## 验证与启用前置条件

原始结果见 [GIT_BACKUP_TEST_RESULTS.json](GIT_BACKUP_TEST_RESULTS.json)，保留最初16项输出 [INITIAL](GIT_BACKUP_TESTS_INITIAL.txt) 和追加的后续运行，未抹去旧结果。临时本地Git测试覆盖无变化、实际快照、开发HEAD/索引不变、暂存保护、远程变化、未知文件/敏感/超大内容、进程检查失败、开发锁、漏执行标记、认证失败与中断push等；不冒称GitHub、launchd或D1/Qt/PCAN通过。plist通过plutil语法检查，完整历史恢复脚本只完成语法和代码检查，真实GitHub运行未执行。

需要依次满足：

1. 在正常Mac终端完成现有已授权的Git准备脚本；核实本地认证、完整历史/基线和仅本仓库身份，遇到已有远程历史停止报告。
2. 人工复核候选文件及全部拟上传历史，完成小提交；重新报告最终commit、上传文件数、当前文件字节及Git对象/pack体积。此后再请用户明确批准首次main push。
3. 首次push成功并核实远程SHA后，再请用户明确批准独立备份分支策略、每天两次尝试及LaunchAgent安装/启用。当前执行器也无 `~/Library/LaunchAgents` 写权限；用户口头同意不会自动改变这个技术限制。
4. 安装前在具备权限的终端验证身份/非交互认证/进程可见性/协作锁/日志目录/runner绝对路径，建立真实激活记录，先做一次人工见证的备份端到端检查。随后才安装并加载plist；保存实际结果。任何一步失败停止，不擅自进入D2或实车活动。

本轮结束在本地准备与限制报告；没有首次GitHub push、自动任务安装、依赖安装或D1功能测试。
