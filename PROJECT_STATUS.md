# BlueV8 当前状态


## 当前 Checkpoint：帧表闪烁（2026-12-18，savvycan-cap#7 7836529139，分支 `codex/d2-windows-claude-cap7-blink2-20261218`）

维护者 09:39：「第一次id出现，就蓝色快速闪2下，如果后续报文 就时间那个field背景蓝色闪一下」。
- **新 ID（或停过又回来）：** 整行浅蓝、灭、浅蓝，各 200 ms，然后恢复。闪烁从显示它的那次刷新算起：新行要等 UI Frame Refresh（默认 250 ms）才进表，从收到算的话第一下可能看不到。
- **之后每来一帧：** 只有 Time 格浅蓝 300 ms，比这更密的 ID 的 Time 格一直是浅蓝。整行不再浅蓝，#23 的淡黄（开始发以后新出现的接收 ID）不会被盖住。
- **字色：** 只在当下是浅蓝的格子里用黑字。表下面的说明改成 *New ID: row blinks twice; new frame: Time blinks*。
- **重画：** 有东西在闪时才开一个 50 ms 定时器，每次只对蓝色开、关变了的行发一次 dataChanged（只变 Time 格就只发 Time 列），没东西闪就停。PC 时钟往回调时所有闪烁结束。
- **测试：** P1 ui 新加 `liveViewBlinks`（暗色主题，查开、关、开、恢复，Time 格单闪，淡黄，停后回来再闪，时钟回调），改 `liveViewTimesAndColours`、`liveViewHidesSentAndShowsOnlyNew`、`liveViewTellsWhoseAnswer`。子代理在 main b211206e 上本机编测 P1 5/5（ui 47 过）；D2 只有 `diagnosticsRecoverySkipsLinks` 因本机 `mklink /D` 没权限失败，没改的 main 一样。
- **没验证：** 没在屏幕上、实车总线上看过闪烁；繁忙总线上的开销没量。

## 上一 Checkpoint：去掉 Engage、Groups 点 Apply 才生效、Send settings 旁加 Restart（2026-12-18，savvycan-cap#4，分支 `codex/d2-windows-claude-cap4-groups-20261218`）

维护者 savvycan-cap#4 7836276567（09:28）「把软件的engage功能去掉，多余了好像？另外选控制组的时候 要不要加确定才生效？……点掉的同时 车上就突然没有报文了」；7836375586（09:32）「restart 按钮就放在 send setting button 旁边吧」。
- **去掉 Engage：** 到 v1.15.0 的 GM 逻辑都没声明 `engageGroups`，按钮一直是灰的。按钮、`engageGroups` 的读取和检查、`sim.engaged()`、start/stop 记录和 session.json `send_logic_groups` 里的 `engaged` 都删了。`afm/API.md` 写了一句已删；`groups-example` 改成两组都开。
- **Groups 点 Apply 才生效：** 菜单里点组名只改勾选；菜单最下面一行 **Apply**、**Cancel**。Apply 一次把勾选变成开着的组（运行中也一样，逻辑从下一次回调起看到），所以换组时没有一帧都不发的空档；每次 Apply 记一条 `groups.changes`。Cancel 或没按 Apply 就关菜单，勾选回到现在开着的组。勾选和现在一样时 Apply 是灰的。
- **Restart 按钮：** 在 Send settings 按钮右边，和 File → Restart 一样（`MainWindow::restartApp`）。为了右栏不变宽（`mainWindowLayoutOrder`，#23 7803651042），那个按钮的字从 *Send settings (BlueV8 Settings)…* 缩成 *Send settings…*，原来括号里的说明放进鼠标提示。
- **Queue / Send rate limit（09:30）：** 代码默认本来就是 256 / 0，没改；旧电脑显示 2000 / 2506 是那台电脑存过的值，点 Restore defaults 再 Save（cap#4 7836440648）。
- **测试：** P1 afm `logicGroupsMenu` 改成勾选 → Apply/Cancel（换组只记一条 change），删 `logicEngage` 和 engageGroups 的声明例子；D2 tst_pcan 查 `send_logic_groups` 不再有 `engaged`；P1 logging `restartUsesTheCloseFlow` 查按钮位置，`restartThenXExits` 的一半改点按钮。

## 上一 Checkpoint：启动时检查更新、File → Restart（2026-12-18，savvycan-cap#7，分支 `codex/d2-windows-claude-cap7-ui-20261217`）

维护者 savvycan-cap#7 22:48「软件加一个自动更新，如果有新版本，启动软件后就弹出菜单问要不要下载更新」；22:49「软件加一个重启功能，点击重启，软件自动关闭再打开」。
- **检查更新：** 启动后在后台问一次 GitHub `releases/latest`（公开仓库 amzzoo/SavvyCAN-BlueV8，不登录；`appupdate.cpp`）。它的 tag `installer-V242.<n>` 比标题栏的版本新，并且有 `BlueV8-Setup-x64.exe` 和 GitHub 给的 `digest`（`sha256:…`），才弹「A new version V242.xxx is available. Download the update?」，按钮 Download / Later，默认 Later（按 Enter 不下载；审查 M2）。Later 什么都不做，下次启动再问。没网、连不上、回答不对（限流、没有 digest、tag 不是版本号）都不显示，不拖慢启动。本机构建（`V242.local`）没有编号可比，不检查。
- **Download：** 下到 `%TEMP%\BlueV8-update\BlueV8-Setup-x64.exe`（下载地址只认 https；http 只认本机 127.0.0.1/localhost，给测试的本机服务器用；审查 L1），有进度窗，下载时软件照常能用。关进度窗（X 或 Esc）就是取消：下载停下，不关软件、不装，没下完的文件不留（审查 M2）。下完算 SHA-256 和 digest 比：不同或下载失败：不装，文件删掉（删不掉也写进原因），弹窗写原因。60 秒收不到数据算下载失败。相同时，**有事在做就先等，不打断（审查 H1，保护）：** 采集或发送会话（在跑、正在开始/停止、记录还没关完）、Send Logic、Start/Stop 正在处理、Capture Result 的 Upload Selected 或检查/打包/上传、R2 上传、开着的对话框、正在关闭；这时进度窗只换一行字「BlueV8 V… is ready; it installs once the current work has ended.」，界面定时器每 250 ms 查一次，都结束了才照 X 的关闭流程关软件（关闭时的问题照常能取消，取消就不装）；等的时候关进度窗就取消安装、删掉文件。不新加确认窗。关完以后 `main()` 启动安装包前再算一次 SHA-256，不同就不启动，删掉文件并弹窗写原因（审查 L2；安装包不查软件是否还开着，开着的 SavvyCAN.exe 覆盖不了，所以等关完）。
- **File → Restart：** 在 Exit 上面。关闭流程和关窗口完全一样；关闭被取消就不重启；关完以后用同一个程序、同样的参数再启动。启动不了时弹窗说明。关闭还在等（例如等采集文件收尾）时点窗口 X，和 File → Exit 一样算退出、不再重启；先点 X 再点 Restart 就重启：以最后一次选择为准（审查 L4）。
- **System Load 一行（审查 M1）：** 主区上面的 System Load 固定一行高、不换行；字太长（采样过期、OVERRUN、Backlog、R2 上传）右端截断加「…」，全文和说明在它的 tooltip。原来会换成两行，把下面整个主区（包括 Start）往下推。
- **同一审查的小修：** Capture Result 勾着 Hide FAIL 时，Upload Selected 不上传隐藏的行（勾着也跳过），Select 菜单按天的数目也不算隐藏的行（审查 L6，见 `docs/r2-upload.md`）。发送会话「记录没写全」改看打开记录失败的标志，不再找英文字 " not written: "，界面翻译后也对（审查 L9；拒绝 Start 不再清掉这个提示，下一次会话开始才清）。
- **发布要求：** 软件只看 `releases/latest`，发安装包照 `scripts/README.md`「安装包发到公开 Releases」第 4 步。
- **测试：** P1 ui 加 `updateVersionCompare`、`updateReleaseReply`（含 2026-12-18 GitHub 真实回答的字段；L1 加 http 三行）、`updateReleaseLocalHttp`、`updateInstallerDigest`（L2：`checkBeforeStart` 相同就留着；不同就删掉；删不掉时原因里写「do not start」）、`updateCheckOffersOnlyNewer`、`updateDownloadChecksDigest`（本机 HTTP 服务器）；P1 logging 加 `restartUsesTheCloseFlow`、`updateQuestionDownloadsThenCloses`（默认按钮是 Later；下载到临时文件夹）、`updateWaitsWhileBusy`（H1：开着对话框时不关、不装，对话框关了才关）、`updateCancelLeavesNothing`（M2：下载中、等着装两种时候各按 X 和 Esc：不关、不装、文件不留、进度窗不再出来）；isolation 加 `restartStopsTheCaptureFirst`、`restartThenXExits`（L4，两种先后）、`updateWaitsForTheCapture`（H1：采集在跑时不关，停了才关、装）。afm `mainWindowLayoutOrder` 加 M1 检查（不换行、固定高度、tooltip 有全文；字很长时 System Load 高度和下面主区位置不变，审查前的代码这里 56→280 px 失败）。D2 `captureSessionsUploadSelected` 加 L6（Select 菜单数目不算隐藏的行；Upload Selected 跳过隐藏的勾选行）。
- **不稳的测试（审查）：** afm `mainWindowStartCaptureSendSession` 在右栏坐标里量 Start，量前等界面定时器走两次并处理完布局；收尾先停会话、等全空闲，再删面板、恢复 afmPanel（原来顺序反了）。`closeDuringSendSessionStopsFirst` 点之前等「Start (N)」出现、按钮可用、发送会话 readyToStart（最多 30 秒）。isolation `restartStopsTheCaptureFirst` 等待 4 秒改 30 秒；ui `updateCheckOffersOnlyNewer` 连不上那例 5 秒改 30 秒。
- **验证：** 审查修完后本机一次完整编测（编译后紧接着跑）：P1 ui 46、logging 36、isolation 41、afm 111、afm_isolation 125，都是 0 失败（审查前编译后紧接着那次 afm_isolation 的 `mainWindowStartCaptureSendSession`、`closeDuringSendSessionStopsFirst` 失败过，见上「不稳的测试」）；D2 328 过（只有本机没有符号链接权限的 `diagnosticsRecoverySkipsLinks` 失败，和本改动无关）、r2 32 过。审查前的版本（提交 170bb585 的验证）：另用临时用例（没提交）连真的 GitHub：假装本机是 V242.270，查到 V242.277，下载 19,803,525 字节，SHA-256 和 digest 相同；假装是 V242.277 时不提示。
- **没验证的：** 没有在装好的软件里走过一次完整的提示→下载→关闭→安装（要等下一个比装着的新的 release），下载的安装包没有运行过；File → Restart 真的再开一个进程（`main.cpp` 里关完后的 `QProcess::startDetached`）没有在本机运行软件试过，关闭流程和「关完以后启动什么」由上面的测试覆盖。

## 上一 Checkpoint：离线回放测试支持发送组（2026-12-17，分支 `codex/d2-windows-claude-replay-groups-20261217`）

savvycan-cap#4 要写 GM 发送组逻辑时发现：`replayVectors` 的回放不把脚本声明的发送组交给引擎，带 `sendGroups` 的逻辑载入就 FAULT（`sendGroups: the logic's list is not the one written in the script`），所以「只改逻辑时跑 replayVectors」对带组的逻辑用不了。
- **修法（只改测试）：** `tst_afm.cpp` 的 `replay()` 照程序的做法用 `AfmLogic::declaredGroups` 读出组，按新装的程序设开关：声明的组都开着，`engageGroups` 里的组关着（Engage 没按）。
- **新例子：** `afm/examples/groups-example.{js,test.json}`（合成数据）：Idle 组开着、每 10 ms 发 0x300；Cylinders 组等 Engage、不发。`afm/API.md`「离线测试」补一句。
- **验证：**
  - 本机修之前：GM 逻辑的向量载入就 FAULT。
  - 本机修之后：`replayVectors` 6/0（含新例子），GM 逻辑向量 3/0。

## 上一 Checkpoint：监看的新 issue 行写出是谁开的（2026-12-17，分支 `codex/d2-windows-claude-watch-opener-20261217`）

维护者 savvycan-cap#4 14:45：「监控有问题吗」。他 12:35 开的 #4，监看 12:35:51 就报了，但那一行只有 `by=amzzoo/OWNER`。会话一分钟前自己开了 #3，把这一行也当成自己的删了，两个小时没回。7809679447 已告诉维护者原因和修法。
- **修法：** 新 issue 的 CHANGE 行接 ` | opened by: 登录名/关系`；正文以【Claude Code 开头的加 `(Claude Code)`。开 issue 的人不是 `OWNER` 的，整行标 `[EXTERNAL …]`；读不到写 `UNKNOWN, read the issue`。
- **测试：** `selftest.sh` 加 5 例（维护者开的、会话开的、外人开的、读不到、只查那一个 issue），改 1 例（新 issue 的行现在有 `opened by`）。
- **验证：**
  - `bash scripts/watch/selftest.sh` 100 过、0 失败。
  - 拿真的 GitHub 查过：savvycan-cap#3 得 `amzzoo/OWNER (Claude Code)`，#4 得 `amzzoo/OWNER`。

## 上一 Checkpoint：监看写待办不再粘到上一行（2026-12-17，分支 `codex/d2-windows-claude-watch-eol-20261217`）

维护者 savvycan-cap#3 14:25：「监控收到了吗」。他 14:14 的留言，监看 14:14:11 就写进了待办，但会话 14:25 以后才被叫醒。
- **原因：** 会话 13:4x 改写待办档时少了最后一个换行。监看追加的那一行接在了「等：」行的尾巴上，Mod 把它当成在等的行（Mod 日志 14:21:29 `items=0`）。14:25 的下一条留言是单独一行，Mod 马上叫醒了会话。
- **修法：** `watch.sh` 的 `emit()` 追加待办前，档尾不是换行就先补一个。
- **测试：** `selftest.sh` 加一例「待办档尾没有换行」：「等：」行保持原样，每条变化各占一行。去掉修法时这两项失败。
- **验证：** `bash scripts/watch/selftest.sh` 94 过、0 失败。
- 7809175015 已告诉维护者原因和修法。

## 上一 Checkpoint：R2 每 10 秒列整个桶；`watch.sh sync` 累计下载全部；`tools/capture_overview.py` 分析（2026-12-17，分支 `codex/d2-windows-claude-cap2-r2sync-20261217`）

维护者 savvycan-cap#2 12:32Z：「每 5 分钟列一次 每10s或5s一次吧 r2有没有什么限制? 是后台shell监控的吧 不浪费额度吧，，只要是包含claude，就下载rs里面所有的文件，开始分析，后续下载用累计方式，已经下载的就跳过」（已回 7806093504）
- **轮询：** `R2_EVERY` 默认 2，即 10 秒一次；`R2_PREFIX` 默认空，列整个桶。约每月 26 万次 A 类操作，免费额度是 100 万次。
- **`watch.sh sync <dir> <镜像>`：** 把桶里所有对象下到镜像目录。已有、大小一样的跳过；每个经 `.part` 下完才改名；印出 NEW / FAILED / 汇总。
- **`R2 NEW` 行：** 对象名带空格时也完整（之前按第一个空格切）；XML 里的 `&amp;` 等实体还原。
- **`tools/capture_overview.py`：** 直接读采集 ZIP 或会话目录，每个会话一行 ID 统计（send/ack/listen，ack 是 savvycan-cap#3 的 ACK 采集），加 listen 会话的每秒风暴时间线。只用标准库，用 `python -I` 跑。
- **分析结果：** 现有 `captures/captures.zip` 已分析，见 savvycan-cap#3。
- **保护（防意外，请审）：**
  - 对象名会写到镜像目录外的（`..`、`.`、`//`、`\`、`:`）不下载，印 `SKIP UNSAFE`。
  - 结尾是 `/` 的目录标记不当成档案。
  - 有下载失败时结束码 1。
- **issue 的 CHANGE 行列出新留言的作者（防漏看，请审）：** 接 ` | new comments: amzzoo/OWNER, amzzoo/OWNER (Claude Code)`，会话自己的回覆标 `(Claude Code)`。事故：维护者 11:29 在 #23 的留言被当成会话自己的（会话也用 amzzoo 发，`by=` 只显示最后一条），一小时没回。每个有变化的 issue 多一次 REST 查询；读不到写 `UNKNOWN`。
- **验证：** `bash scripts/watch/selftest.sh` 92 过、0 失败（本机没有 jq，两条查询文字测试跳过；新的留言查询已拿 #23 的真留言跑过，维护者和会话的留言分得开）。`capture_overview.py` 对 captures.zip 跑出的结果和 #3 一致。CI run 50064300858（268，已合 main 25861978、含 ACK）成功。

## 上一 Checkpoint：采集 ACK 勾选框（2026-12-17，分支 `codex/d2-windows-claude-cap3-ack-20261217`）

维护者 savvycan-cap#3 12:49：「ack按钮加在 开始采集的下面？ 有ack 就ack？」。7806623936 第 7 条回复了做法和风险。
- **勾选框：** Start 下面的 *ACK*。
  - 每次开程序都不勾；勾了在这次程序运行期间保持。
  - 采集中不能改，和 Send frames 一样。
- **勾了：** 采集的 PCAN 关掉 listen-only（initialize 前设、之后读回核对），收到的帧都回 ACK。这个采集没有发送通道，不发任何报文。
- **不受影响：**
  - Send frames 勾着的 send 会话本来就 ACK，和以前一样。
  - AFM 实时输入照旧只听，不管这个框。
- **记录：**
  - 会话文件夹名写 `ack`（代替 `listen`）：开始名、结束名、恢复改名都认。
  - session.json 加 `pcan_acknowledges`（send 会话也是 true），`mode` 写 acknowledging。
  - events.txt 会话开始那行写上。
- **风险（7806623936 已告知）：** ACK 时 PCAN 是总线上的正式节点，回 ACK，也会对它认为有错的帧发错误帧；波特率要和车一致（用设定的 500k，和 send 会话一样）。
- **测试：** tst_pcan 新加 `ackCapture`（FakeApi 下 ACK 采集 listen-only OFF、提交的帧不排队、`pcan_acknowledges`、文件夹 `_ack_`；不勾仍是 listen；AFM 实时输入不受影响）；命名加 `ack` 例子。
- **验证：**
  - 本机编测 939f4c73：P1 5 个全过；D2 只失败本机一直失败的 `diagnosticsRecoverySkipsLinks`（328 过）；r2 32 过。
  - CI run 50059780631（267）成功。

## 上一 Checkpoint：Send Logic 手动开关 Engage（2026-12-17，分支 `codex/d2-windows-claude-issue23-engage-20261217`）

维护者 #23 7804476605：「send logic加一个按钮 就是手动开关 有的逻辑包 是开始采集就运行的 有的逻辑包 是开关开启后才激活的 ？应该叫什么名字好」。7805543798 回复，建议叫 Engage。
- **按钮：** Groups 下面的 *Engage*，可以按下、弹起。
  - 只在逻辑运行中、而且逻辑声明了 `engageGroups` 时才能按。
  - 每次开始运行都是弹起的。
- **逻辑包：** `var engageGroups = ["Cylinders"]`，每一组都要在 `sendGroups` 里。这些组要菜单里勾着、并且 Engage 按下，`sim.groupActive` 才返回 true。`sim.engaged()` 返回开关状态。写法见 `afm/API.md`「手动开关 Engage」。
- **记录：**
  - start、stop 记录有 `groups.engage` 和 `engaged`。
  - 每按一次、弹一次，记一条 change。
  - session.json 的 `send_logic_groups` 每条加 `engaged`。
- **保护（防误写，请审）：**
  - `engageGroups` 写错，或列了 `sendGroups` 里没有的组：逻辑包不装，状态行写原因。
  - 逻辑自己的 `engageGroups` 和从文字里读出的不一样：这次运行 FAULT。
- **测试：**
  - `logicGroupsDeclaration` 加 7 个 `engageGroups` 的例子。
  - 新加 `logicEngage`。
  - `logicGroupsMistakes` 加 1 例。
  - tst_pcan 查 `engaged`。
- **验证：**
  - 本机编测 09b8c33f：P1 5 个全过，包括 `logicEngage`。
  - D2 只失败本机一直失败的 `diagnosticsRecoverySkipsLinks`（327 过）；r2 32 过。
  - CI run 50051049134（261）成功。
  - CI run 50053638672（262，52c4e99c = 合 main 后）失败一次：旧测试 `sessionFolderNames` 第一次 `stopCapture()` 返回 false，记录里没原因；同样的 C++ 在 261 过、本机 50 次都过，判为偶发。603f1109 让这个测试失败时印出连接的 `error()`，再出现就知道原因。
  - CI run 50055930112（264，603f1109）成功；merge_tested → main 6f3a83e3。
- **已发布：** V242.259，CI run 50055930112（264，603f1109）成功，main 6f3a83e3，https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-V242.259 ，SHA-256 `de8f34f0dba9b4bb561acf3d5a1c9d70815aeadff76f153b1bcdfa3f24862ecc`，两个匿名下载一致。#23 回报 7806731237。

## 上一 Checkpoint：监看 R2，名字含 claude 的新采集写进待办（2026-12-17，分支 `codex/d2-windows-claude-cap2-r2watch-20261217`）

维护者 savvycan-cap#2 11:55Z：「你可以监控r2吗 如果我的文件名里面有 claude字样 就表示你可以下载所有可以下载的日志 开始分析？然后自动给结果？」
- **R2 监看：** 这台机器有只读钥匙时，`scripts/watch/watch.sh` 每 5 分钟列一次 `bluev8-capture/captures/`。
  - 钥匙放在环境变量 `BLUEV8_CLAUDE_R2_ID`、`BLUEV8_CLAUDE_R2_KEY`，也可以是 Windows 用户环境变量。
  - 名字含 `claude`（不分大小写）的新对象，在待办档写一行 `R2 NEW …`。
  - `watch.sh get` 用同一把钥匙下载。用法见 `scripts/README.md`「GitHub 监看」。
- **钥匙：** 维护者 11:51 把 `CLAUDE_READONLY_ID/KEY` 建在 SavvyCAN-BlueV8 的 Actions secrets 里，会话读不到。已请他放到这台机器上，或加到 savvycan-cap（7805289643）。没有钥匙时不列 R2，GitHub 照常监看。
- **保护（防意外，请审）：**
  - 钥匙只经 curl 的标准输入传，不上命令行，不写进档案。
  - 列表失败，或回来的不是列表，不当成数据。
  - 下载先写 `.part`，下完才改名。
- **验证：**
  - `bash scripts/watch/selftest.sh`：66 过，0 失败。
  - 本机用假钥匙对真的 R2 请求一次，回 401，被当成列表失败。
  - 从注册表读值，在本机试过。
  - 还没有真钥匙，中文名对象下载时的签名没有验证。

## 上一 Checkpoint：闭缸器下拉代替 Trial number；闭缸器和 Send Logic 组写进会话名和 session.json（2026-12-17，分支 `codex/d2-windows-claude-cap2-device-20261217`）

维护者 savvycan-cap#2（2026-12-17 11:02Z）：「把trial number去掉 改成一个 下拉菜单 里面选择闭缸器 boost maxcylinder carbyte bluev8 None 同样加入到文件名和日志里面，同样，send logic用的分组也记录日志和文件名里面」；#23 7803843780：「savvycan-cap/ 有监控吗 有任务」。
- **下拉：** Vehicle State 下面原来的 Trial number 换成 *AFM disabler*（闭缸器）：Boost、MaxCylinder、Carbyte、BlueV8、None，开程序时是 None。采集开始、进行、停止中和 Vehicle State 框一起不能改。
- **session.json：** `afm_disabler` 代替 `trial_id`（没开 Trace 的仍是 UNKNOWN）；`send_logic_groups`：逻辑在这个会话里发送时开着的组，逻辑开始一条、Groups 菜单每改一次一条（本地时间带时区）；没有带组的逻辑发过送就是 `[]`。会话结束时写全。
- **会话名（文件夹、ZIP、R2 对象）：** `<时间>_<Vehicle State>_disabler-<闭缸器>_jsv<版本>_grp-<组>+<组>_<send|listen>_S<nn>_<秒>s`，例如 `20261209_11-44-25_DoorUnlock_KeyRun_Idle_disabler-Boost_jsv1.5_grp-Idle+Cylinders_send_S01_120s`。组都关了写 `grp-none`；没有带组的逻辑发送过就没有 grp 部分。
- **保护（防意外，请审）：** 名字超过 Windows 长度时先缩 Vehicle State，再缩 grp 部分（session.json 都留全）；程序崩溃留下的会话，下次开时照开始时的 session.json 改名（组的变化只在会话结束时写入）。
- **监看：** `scripts/watch/watch.sh` 默认也看 `amzzoo/savvycan-cap`（selftest 42 过）。
- 文档：`docs/session-metadata.md`、`docs/r2-upload.md`。
- **验证：** 本机编测 bbb41bfb：D2 只有本机一直失败的 `diagnosticsRecoverySkipsLinks`；P1 两处要改，已改：主窗口采集名字多了 `disabler-None`（`captureControlsStartStopAndScenario` 改期望，并加一次选 MaxCylinder），宽度测试（上一项的修法）。CI 见合并记录。
- **已发布：** V242.258，CI run 50043656355（258，1bed26d6）成功，main 9f90699e，https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-V242.258 ，SHA-256 `d06ed84c557b976b7b5f69bc8ae5284ea1fd227d5a948c24afef2f757a676097`（两个下载地址核过）。

## 上一 Checkpoint：Capture Result 加菜单 Select、Delete、Upload to R2 和 Open Capture Folder（2026-12-17，分支 `codex/d2-windows-claude-issue23-capmenu-20261217`）

维护者 #23 7803651042：「capture result 加一个菜单 就是删除，选择的行可以删除，加一个菜单 选择哪一天的行……加一个按钮 打开采集目录，再加一个菜单 upload to r2」「软件宽度照这个来」（977×763 的截图）。
- **Select：** 列出采集目录里各会话是哪天开始的，每天后面写几个。点一天就只勾那天的行。认不出的文件夹不列（和列表一样）。
- **Delete → Delete Selected…：** 删勾选的行，只问一次（列出每个会话；文件夹里有不进 ZIP 的文件的也列出）。只删本机的，R2 上的不动，和每行的 Delete 一样。
- **Upload to R2：** 就是 File → Upload to R2 的那两项（Folder…、ZIP…），同一个功能。
- **Open Capture Folder：** 用资源管理器打开采集目录，没有就先建。
- **勾选：** 上传过的行现在也能勾（为了删）。Select All 和 Upload Selected 还是只算没上传的；上传成功的会话自动取消勾。
- **保护（防误操作，请审）：** 正在采集、检查或上传的行不删，留着勾，行里写原因；Upload Selected 正在跑时 Delete Selected 不能点；问的时候开始了采集或上传的，删之前再查一次。
- **宽度：** V242.249 以后加的控件把主窗口撑宽了：左边「Show sent frames」「Only new since sending…」「Sent Frames Window」一排比下面的计数宽，右边 Groups 放在 Update AFM Logic 旁边比 Vehicle State 下拉宽。改成两排（Show sent frames 和 Sent Frames Window 一排，Only new since sending 一排），Groups 放到 Update AFM Logic 下面。布局测试查：左栏不比计数宽、右栏不比 Vehicle State 下拉宽。不直接查「≤977」：测试环境的字体不是 PC 的，那里光计数就比 977 宽（CI run 50040053045 失败在这条）。
- **测试：** 新加 `captureResultMenus`（按天勾、删两个、No 不删、检查中的不删并写原因、打开目录）；`captureSessionsUploadSelected` 里上传过的行改成有勾选框、不被 Select All 勾；主窗口布局测试查 Upload to R2 菜单和宽度。
- **验证：** 没有在本机编测；CI 见合并记录。
- **已发布：** V242.257，CI run 50043648959（257，fb710255，含宽度修法；256 失败在原来的 ≤977 测试）成功，main 81b4bec8，https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-V242.257 ，SHA-256 `20a4f0ff531387715399d2144966e5fd0a653e39adfa13edd18c02c76d3c74d2`（两个下载地址核过）。


## 上一 Checkpoint：报文表先出现的在上、橙色只标回答我们的、只列自己发的窗口（2026-12-17，分支 `codex/d2-windows-claude-issue23-answers-20261217`）

维护者 #23 7803210799：「回应是猜测 可能是回应的别人的报文？」「软件可能会发几百个id报文 是几百行吗？ 可以开2个窗口」；7803391034：「诊断报文一块在上 没必要 有颜色分别就行了」「改成先出现的在上面」。
- **排序：** 一张表，按 ID 第一次出现的先后，先出现的在上，新 ID 加在最下面，已有的行位置不变。不再分诊断块。
- **谁的回答：** 表记下软件发的诊断请求（含流控）和别的设备发的请求的时间。收到的诊断回答按 ID 配对（`DiagnosticIds::answerIdFits`，从 ISO-TP 处理挪过来共用）和 ISO-TP 回答时间窗（Send and diagnostics 设置，默认 5 s）判断：
  - 对得上软件发的请求：橙。
  - 同一时间别的设备也问了同一个 ECU：橙，Dir 写 `Rx ?`（可能是回答它的）。
  - 对不上软件发的：和别的设备的普通报文一样。
  - 多帧回答的后续帧跟着首帧算；ECU 回「response pending」（7F xx 78）就重新开始算时间窗，和 ISO-TP 处理一样。
  - 每个回答行的提示写明是哪一种。图例改成「Orange: answer to our request (Rx ?: maybe not)」。
- **Sent Frames Window：** 表下勾选框旁边的按钮，开第二个窗口，只列软件自己发的 ID，一个 ID 一行，和主表一起刷新。
- **测试：** 新加 `liveViewTellsWhoseAnswer`（三种回答、窗口外、pending、多帧、29 位、第二窗口、清空）；排序相关的 `liveViewOneRowPerId`、`liveViewShowsSentFrames`、`liveViewHidesSentAndShowsOnlyNew`、`mainWindowLiveTableOneRowPerId` 改成新顺序，后者加第二窗口的检查。都是模拟报文，没有实车验证。
- **验证：** 本地 P1 全过（3f445532），D2 只有本机一直失败的 `diagnosticsRecoverySkipsLinks`；CI run 50040047124（255，c398cb0d，含逻辑包分组和 main）成功。
- **已发布：** V242.255（含上一项 Send Logic 逻辑包分组），main e8ebdc05，https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-V242.255 ，SHA-256 `48fb1f57ead401903ba12c09e7dfbe9dbb87fb05fbac471156117ca2a5f082e4`（两个下载地址核过）。


## 上一 Checkpoint：Send Logic 逻辑包分组，Groups 菜单开关（2026-12-17，分支 `codex/d2-windows-claude-issue23-logicgroups-20261217`）

维护者 #23 7803210799：发送是 Send Logic 逻辑包控制的，不用 SavvyCAN 原来的 Frame Sender；「就在更新逻辑包那里加一个菜单选择，可以激活哪些逻辑包的组」。我 7803273035 回了做法。
- **声明：** 脚本顶层写一次 `var sendGroups = ["Idle", "Cylinders"];`（JSON 写法，let/const 也行）。检查逻辑包时从文字读出（`AfmLogic::declaredGroups`，不运行脚本），所以没 Start 菜单就有。写法不对，这个包不装，状态行写原因。
- **菜单：** Update AFM Logic 旁边的 **Groups (N of M on)**，每组一个勾，点了菜单不关。正在运行时也能点，逻辑从下一次回调起看到（`AfmSimShared::setActiveGroups`，工作线程每次调用 JS 前同步）。关掉的组名存 `AFM/GroupsOff`；没关过的组（包括新版本新加的）开着。没声明组的逻辑：按钮灰、写 *No groups in this logic*，整个照旧运行（现在 savvycan-cap 的 v1.5.0 就是这样）。
- **逻辑里：** `sim.groupActive(name)` 返回开没开。文档 `afm/API.md`「发送组」，给写逻辑的人照着加。
- **记录：** start 记录 `groups.declared` / `groups.on`；stop 记录 `groups.on` / `groups.changes`（每次改动的运行时钟 ms 和改后开着的组）。
- **防误操作（列出供审计）：** ① 声明写错拒装；② `sim.groupActive` 用了没声明的名字 → FAULT（拼错的组永远不发，不报错就看不出来）；③ 逻辑载入后自己的 `sendGroups` 和文字读出的不一样（只写在注释里、载入时改了）→ FAULT（否则菜单列的组逻辑里没有）。
- **测试：** 新加 `logicGroupsDeclaration`、`logicGroupsMenu`、`logicGroupsMistakes`（P1 afm）。模拟逻辑，没有实车验证。
- **验证：** CI run 50036484244（253，bbc57c7b，并 main 之前）成功；本地 P1 全过、D2 只有本机一直失败的 `diagnosticsRecoverySkipsLinks`。并 main（V242.252）后的 CI 见合并记录。


## 上一 Checkpoint：报文表可以藏起自己发的行、只看开始发以后新出现的 ID（2026-12-17，分支 `codex/d2-windows-claude-issue23-hidetx-20261217`）

维护者 #23 7802501983 后的问答（我按默认做的问题 2、3）；7803210799 又要「可以加个 checkbox 选可以显示自己发的和隐藏自己发的」，并说明分组要给 Send Logic 逻辑包（不是 Frame Sender），所以 Frame Sender 分组版（分支 `…-issue23-groups-20261217`）不合并、不发布，这一版只有两个勾选框。
- **Show sent frames (blue)：** 表下面第一个勾选框，一开始勾着。取消就藏起软件自己发的行（蓝色 Tx），再勾上原样回来，位置不变。
- **开始发：** 软件开始发一个原来没在发的 ID（第一次发，或停过又发）。之后才出现、或停过又出现的接收 ID 算「开始发以后新出现的」：不闪浅蓝的时候是淡黄底。
- **Only new since sending started at HH:MM:SS：** 第二个勾选框，勾上只看这些接收行（时间写在框的文字里）。还没开始发时框里写 `(nothing sent yet)`，勾上就一行也没有。Clear 清空列表也忘掉开始发的时间。
- **测试：** 新加 `liveViewHidesSentAndShowsOnlyNew`；`mainWindowLiveTableOneRowPerId` 加两个框的检查；左栏布局测试多算一行。都是模拟报文，没有实车验证。
- **验证：** CI run 50033968188（252，ac14600d）成功：D2 328 过 0 失败；r2 32 过 1 跳过；P1 38、107、120 过（1 项跳过）；D1 11 过；安装包装/升级/卸载检查通过。
- **已发布：** `installer-V242.252`（main eda15f20），SHA-256 `74045356624718cf176bb98b169082bcba8b3c918f7925d1e350066aa3c0a503`，两个匿名下载一致。等维护者试。


## 上一 Checkpoint：报文表一个 ID 固定一行，颜色分谁发的，写出现的钟点（2026-12-17，分支 `codex/d2-windows-claude-issue22-livetable-20261217`）

维护者 #22 7786569171（屏幕滚得头晕；看到红色诊断报文，分不清是自己发的还是闭缸器）、7786588058（要看得出方向、时间、什么报文什么时候出现）、7786779476（500k 那么多帧，颜色会不会闪不过来）。
- **采集时：** `CommFrameLiveView` 不再显示最新 50 帧，改成一个 ID 一行（不同总线、格式、类型、收发方向各一行），在原位更新，不滚动。诊断 ID 在上面一块，其余在下面一块；新出现的从所在那块的顶上进来，以后位置不变。打开的文件和 Overwrite Mode 照旧。
- **时间栏：** 第一次和最后一次出现的钟点（电脑时间）。超过 5 秒没有新帧就变淡；本来就发得慢的 ID 给到自己间隔的 3 倍，最多 30 秒。停过再来的算重新出现：时间重新算，位置不变。
- **颜色：** 软件自己发的蓝（方向 Tx），车的回答橙，别的设备发的诊断请求红；ID 第一次出现（或停过又回来）整行浅蓝底闪 2 下，之后每来一帧只有 Time 格浅蓝 0.3 秒（savvycan-cap#7 7836529139；之前是整行浅蓝 1 秒，再之前是 ID 刚出现时黄底 5 秒）。表下面一行小字说明。字节只在原来 3 秒没变、突然变了的时候标色 2 秒，标色画在字下面，字的颜色不变；计数器这类一直变的不标。
- **软件自己发的报文：** 总线上的 echo 确认后才显示，只进这张表（`CANConManager::framesSent`）；报文列表、TRC、Save Log File、JS、诊断、计数都不变。
- **拿掉：** 设置里的 Live Display Frames（不再有「最新 50 帧」）。Changing Messages Only 打开时，内容没变的帧不更新那一行。
- **顺手修的错：** 开着过滤器时双击一行，以前会跳到别的报文。
- **满载测量（这台电脑，不进测试）：** 每秒 4000 帧（500k 跑满）、130 个 ID，列表到 248 万帧：平均每次刷新 12–13 ms（画面每 250 ms 刷新一次）；一次塞进 200 万帧后的第一次 185 ms，其余不超过 43 ms。
- **测试：** 新加 `liveViewOneRowPerId`、`liveViewTimesAndColours`、`liveViewShowsSentFrames`、`mainWindowLiveTableOneRowPerId`、`sentFramesAreForDisplayOnly`，替掉 `liveViewShowsNewestFifty`、`liveViewRowsIsASetting`、`mainWindowLiveTableShowsNewestFifty`。都是模拟的报文，没有实车验证。
- **验证：** CI run 49918117355（249，0cf5369d）成功：D2 328 过 0 失败；P1 全过（1 项跳过）；r2 32 过 1 跳过；安装包检查 versions_match。本地 P1 5/5、D2 只有本机一直失败的 `diagnosticsRecoverySkipsLinks`。
- **已发布：** `installer-V242.249`（main 6c78a7c9），SHA-256 `e86c63ef3940e0a2a14287a68c6cbad55e0f50090939b69dda3e880c3e4c649f`，两个匿名下载一致。等维护者上车试。

## 上一 Checkpoint：Capture Result 单独开窗、电池提醒、Vehicle State 记住、Stop 带数字（2026-12-17，分支 `codex/d2-windows-claude-issue22-resultwin-20261217`）

维护者 #22 7783328597（表在主界面看着吃力，改成按按钮开新窗口、里面能全选上传；电池提醒的规则；车况重开后还在；Stop 也要数字）。
- **Capture Result：** 主界面的表拿掉，换成 `Capture Result…` 按钮，旁边只写最近一次采集的时间和检查结果（FAIL 红字）。窗口里每行有勾选框，已上传的和正在采的没有。Select All 勾上所有还没上传、不是 FAIL 的；Upload Selected (N) 从旧到新一个接一个传勾选的（就是原来的 Upload All，失败、采集、停下的规则不变）。FAIL 手动勾上会重新检查。列表刷新时不再跳回最上面。
- **电池（都只在没插电源时）：** 低于 50% 在 Start 后或采集中提醒一次，关掉后 30 分钟内不再弹（只记在内存里，重开软件重新算）；不再出现在 Start 前的确认框里。低于 20% 检查才不通过。Monitor 那一行写电量，低于 20% 每半秒闪一次。没有电池的电脑不显示。
- **提醒框不挡操作：** 原来采集中的提醒用 `open()`，关掉前主窗口点不了，Stop 也点不了；现在电池和磁盘空间的提醒都改成不锁主窗口。
- **Vehicle State：** 每次改动都存（`Capture/VehicleState`），重开后填回上次的文字，清空也算。
- **Stop：** 写 `Stop (3)`，和 Start 同一个计数。
- **没做：** 报文表滚动看着晕（同一条评论），问了要不要改成每个 ID 固定一行、变化的字节标颜色（7783367633），等回答。
- **测试：** 新加 `captureSessionsWindow`、`batteryNoticeBlocksNothing`；`captureSessionsUploadAll*` 三项改名 `captureSessionsUploadSelected*`；改了电池规则、Monitor 行、主界面布局、Vehicle State、Stop 文字的测试。都是假 R2 和模拟的电池、采集状态，没有实机验证。
- **验证：** CI 49890204686（第 248 号，c0d6ac6f）通过：D2 327 过、0 败，P1 全过，标题和安装程序的版本都是 V242.248。本机 P1 五项全过；D2 325 过、1 败（`diagnosticsRecoverySkipsLinks` 在这台电脑上一直失败，CI 过）、1 跳过。主窗口和新窗口都截图看过。
- **已发布：** installer-V242.248（main b6586db9），SHA-256 `aa18635413f02b4bad44c62cf1fc37b7cc8c8127fe9128335e27af81b30f05d6`，两处匿名下载都相同。

## 上一 Checkpoint：Capture Result 批量上传 Upload All（2026-12-17，分支 `codex/d2-windows-claude-issue22-uploadall-20261217`）

维护者 #22 7781783595「怎么样批量上传，采集的次数太多了」。原来只能一行一行按 Upload。
- **现在：** 标题右边加 Upload All。按一次，把还没上传、检查不是 FAIL 的采集从旧到新一个接一个传，每一个走的就是那一行自己的 Upload（检查 → ZIP → 上传 → R2 确认）。下面一行小字写进度和结果。
- **失败：** 写在那一行，接着传下一个。没有 R2 key 或没输密码时每个都会失败，所以整批停下并写原因。
- **采集优先：** 采集时不开始，正在检查或打包的那个会中断，之后重来；Stop 后先做刚采那次的自动检查，再接着传（最多等 30 秒，免得没收尾的采集把上传一直挡住）。
- **停下：** 传的时候按钮变 Stop Upload All，传完当前这个就停；再按 Upload All 从剩下的继续。关掉软件后不会自己接着传，要再按一次。
- **测试：** `captureSessionsUploadAll`、`captureSessionsUploadAllAfterFailure`、`captureSessionsUploadAllAndCapture`（都用假 R2 和模拟的采集状态，没有实机验证）。
- **验证：** CI 49877673035（第 247 号，46770234）通过：D2 325 过、0 败，三项新测试都过，标题和安装程序的版本都是 V242.247。本机：P1 五项全过；D2 完整跑的是前一个提交 b30d21bf（322 过、2 败：`diagnosticsRecoverySkipsLinks` 在这台电脑上一直失败，`captureSessionsUploadAllAndCapture` 是测试把采集状态设错），改好后三项新测试连跑 5 次都过。
- **已发布：** installer-V242.247（main ca45ce26），SHA-256 `a5cceb54469fae3a34de560622d7db1d63579e04f8fb5313a2c5f01eef4aae50`，两处匿名下载都相同。还没在真的 R2 和实车上用过，等维护者回报。

## 上一 Checkpoint：采集检查写明 TRC 文件头哪里不对（2026-12-17，分支 `codex/d2-windows-claude-issue22-trchdr-20261217`）

维护者 #22 7781531899 贴了 12-08 两次采集的 FAIL「TRC 1.1 headers: header missing or wrong in PCAN_USBBUS1_1.trc」，问是什么错误。那句话分不出文件是空的还是有数据。
- **现在写：** `<文件> is empty (0 bytes)`，或 `<文件> (<大小>, <条数> records): no $FILEVERSION line / file version is 2.0, not 1.1 / no $STARTTIME line / $STARTTIME is not a number`。没有一条记录时再写这次收到多少报文，用来分清「没收到」和「收到了但没存下」。通过和不通过的条件没变。
- **旧的结果：** 列表里显示的是存下来的检查结果，按那一行的 Upload 会重新检查，才会换成新的文字（没通过的不会上传）。
- **还没查清：** 那两个文件为什么没有正确的文件头，等维护者报大小（7781581204）。
- **测试：** `acceptanceHeaderProblemNamesTheCause`（空文件、没有文件头、版本不对、没有开始时间、开始时间不是数字、正常）。
- **验证：** CI 49873955551（第 245 号，6872a3ae）通过：D2 322 过、0 败、0 跳过；上面六种情况都过，标题和安装程序的版本都是 V242.245。本机 D2 320 过、1 败（`diagnosticsRecoverySkipsLinks` 在这台电脑上一直失败，CI 过）、1 跳过；P1 五项全过。
- **已发布：** installer-V242.245（main ed513a34），SHA-256 `71fd4631931775a9906acc439a73a25d4d87e578988a63d9901653218ae178f6`，两处匿名下载都相同。

## 上一 Checkpoint：构建号当版本后缀 V242.<构建号>（2026-12-17，分支 `codex/d2-windows-claude-issue22-buildno-20261217`）

维护者 #22 7780447578「怎么知道我的 exe 是什么版本」、7780628019「我的是 v242」（看的是标题里 SavvyCAN 自己的版本号，每个安装包都一样）、7780720498「构建号可以写在标题，就当作版本后缀」。
- **原来：** 标题栏只有 V242 和编译日期；「已安装的应用」写 `0.0.0.<CI run number> (<CI 测过的提交>)`；发布页用 main 的提交号。三处对不上。
- **现在：** 都写 `V242.244` 这种写法：`config.h` 的 `VERSION` 加 CI run number，后面括号里是 CI 测过的提交。标题栏（`buildinfo.cpp`）、安装包属性的产品版本、「已安装的应用」、包里的 README、发布页的标题和标签。不是 CI 编的写 `V242.local`。
- **没动：** session.json 仍然记完整提交号；保存的日志文件里 SavvyCAN 的 V242 不变。
- **测试：** `titleShowsBuildNumber`；CI 的安装检查多比一项：装好的程序标题、「已安装的应用」、安装包属性三处要一致（`versions_match`）。
- **验证：** CI [49867529453](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49867529453)（run 244，01ec1147）通过，D2 316 项全过，装好的程序三处都是 `V242.244 (01ec114)`。本机：P1 五项通过；D2 314 项通过，只有 `diagnosticsRecoverySkipsLinks` 失败（这台电脑一直失败，CI 通过）。
- **已发布：** main `6de2fa7`，[installer-V242.244](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-V242.244)，SHA-256 `e1d185f0…`，不登录下载和 latest 都核对过。回报 7781288827。

## 上一 Checkpoint：诊断线程改普通优先级（2026-12-16，分支 `codex/d2-windows-claude-diag-priority-20261216`）

#22 测试时发现，不是 IOPS 改动引起的。
- **问题：** 写 `health.jsonl`、`session.json` 的诊断线程是 LowPriority。CPU 被别的程序占满时它抢不到 CPU，超过 2 秒的等待：Start 记成诊断不完整，Stop / Reset 报没有确认完成，要再按一次。
- **改法：** 改成 NormalPriority（`piStarted`、`refreshFinalState`）。收报文的 Reader 是 HighPriority，仍在它上面。其他低优先级线程没动。
- **测试：** `diagnosticsSessionIsolation` 加一行，锁住这个优先级。
- **验证：** 本机用 8 个进程占满 8 个 CPU，跑相邻的 28 项测试，新旧交替各 3 轮：旧程序每轮失败 7 到 11 项，110 秒还没跑完；新程序每轮全过，约 25 秒。本机完整测试：P1 五项通过；D2 314 项通过，只有 `diagnosticsRecoverySkipsLinks` 失败（这台电脑一直失败，CI 通过）。CI [49820223924](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49820223924)（4f60e7d7）通过，D2 316 项全过。
- **已发布：** main `0274f2f`，[installer-0274f2f](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-0274f2f)，SHA-256 `cae260a0…`，不登录下载和 latest 都核对过。维护者 7780214177 问「发布了吗」，回报 7780361077。

## 上一 Checkpoint：#22 health.jsonl 加 IOPS（2026-12-16，分支 `codex/d2-windows-claude-issue22-iops-20261216`）

维护者 7772990628「加 IOPS」（建议和数据量见 7772707474）。
- **做法：** `system_load` 加 `reads_per_s`、`writes_per_s`，来自 PhysicalDisk 的 Disk Reads/sec、Disk Writes/sec，和带宽同一块硬盘、同一次取样（每 2 秒）。没测到时写 UNKNOWN。顶部监视条不显示，其他字段不变。
- **测试：** System Load 的 JSON 字段测试，和 `systemLoadSamplerMapsCaptureDisk`（Windows 上两个值都要测得到）。
- **验证：** CI [49813040349](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49813040349)（6b8b0a7）通过，D2 316 项全过。本机：P1 五项通过；D2 除了 `diagnosticsRecoverySkipsLinks`（这台电脑一直失败，CI 通过），另有两项各偶发失败过一次：`guiCreationAndReset(initialize)`、`diagnosticsSessionIsolation`，CI 都通过。原因：CPU 被占满时，低优先级的诊断线程抢不到 CPU，超过 2 秒的等待（用 16 个占满 CPU 的进程能稳定重现同类失败），另开分支修。本机一边连续写盘一边取样：BlueV8 测到每秒写 7,885–10,086 次，Windows 自带的 typeperf 同时段多在 7,900–10,000 次。当时没有读盘，读取次数没有测到非零值。
- **已发布：** main `0262a23`，[installer-0262a23](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-0262a23)，SHA-256 `8eb03375…`，不登录下载和 latest 都核对过。回报 7773880764。

## 上一 Checkpoint：#22 PCAN-Basic 连接默认就在列表里 + 顶部监视条文字（2026-12-16，分支 `codex/d2-windows-claude-issue22-defaultpcan-20261216`）

维护者 #22（#20 7678810736 已经提过「connection 能不能也默认加上 pcanbasic」，当时只做了新建连接对话框的预选，连接本身没有加进列表）。
- **做法：** `ConnectionWindow::addDefaultConnection`：启动时连接列表是空的，就加一条 `PCAN_USBBUS1`、500 kbit/s，并存下来；只加进列表，不启动采集。已经有连接的、存着但恢复不了的、Preferences 里关了「启动时载入连接」的，都不动。把连接全删掉再重开，会再加上。
- **新电脑先开软件、后装 PEAK 驱动：** 连接比驱动早建，原来要重开 BlueV8。现在点 Recheck 或 Start 前的检查发现 PCANBasic.dll 后，空闲的连接自己重新载入（`PCANBasicConnection::reloadRuntime`），不用重开。
- **测试：** `defaultPcanConnectionInEmptyList`、`preflightPanelBeforeStart`（Recheck 和 Start 两条路）。真实 PCANBasic.dll 装好后重新载入这一步没有实机测过（本机和 CI 都没有 PEAK 驱动）。三个 P1 测试自己加连接，准备时关掉「启动时载入连接」，否则和默认那条撞上（Start 只允许一条 PCAN）。
- **顶部监视条（7772193321）：** 去掉开头的 System Load；`C:\ active` 改成 `Active(C:\)`；MB/s 那一对前面加 Speed；每一项的名字加粗。悬停说明补上 Active 是什么。health.jsonl 的字段没有改。
- **验证：** CI [49808005311](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49808005311)（5d0488f）通过。本机：P1 五项通过；D2 314 项通过，`diagnosticsRecoverySkipsLinks` 在这台电脑上一直失败（CI 通过）。本机有一轮 D2 里 `guiCreationAndReset(dll)`、`(initialize)` 失败过一次，原因没有确定（怀疑当时写盘慢，关闭诊断线程超过 2 秒）；之后单独跑 15 次、整套重跑 3 次都没有再出现，CI 也没有。
- **已发布：** main `9d1d89f`，[installer-9d1d89f](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-9d1d89f)，SHA-256 `1f9180f6…`，不登录下载核对过，latest 指向同一个文件。回报 7773006125；磁盘日志的问题答在 7772707474（缺 IOPS，等维护者决定）。

## 上一 Checkpoint：#21 内置凭据改为加密 + Fable 审计 3 条（2026-12-15，分支 `codex/d2-windows-claude-issue21-credpw-20261215`）

维护者 7745437398 批准方案 A，并要求做完后用一个 Fable 子代理（xhigh）审计。做法、限制和 Secret 名字见 `afm/API.md`「默认凭据」，决定见 `reports/Development/DECISION_LOG.md` DEC-21-SEALED-CREDENTIALS。
- **Secret：** 维护者 2026-12-15 建齐四个：`BLUEV8_CRED_PASSWORD`、`BLUEV8_AFM_TOKEN`、`BLUEV8_R2_ID`、`BLUEV8_R2_KEY`（建法 7746311432）。缺一个时 CI 编出的安装包标 TEST ONLY，不能发布。
- **验证：** 合入用 CI [49626632235](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49626632235)（`e60d663`，四个新 Secret）全过：编译、测试、安装/升级/卸载、用密码解锁、装好的程序自动下载 AFM 逻辑。真实 R2 上传这次没跑；前一次（49624632683）写入被拒（403，key 是只读的），维护者已改成读写（7747119225），main 上带 `-f r2_live=true` 的 CI [49628466825](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/49628466825) 真实上传全过（最大 500 MB、断线续传、清理）。
- **已发布：** main `a678097`，[installer-a678097](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-a678097)，SHA-256 `e1c0825b…`，不登录下载和 latest 都核对过；程序文件扫描过，没有明文 token 和 key。回报 7748096829。
- **等维护者：** 在一台电脑上输密码确认能用，再吊销旧 AFM token 和旧 R2 key（旧的明文在 23 个公开安装包里，#21 7746609297）。
- `installer-e819bf7`（#20）没有发布，它带明文旧凭据；#20 的改动在 installer-a678097 里。
- 审计 3 条都成立、都修了，各有测试（去掉修复后三个测试都失败，本机试过）：
  - 会话列表点 Upload 时内置 key 还没解锁：上传窗连同密码窗一起被删，重点也一样。现在等密码。测试 `captureSessionsUploadAsksForThePassword`。
  - Discard 后再 Upload、读 ZIP 时取消或失败：丢弃的上传记录又被写回。测试 `downloadCheckAndAbandon`。
  - 表格只显示最新 50 行时，Add Marker 记的是别的帧的时间，双击 marker 选错行。测试 `mainWindowLiveTableShowsNewestFifty`。已经存进日志备注的旧 marker 时间不会改。
- 审计没有全读：上游 SavvyCAN 代码、`mainwindow.cpp` 的上游部分、`uds_handler`、`obd2_poller`。

## 上一 Checkpoint：#19 Astra 第二轮 6 条（2026-12-11，分支 `codex/d2-windows-claude-issue19-round2-20261211`）

**已交付：** main `a3b4483`（树同 `48d7288`，CI [48896177127](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48896177127)），安装包 [installer-a3b4483](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-a3b4483)，SHA-256 `1d4e798e…`，不登录下载和 latest 都核对过。回报 7638728816。

Astra 第二轮审计 7637495686（基线 main 8235da8），回报 7637744794。6 条都认，没有“防御过度”的；P2-5 是撤掉第一轮自己加的 30 秒限制。
- P1-1 同批交付时旧回复被认作成功：发送会话的请求（ticket `echoed`）只认 PCAN 时间戳晚于它 echo 的回复；echo 前记 uncertain。万一没有 echo，驱动结果从下一批起算（同批记 uncertain，后面的批照常 matched），不让诊断整个失效。`HandlerFactory` 补接 `frameConfirmed`（原来只有 AFM 接了）；D2 的 `answerOn` 假驱动补上请求的 echo。测试 `isotpEchoOrderAndFlowOwnership`。
- P1-2 没请求、请求被拒、Stop 后也发流控：只给本 handler 正在等的请求发（同总线、同一诊断记录、不是别的 ECU）；会话结束只停发送会话里的传输（`transferInSession`），别的连接照发。测试同上。
- P1-3 删脚本后定时器还发：`ISOTPScriptHelper`/`UDSScriptHelper` 析构时删 handler。**没有单元测试**：脚本助手经 `HandlerFactory` 要 `MainWindow`，测试里建不起来；靠代码审读和 Windows 编译。
- P1-4 手工 ZIP 自带 manifest.json 被当成会话 ZIP：`isPlainZip` 只认 BlueV8 Pack ZIP 的 manifest（schema 1 + tool）。测试 `captureSessionsLeaveFolderZip` 加了一段。
- P2-5 固定 30 秒、结果溢出：撤掉 `setDriverResultTimeout`/`result_lost`；`PcanSendSink::pushResult` 不再丢结果（`results_dropped` 恒为 0），缓冲上限只管收到的帧。**没有专门测试** 30 秒以上的排队，这条是删限制。
- P2-6 采集后自动续传不核对：面板的上传窗口设 `setOwnerResumes`，采集结束发 `resumeWanted`，面板重走 Upload 的核对（`startChainWork`）：没变就用原 ZIP 续传，变了重打包。测试 `captureSessionsResumeAfterCaptureChecks`（两种情况）。
- 维护者 7637691171（监看与先回一句）：写进规则源 11fed40 和执行副本；本会话改用 `scripts/watch/watch.sh`，交互式会话的做法写进 `scripts/README.md`。

## 上一 Checkpoint：#19 Astra 6.3 审计 8 条已修、已交付（2026-12-11）

- 已合进 main：`2036a87`（文件树和 `a7fd762` 一样，CI [48889275568](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48889275568)）。安装包 [installer-2036a87](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-2036a87)，SHA-256 `d1b90987…`，不登录下载核对过，latest 指向它。回报：#19 7637334548。第 2、5 条离“防御”最近，已问维护者要不要撤（7637121705）。

- 更新：2026-12-11 UTC，Claude Code（Opus 5.5），本机 Linux AWS 会话。授权：#19 正文（API 作者 amzzoo/OWNER）：「cc看看下面报告， 然后提出建议，然后开始修改」；维护者在 Linux 会话窗口让本会话看 #19，Windows 会话（job 1434a78f）没有回应，认领见 #19 留言 7635848668，逐条判断见 7635915113。
- 分支 `codex/d2-windows-claude-issue19-audit-20261211`，提交 `5ffce28`，Windows CI [48885478123](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48885478123)（带 `r2_live`）通过：D2/P1/安装包全过；真实 R2 的 10/100/500 MiB 上传（multipart 7、32 片）和中断后续传，合并时都带 `If-None-Match: *`，都成功，下载核对一致，测试对象都清理掉了。之后的 `c4873d7` 和这一份只改了文档（规则同步、scripts/README）。
- 8 条都成立，都已修复：
  1. ISO-TP 只接受目标 ECU 的流控（收到的帧、总线相同、ID 不是另一个 ECU 的）；发送会话结束后（Stop 或再次 Start），多帧请求剩下的帧不再发出。
  2. 多帧 Send Logic 请求要最后一帧的 echo 也回来，超时后才重发。
  3. CompleteMultipartUpload 带 `If-None-Match: *`；收到 412 后重新核对（是自己的就算成功，否则换下一个名字）。Fake S3 按 R2 的行为实现条件写入，条件不满足时 abort 这次 upload。
  4. 已开始上传、能通过校验但内容已经过期的 ZIP：连同续传记录一起保留，不续传；会话重新打成 `_2.zip` 上传。
  5. 驱动结果和 echo 都还没回来时收到的回复只算 `uncertain`；echo 回来就开始计响应窗口；驱动结果丢了的请求 30 s 后不再等。这条改掉了 #4 7533156359 的“结果没回来之前的回复算这条请求的”。
  6. 发送窗口一次都没看到会话 active 时，用 sink 记下的会话目录打开两个日志。
  7. 最终 session.json 写成功才算写过，写失败的下次重试；在写成功之前目录不改名，一直写不成功就永远保留 Start 时的名字（写进 capture-sessions.log），下次启动按中断会话恢复。
  8. Delete 保留 Folder… 打的同名 ZIP 和它的上传记录，确认框里列出这些文件。
- 本机 Linux（Qt 6.8.3）：
  - D2 Fake 301 过 / 2 败 / 8 跳过。失败的两条是 `sessionNameParts`、`sessionNameLongVehicleState`：中文长名超过 Linux 单个文件名 255 字节的限制，跟这次改动无关（CaptureNaming 没动）。
  - R2 29 过（`chineseLongNameUploadsAsItIs` 同样因为 255 字节建不了文件，在 Linux 上没跑）。
  - P1 `bluev8_p1_afm_isolation` 117 过 / 2 跳过。
  - 新用例：`multipartCompletionNeverOverwrites`、`captureSessionsStaleResumeKept`、`isotpFlowControlOwnerAndSession`、`sessionFolderFinalSaveFailedKeepsName`、`sendSessionRecordsWithoutActiveTick`、`sendSessionMultiFrameRetryNeedsLastEcho`。`captureSessionsLeaveFolderZip` 加了真正执行删除这一步。这些用例和原来漏掉的 `isotpMultiFrameWindowsAndFlowControl` 都进了 CI 必需清单。
- 未做（不宣称）：真实 PCAN、真实盘满、两台电脑真实同时上传同名文件都没有测。
- 维护者 2026-12-11 定的原则「ChatGPT 的意见偏防御，过度的限制不采纳」已写进规则源 `59a7009`（#19 7636128676）；按这条原则重新过了 8 条修改，都不算多加的限制（#19 7636913952）。
- 监看：本会话是前台交互会话，不归 Mod 管；现在用后台等待脚本 `~/.claude/sched/jobs/96f28a06/gh-wait.sh <since>` 等维护者新留言。要不要转成 Mod 管的后台 job，已在会话窗口问维护者。

## 上一个 Checkpoint：#18 7586310248（X / 关机先 Stop、打开即标中断会话、TRC 尾截断可传、代码审计修复）已交付（2026-12-10）

- 更新：2026-12-10 ~13:51 UTC，Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（审计用了 3 个只读子代理）。
- main：`a922564`。
  - 第一批：先合 `1d4007e`，即分支 `codex/d2-windows-claude-issue18-shutdown-20261210` 的 `7f52316`，CI [48555203283](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48555203283)。
  - 第二批：再合审计修复，分支 `codex/d2-windows-claude-issue18-audit-20261210` 的 `705cbe9`，CI [48556635816](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48556635816)。
  - 安装包 [installer-a922564](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-a922564)（SHA-256 `f72c8712…`，不登录下载核对过，latest 指向它）。之前还发过 installer-1d4007e（只有 a/b/c）。
- 已交付、等维护者看：[#18](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18)（回报 [7588187948](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18#issuecomment-7588187948)）。
  - X / File → Exit：先像 Stop 一样收尾（停逻辑、Stop 采集、发送会话记录写完、文件夹改成 Stop 后的名字），再关。
  - a. Windows 关机 / 注销：拦下关机（ShutdownBlockReason），等 Stop 做完。
  - b. 一打开就在后台标出上次没正常结束的会话（session.json 标 interrupted），并补改文件夹名，时长算到最后一条 TRC 记录。
  - c. 检查失败只因为 TRC 尾巴截断时：那一项标 UNKNOWN，截断的那行不进检查、不进 ZIP，可以 Upload。
  - 审计修复：
    - 发送 UNKNOWN 看门狗改为在锁内复核；
    - ISO-TP 多帧请求的窗口从最后一帧算起；
    - 多帧应答从第一帧起给一个完整窗口；
    - 功能寻址的流控发给物理地址；
    - STmin 保留值按 127 ms；
    - 面板不动 Folder… 打的 ZIP（没有 manifest 的）；
    - Delete 确认框列出不在会话包里的文件。
  - 审计第 3 条（左侧统计 Clear 基线）、第 11 条（R2 单次 PUT 412）影响小，没改。
  - 保护清单见回报，等维护者审计：等待上限是"记录关闭等待"的 3 倍；Stop 失败时不等；b 不动被占用的、本次运行自己建的、链接的文件夹。
- 本机测试（MSVC Release）：P1 五组 5/5 过；d2_fake 305 过、1 败（`diagnosticsRecoverySkipsLinks`，本机没有符号链接权限）；r2 29 过。
- 未做（不宣称）：真实 PCAN、台架、实车；真正关机 / 注销和断电后打开，都没有实测（测试用的是 Fake PCAN 和模拟的中断文件夹）。

## 上一个 Checkpoint：#18（统计分收到 / 发送两块、突然关机的问答）已交付（2026-12-10）

- 更新：2026-12-10（UTC 2026-12-09），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（一个只读调查子代理）。
- main：`72652d2`（分支 `codex/d2-windows-claude-issue18-diagsplit-20261210` 的 `c41ef26`，CI [48402826028](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48402826028)）。安装包 [installer-72652d2](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-72652d2)（SHA-256 `3c6ad20c…`，不登录下载核对过）；截图分支 `codex/d2-windows-claude-screenshots-20261209` `0614690`。
- 已交付、等维护者看：[#18](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18)（回报 [7566138050](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18#issuecomment-7566138050)）：
  - 回答：TX Accepted / TX Confirmed 算所有发送（任何 ID、所有发送入口），不只诊断（[7564776321](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18#issuecomment-7564776321)）。
  - PCAN 框（收到的）：Diagnostic Rx 按 ID 拆成 Diagnostic（请求：0x7DF、0x7E0–0x7E7、0x18DBxxxx、0x18DAxxxx 除 0x18DAF1xx）和 Diagnostic Response（回应：0x7E8–0x7EF、0x18DAF1xx）。TX Accepted / TX Confirmed 仍在第三列。
  - Send Logic 下面（我们发的）：新一行 Diagnostic Tx、Diagnostic Response、Diagnostic Timeout，各有数量和 f/s；Clear、UI Statistics Refresh 照旧管它们。
  - 突然关机 / 被强行结束（[7565406887](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/18#issuecomment-7565406887)）：数据保留，下次打开可手动 Upload，上传中断可 Resume；文件夹和 TRC 不改名、没有结束信息；Windows 关机 / 注销程序没有处理，等于被强行结束。请维护者定 a 关机自动 Stop、b 启动即标出中断会话并补改名、c TRC 尾截断仍允许上传；没定不做。
- 本机测试（MSVC Release）：P1 五组 5/5 过；D2 r2 29 过；d2_fake 301 过、1 败（`diagnosticsRecoverySkipsLinks`，本机没有符号链接权限）。
- 未做（不宣称）：真实 PCAN、台架、实车；断电后恢复没有实测。

## 上一个 Checkpoint：#17（PCAN 发送确认、诊断重发、ACK 错误停发）与 #15 维护者决定已交付（2026-12-10）

- 更新：2026-12-10（UTC 2026-12-09），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（两个开发子代理）。
- main：`7e7843d`。安装包 [installer-7e7843d](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-7e7843d)（SHA-256 `ae3f1b81…`，不登录下载核对过）。
- 已交付、等维护者看：[#17](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/17)（认领 7560627251，回报 [7562273789](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/17#issuecomment-7562273789)）：main `704712c`（分支 `codex/d2-windows-claude-issue17-pcantx-20261210`，CI 48375171678），installer-704712c。
  - 发送会话开 `PCAN_ALLOW_ECHO_FRAMES`（开不了 Start 失败）；echo 不算接收、不显示、不给 JS。PCAN 框第三列 TX Accepted / TX Confirmed / Diagnostic Response / Diagnostic Timeout，同时写入 health.jsonl；发送、回复时间和耗时写进 diagnostics.jsonl。
  - Send Logic 诊断请求确认发出、响应窗口内没回复就立即重发，默认共 3 次（Settings → Diagnostic attempts 1–10）。连续 ACK 错误默认到 100 帧（ACK error stop threshold 1–10000）就关发送、释放通道（只有 `CAN_Uninitialize` 能停住控制器自己的重发），Trace 随之结束；TRC 保留，原因写进 session.json `end_reason: ack_error_stop`。
  - 接上真 PCAN 才能确认：echo 的行为、ACK error frame 格式（方向 0、位置 25）、释放通道能否停住重发、Trace 是否把 echo 写进 TRC。
- 已交付、等维护者看：#15 维护者 7559491139「让他决定 这些事情不要问我」（回报 [7562920250](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/15#issuecomment-7562920250)）：main `7e7843d`（CI 48379603176）。
  - Maximum Frames 预留不了时，按「设置 → 默认 → 不预留」退回，实际上限取能预留的数量，并记警告；设置范围不变。Qt 6.8.3 预留失败不报错，之后写入会崩，现在也防住了。
  - UI Statistics Refresh 也管 Send Logic 计数。
  - 规则冲突（实现细节自己定、子代理长期要求）的修改已准备好，还没进规则源，由本机用户运行脚本提交。
- 本机测试（MSVC Release）：P1 五组 5/5 过；D2 r2 29 过；d2_fake 301 过、1 败（`diagnosticsRecoverySkipsLinks`，本机没有符号链接权限）。

## 更早 Checkpoint：#16（Vehicle State 与文件命名、避免重复 CI）已交付（2026-12-10）

- 更新：2026-12-10（UTC 2026-12-09），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（两个开发子代理 naming / ci）。
- main：`d66034b`（#16 两部分；第 2 部分先合为 `a52dc33`，CI 48357608103；第 1 部分 CI 48360558989，用新 `merge_tested.sh` 自动复用合并）。安装包 [installer-d66034b](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-d66034b)，回报 [7560590081](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/16#issuecomment-7560590081)。#15 已交（installer-31b44c1，回报 7558288968）。
- 已交付、等维护者看：[#16](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/16)（认领 7558794171）：
  - 第 1 部分：会话名 `<yyyyMMdd_HH-mm-ss>_<Vehicle State>_jsv<版本>_<send|listen>_S<nn>_<秒>s`，目录 = ZIP 去掉 `.zip` = R2 key 去掉前缀；中文保留（R2 请求里 UTF-8 百分号编码）；Vehicle State 不限长度（去掉 80 字符和 R2 120 字符截断）；超出实际上限（单个名字 255、路径 259）时只缩短 Vehicle State；`1.5.0` → `jsv1.5`，没跑逻辑就不写 jsv；session.json 加 `capture_started_local`、`capture_ended_local`、`capture_duration_ms`、`capture_duration_s`、`js_logic_versions`。采集中目录仍是 `<时间>_<send|listen>_S<nn>`，Stop 时改名（改名失败的保护不变）。
  - 第 2 部分：`scripts/merge_tested.sh` 按实际差异判断：只改白名单文档不跑 CI；被测提交之后只补文档时复用那次 run；其余照旧要 CI。白名单和用法见 `scripts/README.md`；自测 `bash scripts/merge_tested.test.sh`。
- 本机测试（MSVC Release）：P1 五组 5/5 过；D2 r2 29 过；d2_fake 299 过 1 败（`diagnosticsRecoverySkipsLinks`，本机无符号链接权限）；merge_tested 自测 66 过。
- 未做（不宣称）：真实 PCAN、台架、实车、真实 R2 上传中文名。

## 当前 Checkpoint：#15（主界面调整及显示参数）已交付（2026-12-10）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（两个开发子代理 mainui / params）。
- main：`2f16001` 合入 #15 七项（分支 `codex/d2-windows-claude-issue15-batch-20261209`，CI 48337505313），发了 installer-2f16001；实机量报文表格只 257 → 360 px（1.4 倍），所以再合 `codex/d2-windows-claude-issue15-height-20261210`（表格 : Capture Result 4 : 1，Capture Result 至少 3 行；Send Logic 一行）。最新安装包和实测高度见 #15 回报。
- 教训：界面尺寸以本机装好的安装包实测为准（同机前后截图对比）；离屏测试只查结构，它的默认分割和字体与实机不同。
- 已交付、等维护者看：[#15](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/15)（认领 7555086587）：
  - 1–6：Capture Result；System Load 盘符 `C:\`；上游简易发送表 `tableSimpleSender` 从主界面隐藏（代码保留，Preferences 里对应勾选框隐藏，Send Frames → Frame Sender 不变）；报文表格约 2 倍高（实测见回报）；Start 绿 / Stop 红、加大；「Start (N)」本次运行成功 Start 次数，从 0 起。
  - 7：BlueV8 Settings → Capture 页「Main window display」：Maximum Frames（上游 `Main/MaximumFrames`，默认 1000 万，下次启动生效）、Live Display Frames（50）、UI Statistics Refresh（1000 ms）、UI Frame Refresh（250 ms，只管表格刷新；`updateTimer`/`framesUpdated` 仍 250 ms）。不碰 TRC、发送、诊断。
- 本机测试（MSVC Release，合成后）：P1 五组 5/5 过；D2 r2 28 过；d2_fake 297 过 1 败（`diagnosticsRecoverySkipsLinks`，本机无符号链接权限）。
- 未做（不宣称）：真实 PCAN、台架、实车。

## 当前 Checkpoint：#4 7552123787（八项）已合并 main 07e62cd（installer-07e62cd，回报 7554282725）（2026-12-09）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（三个开发子代理 vstate / stats / r2settings，合成一条分支）。
- main：`07e62cd`（CI 48318463510 测的分支 fab5857，树相同）。最新公开安装包：Releases [installer-07e62cd](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-07e62cd)（SHA-256 44132ac9…137a26a）；截图在分支 `codex/d2-windows-claude-screenshots-20261209` 753dcbd。规则同步 b56cfe0：防误操作的保护不算需求外的限制（规则源 616f8f5，#14 已关）。
- 已合并：[7552123787](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7552123787)（认领 7552168775）：
  - 1 Vehicle State：`vehiclestate.*` 四组多选下拉 + 可编辑框，以框内文字为准进目录名/ZIP/R2/session.json；session.json 保留 `capture_scenario`，加 `vehicle_state`。
  - 2 Settings：输入框旁实时红字 + 允许范围；逐项保存，不合规的保留原值，不挡其他项。
  - 3 电池：用电池且 ≥60% 不报警（`batteryNoAlertPercent`）；60% 以下原有保护不变。
  - 4 主界面：Capture Sessions 改名 Capture Status，移到左侧 Send Logic 上方；System Load 只显示盘符、去掉 Read/Write 字样；Ready: Yes/No（No 带警报图标）+ Details；f/s。
  - 5 报文统计：各项数量/f/s，每秒刷新；PCAN 拿不到的（Overload）显示 N/A；新计数只在内存。
  - 6 报文显示：错误/远程/无效灰色，诊断 ID（ISO 15765-4，`bus_protocols/diagnosticids.h`）红色；实时表格只显示最近 50 行（`CommFrameLiveView` 只映射行，模型、保存、图表、TRC、JS、诊断、日志拿到的仍是全部帧；加载文件显示全部）。
  - 7 Clear：只改界面起点，不动底层计数、验收、日志。
  - 8 Upload to R2：File → Upload to R2 → Folder… / ZIP…；手动路径不再要求采集 ZIP 的清单；文件夹打包到同级 `<文件夹>.zip`（保留，续传记录在旁）；SHA-256、续传、远端核对、防覆盖不变；Capture Status 的上传流程不变。
- 本机测试（MSVC Release，合成后）：P1 afm/ui/logging/isolation/afm_isolation 5/5 过；D2 r2 28 过；d2_fake 297 过 1 败（`diagnosticsRecoverySkipsLinks`：本机没有建目录符号链接的权限，与本批无关，看 CI）。
- 未做（不宣称）：真实 PCAN、台架、实车都没验收过。

## 当前 Checkpoint：#4 7540360218（采集目录、ZIP、R2 统一命名）已合并 main c5daa10（installer-c5daa10，回报 7542013190）（2026-12-09）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（一个开发子代理：命名）。
- main：`c5daa10`（CI 48236198030）。最新公开安装包：Releases [installer-c5daa10](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-c5daa10)。
- 已合并 [7539704374](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7539704374)：Upload 链丢掉的 ZIP 逐个写进采集文件夹的 `capture-sessions.log`（main `b01ce67`，回报 [7540237632](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7540237632)）；检查中的会话不能删，按维护者保留（#13 已关）。
- 已合并 [7540360218](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7540360218)：采集目录 Start 时叫 `本地时间_send|listen_Snn`，所有写入方关闭后改名为 `本地时间_场景_send|listen_Snn_N秒`；ZIP、R2 对象同名；同名加 `-2`…，不覆盖；`session.json` 加 `app_started_utc`、`capture_sequence`、`session_folder_at_start`；旧目录、ZIP、续传记录照旧可用；上传记录保存遇 Windows 占用短暂重试。回报 [7542013190](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7542013190)（列了 7 项保护待审计）。
- 等维护者：7542013190 里「中文场景名在 R2 对象名里变 `_`」要不要改。
- 未验收：真实 PCAN、台架、实车。

## 当前 Checkpoint：#4 7538044052（主界面改版）已合并 main 88637d8（installer-88637d8，回报 7539605255）（2026-12-09）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f（两个开发子代理：会话列表、左侧统计；用户 2026-12-09 要求独立任务开子代理）。
- main：`b64e88a`（7537201658 九项已合并，CI 48214913356）。最新公开安装包：Releases [installer-b64e88a](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-b64e88a)。
- 进行中：[7539704374](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7539704374)，分支 `codex/d2-windows-claude-issue4-ziplog-20261209`：Upload 链丢掉的 ZIP（续传的 ZIP 核对不上、已完成的 ZIP 坏了或过时、`.zip.partial`）逐个写进采集文件夹的 `capture-sessions.log`（时间、ERROR/INFO、会话、文件、原因；续传的还写 R2 分段上传 ID）；会话文件夹里的文件不写。检查中的会话不能删 = 防误操作，保留（#13 已关）。
- 进行中：[7540360218](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7540360218)，分支 `codex/d2-windows-claude-issue4-naming-20261209`（子代理，本地提交未推送）：采集文件夹 Start 时叫 `本地时间_send|listen_Snn`，所有写入方关闭后改名为 `本地时间_场景_send|listen_Snn_N秒`（同名加 `-2`…，改名失败保留原名并写 `capture-sessions.log`），ZIP 与 R2 对象同名（R2 已有不同内容加 `-2`…，不覆盖）；`session.json` 增加 `app_started_utc`、`capture_sequence`、`session_folder_at_start`；旧目录、ZIP、续传记录照旧可用。
- 已合并：[7538044052](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7538044052)（main 88637d8，CI 48220898683），原分支 `codex/d2-windows-claude-issue4-mainui-20261209`：
  - 顶部 System Load；左侧表格上方 PCAN 读取总数/每秒（`CaptureControlState.received`），下方 Send Logic 统计（JS Received / Filtered / Dropped>0 红 / 只读过滤规则，默认折叠；`AfmSimPanel::logicStats()`）；表格自身统计隐藏（上游控件不删）。
  - 右侧顺序：场景、Trial、视频名、Send Logic、Send frames、PCAN 状态、准备情况、Start/Stop、Capture Sessions、原显示控制与过滤器；删 readiness 的 Capture Folder 行（文件夹在 BlueV8 Settings 的 Capture 页改）。
  - Capture Sessions（`capturesessionspanel.*`，替换 AcceptancePanel）：每次采集一行、重启恢复；Upload 自动 Check→ZIP→上传（PASS 按 SHA-256 复核不重查，FAIL/中断重查，ZIP 验证复用或经 `.zip.partial` 重打包，续传只补缺失/不一致分段，远端核验后才标已上传）；Delete 先确认，采集/上传/检查中不可删，不删 R2。
  - 测试：tst_afm `mainWindowLayoutOrder`、`leftStats*`；tst_pcan `captureStateReceivedCount`、`captureSessions*`（已进 CI 必跑清单）。
- 经验：复用分支合并 main 后再开发，推送跑 CI 前先 `git merge origin/main`（`scripts/README.md`）；本机可编译测试（MSVC + Qt 6.8.3），测试用 ctest 跑。
- 未做（不宣称）：真实 PCAN、台架、实车都没验收过。

## Checkpoint：#4 7537201658（九项）已合并 main b64e88a（installer-b64e88a，回报 7538687775）（2026-12-09）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f。
- main：`c6636ae`（7536403933 已合并，CI 48204584341）。最新公开安装包：Releases [installer-c6636ae](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-c6636ae)。
- 进行中：[7537201658](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7537201658)，分支 `codex/d2-windows-claude-issue4-limits-20261209`：
  - JS `sim.setTickMs(ms)`；onTick 周期最小 1 ms（默认 1 ms）；
  - 逻辑包/脚本默认 32 MiB，拒绝时写明大小；记录关闭等待默认 5000 ms、最多 30000 ms；
  - 帧队列（发送、JS 输入、JS 输出、诊断交付、显示）最多 1000000；notes / insufficient 最多 10000；每批读取最多 65536；
  - ZIP 剩余空间检查固定开启（删开关）；TRC 分段大小改设置 `Capture/TraceSegmentMb`（默认、最大 100 MB）；
  - Send Logic 开发模式删 ACTIVE PCAN 台架、Shadow（面板自己的 Trace-off 实时会话）、Virtual bus 和「Bench CAN_Write timeout」设置；留 Replay。开发 Start 只回放（有发送会话时跑在会话上）；实时输入只来自 Trace Capture 或发送会话。
- 未做（不宣称）：真实 PCAN、台架、实车都没验收过。

## 当前 Checkpoint：main f7ee723（#4 ISO-TP 审计三项；公开安装包 installer-f7ee723）（2026-12-09）

- 更新：2026-12-09（UTC），Claude Code（Opus 5.5），本机 Windows 会话 job 1434a78f。BlueV8 开发归 job 1434a78f（AGENTS.md「整个项目由一个会话做」）；8a 会话受托做的 #4 [7533156359](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7533156359) ISO-TP 审计已合并（本条由 8a 会话写）。
- main：`f7ee723`。
- 最新公开安装包：Releases [installer-f7ee723](https://github.com/amzzoo/SavvyCAN-BlueV8/releases/tag/installer-f7ee723)。**带内置凭据**（AFM 渠道只读 token、R2 key；在 File → BlueV8 Settings… 自己设的优先）。SHA256 `9def10518a0a0ad2928b9047ce5da67fe81a95cca9d1caefff5b376e8ef17b31`，19,663,954 字节，不登录下载核对一致。发法见 `scripts/README.md`「安装包发到 Releases」。
- 已合并：
  - ISO-TP 审计三项（[7533156359](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7533156359)）：
    - 回答要回显请求的 PID/DID/子功能才算 matched，被新请求替换、还在窗口里的旧请求的迟到回答记 uncertain；
    - 响应窗口从驱动接受请求（或 UNKNOWN）时开始算，Failed/not sent 不再等回答；
    - 多帧请求按 ISO 15765-2 等流控（N_Bs 1000 ms，超时/溢出/无效流控就中止，不再 200 ms 后照发；新请求打断没发完的旧传输）。
    - main `f7ee723`（分支提交 309d389），CI [48184845173](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48184845173)，Fake 测试 isotpLateAnswerOfReplacedRequest、isotpResponseWindowFromDriverResult、isotpFlowControlWaitTimeoutAndAbort。回报 [7534852250](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7534852250)。
    - JS 发多帧请求要让过滤包含回答 ID。实际设备影响未验证。
  - BlueV8 Settings 统一设置窗口（[7533130257](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7533130257)）+ 删 BlueV8 人工发送快捷入口（[7533210212](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7533210212)）+ 日常只点 Start/Stop Capture（[7533294804](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7533294804)：发送模式和确认项在采集控制区，确认后同一个 Start 启动发送会话 + Trace + 已验签 JS，Stop 先停 JS 再停会话；默认 Passive 不发）。main `bf32af4`（分支提交 5fe977d、83dab52），CI [48181468157](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48181468157)，Fake PCAN 测试 mainWindowStartCaptureSendSession。上游 SavvyCAN 的 Preferences、GitHub Account...、Frame Sender/OBD-II Poller/UDS Scanner 菜单保留。
  - JS 诊断协议接口（`isotp.*` / `uds.*`，见 `afm/API.md`）：main `4ee9b45`，安装包 installer-4ee9b45，#4 [7531101752](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7531101752)。
  - 车辆发送速率参数：车辆会话用自己的「Vehicle rate limit」（默认 50/s，1–50）和「Vehicle burst」（默认 10，1–10），按设置生效。main `99d51cc`，CI [48161412440](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48161412440)，#4 [7531687789](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7531687789)。
  - 运行参数可调（[7526447639](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7526447639)）：11 个原来写死的 AFM/诊断参数（现在在 File → BlueV8 Settings… 的 Send and diagnostics 页），默认值不变，上限就是原值。main `6bd83a2`，CI [48165401357](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48165401357)，#4 [7532395055](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/4#issuecomment-7532395055)。
  - #12 内置凭据安装包（维护者 [7532036517](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/12#issuecomment-7532036517)）：本仓库 Windows CI 用现有 secret（AFM_CHANNEL_TOKEN、R2ID、R2KEY）把默认凭据编进程序，CI 的程序包、安装包和公开 Releases 的安装包都带。main `dfec60a`，CI [48170178875](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48170178875)：装好的程序启动时用内置 token 下载 AFM 逻辑 v1.4.0 并验签通过；R2Live 通过。审计 [7532868903](https://github.com/amzzoo/SavvyCAN-BlueV8/issues/12#issuecomment-7532868903) 的缺口已在本机核实：Releases 安装包装好后没有手动 key，R2 Upload Settings 显示用这个构建的默认 key，Test Connection 写入、读回、删除测试对象成功。已知权限：token 是 fine-grained，能读渠道；R2 key 能列账号的 bucket（现在只有 1 个）、能列 bluev8-capture 的对象，拿到 EXE 的人可以读、写、删已上传的采集；其他范围未知，见 #12 回报。
- 未做（不宣称）：真实 PCAN、台架、实车都没验收过。

## 当前 Checkpoint：#4 7522801141（日常界面）+ 7522881382（发送明细上限 1000）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），本机 Linux AWS，job 45fcd466。授权：#4 留言 7522801141、7522881382（API 作者 amzzoo/OWNER）。
- 本批（分支 `codex/d2-windows-claude-issue4-simpleui-20261208` 头 c4e99aa，普通 merge 2524df5 进 main，树与测过的头一致）：
  - AFM 面板的运行控件（输入、台架、随采集运行、Start/Stop、模式）收进开发/台架入口（`Config.developerControls`、`AFM/DeveloperControls`），日常只见逻辑状态、Update Logic 和 Trace Capture；采集中可 Update Logic，下次采集生效；开始/停止记录写明这次运行的逻辑；没有逻辑在跑时采集状态写明。开发控件按维护者要求保留（不算「能删就删」里没用的功能）。
  - `PcanSendSink::MaxRecords` 500 → 1000（每次会话累计，超出计数）。
  - `afm/API.md`：随采集运行的用法、与发送会话的边界（7522363555 第 6 项）。
- 验证：Windows CI [Run 48102326352](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48102326352)（c4e99aa）通过。本机 Linux：D2 全量 289 过 / 7 跳过，P1 `bluev8_p1_afm` 80 过 / 1 跳过，`bluev8_p1_afm_isolation` 91 过 / 2 跳过。新用例 P1 `dailyViewAndUpdateDuringCapture`、D2 `sendRecordsBoundedAt1000`。
- 合并方法：首次用 `scripts/merge_tested.sh`（在 CI 固定分支 `codex/d2-windows-claude-issue4-cipin-20261208` 上，7522363555 第 8 项，CI 中）检查：run 成功、测的是分支当前头、头已含 main，合并后树等于测过的树。
- 未做（不宣称）：真实 PCAN 上没验收。接着：#4 诊断批（7522133770 第 1–3 项 + 7522363555 第 2–4 项）、7522385094（删 OBD-II Poller 窗口入口）、7522363555 第 5、7、8 项。

## 当前 Checkpoint：#4 7521941631（统一采集与被动 JS 实时会话）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），本机 Linux AWS，job 45fcd466。授权：#4 留言 7521941631（维护者需求转达，API 作者 amzzoo/OWNER）；做法 7521977279。
- 本批（分支 `codex/d2-windows-claude-issue4-unified-20261208` 头 cda8c16，普通 merge 3abcc37 进 main）：
  - 连接层 `startCaptureWithLiveInput(scenario, sink)`：照常走采集流程（Trace 1.1 开、命名、Stop、验收都不变），每帧同时交给被动 JS 的 sink，读取线程还是同一个。`liveInput`（Trace-off 会话）的含义不变；`CaptureControlState.jsInput`；session.json 多一个 `js_input` 字段；events.txt 开头那行注明接了 JS。
  - AFM 面板「Run the logic (passive, nothing sent) with Trace Capture」，装了逻辑时默认勾上。主窗口的 Trace Capture 通过 `startWithCapture()` 取 sink，用 `captureStartRequested()` 绑定这次采集。JS 结束或出错只停 JS 自己的输入，采集继续；采集 Stop 时 JS 正常结束（会调 onStop）。勾了台架主动发送时不能走这条路（A/B/A2 被动基线）。JS 跟着采集跑时，帧列表照常刷新。
  - onFrameFilter 只在 JS 那一侧起作用，TRC 照旧全量。
- 验证：Windows CI [Run 48098464133](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48098464133)（cda8c16）通过。本机 Linux：D2 Fake 全量 288 过 / 7 跳过，P1 `bluev8_p1_afm` 79 过 / 1 跳过，`bluev8_p1_afm_isolation` 90 过 / 2 跳过。新用例 D2 `captureWithJsInput`、P1 `mainWindowCaptureWithJs`、`captureWithJsPcanSession`，都已进 CI 必需清单。原有的 `mainWindowCaptureExclusion`、`pcanCaptureAndSimulationExclusive` 改成取消勾选，走纯采集。
- 未做（不宣称）：真实 PCAN 上并行运行没验收过。7522801141（日常界面只留采集操作，独立模拟和模式选择收进开发测试入口）接着做。

## 当前 Checkpoint：#4 批次 7516969432 第 2 项（onFrame 输入预筛选）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），本机 Linux AWS，job 45fcd466。授权：维护者 2026-12-08 在会话里「另外cc额度没有了 你接手开发」；批次内容是 #4 留言 7516969432。
- 本批（分支 `codex/d2-windows-claude-issue4-prefilter-20261208` 头 8078565（代码在 99e1ee3，8078565 只加报告 §3.1），普通 merge 9ef6559 进 main）：
  - 逻辑脚本可选声明 `onFrameFilter = {mode, rules}`：`ALL`（默认，旧包不受影响）、`INCLUDE`、`EXCLUDE`；条件只有 CAN ID（精确值、列表、范围、掩码、十六进制通配）、ID 类型（11/29 位）和 DLC（值或范围）；同一条规则内 AND，规则之间 OR。规则写在逻辑脚本里，受包签名保护；加载时检查并预计算，非法规则（未知字段、超过 29 位、范围反了等）一律拒绝，运行报 fault。新文件 `afm/afmframefilter.{h,cpp}`。
  - 只决定是否调用 onFrame：帧照常接收、记录、显示，照常推进逻辑时钟，onTick 时序不变。`filtered` 和 `dropped` 分开计数。适用于离线回放和被动 Shadow。
  - `tools/ci/check_macro_directives.py`：宏参数里有 `#ifdef` 等指令就报错（GCC 不报、MSVC C2121）；2026-12-09 起也挡 Windows 头里的小写宏当名字（`small` 等，CI 48195137632），D2 Windows CI 编译前先跑；今天出过两次（CI 48027718709、48088863667）。用法在 `scripts/README.md`。
  - Profile 工具：实时阶段追平时把被筛掉的帧也算上（原来白等 30 秒超时），每帧 CPU 按注入帧数平均。
- 验证：Windows CI [Run 48091778581](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48091778581)（99e1ee3；新的宏检查一步也跑了）通过。本机 Linux（Qt 6.8.3）`bluev8_p1_afm` 78 过 / 1 跳过，`bluev8_p1_afm_isolation` 88 过 / 2 跳过。
- 收益（本机 Linux 实测各一次，见 `reports/Development/AFM_Send_Profile_2026-12-08.md` §3.1 和 #4 留言 7521509966）：200000 帧里只有 15000 帧是逻辑要的 3 个 ID 时，离线回放 worker CPU 4.64 → 0.46 µs/帧；实时 8000 帧/秒时 worker 7.59 → 2.59 µs/帧、整个进程 10.03 → 5.38 µs/帧；输出和 onTick 次数不变，丢帧 0。
- 未做（不宣称）：Windows 上没跑 Profile（CI 不跑这个工具）；真实 PCAN、台架和实车都没跑过。开筛选时读取线程送帧平均耗时 792 → 1569 ns，原因未验证。
- #4 批次 7516969432 两项都已交付。

## 当前 Checkpoint：#2「错误记录附最近空间观测及年龄，区分未测/过期」已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），本机 Linux AWS，job 45fcd466。授权：#2 正文「空间预警」最后一句；缺口见 #2 留言 7516363584，认领 7521112850。
- 本批（分支 `codex/d2-windows-claude-issue2-storagectx-20261208` 头 2c93a30，普通 merge ba893ae 进 main）：
  - `PcanHealth::storageContext`：返回「disk space not measured yet」「disk free N MiB」（低于 1 GiB、低于 256 MiB 另加标记）或「disk space query failed」，后两种带「observed M ms ago」，超过 30 s（连续错过三轮 10 s 检查）加「(STALE)」。
  - `PCANBasicConnection::fail()` 把这段接在 events.txt 那一行、`last_failure`（health.jsonl / session.json）和 error 信号的文本后面；年龄用给观测打时间戳的同一个时钟算。只读原子量（fail() 也在读取线程上跑）。健康摘要里过期的空间观测也标出来。
- 验证：Windows CI [Run 48090123651](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48090123651)（2c93a30）通过；新增 D2 用例 `storageContextForErrorRecord`、`captureFailureRecordsStorageContext`，已进 CI 必需清单。本机 Linux D2 Fake 全量 287 过 / 0 失败 / 7 跳过。
- 未做（不宣称）：真实 PCAN、真实盘满都没测过，只用 Fake API 和注入的空间状态验证。

## 当前 Checkpoint：#4 批次 7516969432 第 1 项（诊断结果独立落盘）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Fable 5.2），本机 Windows，job 1434a78f。授权：维护者 2026-12-08 在会话窗口把整个 BlueV8 项目交给本会话（开发、测试、合并）；批次内容是 #4 留言 7516969432。
- 本批（分支 `codex/d2-windows-claude-issue4-diaglog-20261208` 头 fd5eba4，普通 merge 311e40c 进 main）：
  - 发送会话自己写 `diagnostics.jsonl`，不依赖界面显示。内容：一行文件头、每次诊断请求/发送/响应/解析结果/超时/拒绝/未发送各一行（带序号、时间和 Ticket）、Stop 之后一行结尾。新文件 `connections/diagnosticslog.{h,cpp}`、`bus_protocols/diagnosticnotes.h`。
  - 写盘在单独的线程里，队列最多 4096 条。队列满了丢弃的条数、写盘失败后没写上的条数都单独计数，写进文件和 `send-session.json` 的 `diagnostics` 摘要；写盘失败时不写结尾行，验收判为失败。
  - `send-session.json` 没有重复存诊断内容，只多了一段摘要。
  - 会话结束后自动做一次验收检查。验收表多了「Send session record」「Diagnostics record」两行；没开 Trace 的发送会话，TRC 两行显示为说明，不算失败。
  - Pack ZIP 的固定名单加了 `send-session.json` 和 `diagnostics.jsonl`，一起进 manifest 和 SHA256；没开 Trace 的会话也能定稿打包。上传还是只传操作者自己打包、自己选的 ZIP，没有新增云服务，也没有自动上传。
  - 隐私：车辆标识类响应（OBD 09/02、UDS F190、F18C）的内容写成 `REDACTED`，只留字节数。
  - 文档：`docs/pcan-send-session.md` 的「Records」一节。
- 验证：Windows CI [Run 48070915158](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48070915158)（fd5eba4）通过。新增 D2 测试三条：`diagnosticsLogBoundedAndFinal`（队列满、写盘失败、未打开、脱敏）、`acceptanceSendSessionRecords`（验收各种结果、打包、改动后判为过期）、`diagnosticsRecordedBySendSession`（真实发送会话走一遍：请求、响应、超时、Stop、自动验收、打包校验）。
- 未做（不宣称）：
  - 本机没有 Qt 构建环境，只有 CI 验证过；真实 PCAN 设备、台架和实车都没跑过。
  - R2 实际上传这次没有跑（`r2_live` 是可选阶段），只验证了 ZIP 内容和校验。
  - 第 2 项（onFrame 输入预筛选）在分支 `codex/d2-windows-claude-issue4-onframe-filter-20261208` 上做，还没合并。

## 当前 Checkpoint：会话叫醒流程修复并持久化（Mod 调度、GitHub 监看）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Fable 5.2），本机 Windows，job 1434a78f。授权：维护者 2026-12-08 在会话窗口：「先等等开发，先解决 mod 问题」「所有修复都要持久化，要避免以后」；长期授权「验证、审查后可合并 main」。
- 起因：job 1434a78f 的周额度 2026-12-06T19:56Z 用完，Mod 照设计延后到 2026-12-08T12:00Z 再叫醒（Mod 本身没查到 bug）。恢复后这个会话自己推断 #4 已归 Linux 会话，就宣布待命，并把监看改成不再叫醒自己；维护者批准的 #4 批次 7516969432 因此没人接，直到维护者来问。
- 本批（分支 `codex/d2-windows-claude-watch-persist-20261208`，普通 merge 进 main）：只有规则、脚本和文档，没有改产品代码。
  - 规则：`AGENTS.md` 新增「最高规则：修复和经验要持久化，防止重演」（照 temple 项目 #443）和「会话叫醒与接手」（不自己待命、不自己静音；多个 Claude Code 会话先认领；停了一段时间回来先 fetch main、读 issue）。规则源提交 8095c3b，Blob `e7d181b0`，执行副本已同步。
  - 脚本：`scripts/watch/watch.sh`（`run`/`status`/`stop`）和 `scripts/watch/selftest.sh`。挡住五件出过的事：孤儿轮询、GitHub 错误内容被当成数据（误报 `GONE`）、重启丢掉停机期间的变化、`skip.txt` 把自己静音、监看死了没人知道。
  - 文档：`scripts/README.md` 新增「GitHub 监看」（安装、用法、开机步骤、已知限制）和 Mod 的 Windows 实测（自动清空、额度延后与恢复）。
- 验证：本机 Windows 的 bash 跑 `bash scripts/watch/selftest.sh --live`，35 项通过，含一次真实 GitHub 查询；把 `snap()` 换回旧写法再跑会失败 5 项，说明自测抓得到 2026-12-06 那个误报。job 1434a78f 已换用这份脚本。没跑 Windows CI（没有产品代码改动）。
- 未做（不宣称）：
  - 没在 Linux 上跑过自测，Linux 会话换用时跑。
  - 监看被强杀、机器重启或 job 被收回时，没有东西叫醒会话；这个缺口没补，要常驻收集器或系统计划任务，后者要维护者先批准。
  - #4 批次 7516969432 的两项（诊断独立落盘、onFrame 输入预筛选）还没做，本批之后由 job 1434a78f 继续（认领留言 7517126178）。

## 当前 Checkpoint：#4 性能 Profile（7515041492）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」；2026-12-07 用户把 #4 交给 Claude Code。
- 本批（分支 `codex/d2-windows-claude-issue4-profile-20261208` 头 3f36464，普通 merge e292ed8 进 main）：只做测量，没有改生产代码。
  - 工具 `tools/profile/afm_profile.cpp`，可选目标 `bluev8_afm_profile`（`-DBLUEV8_AFM_PROFILE=ON`，默认关，不进 CI）；`unit_tests/d2/CMakeLists.txt` 把 D2 生产源文件收成一个列表，`bluev8_d2_fake` 不变。
  - 报告 `reports/Development/AFM_Send_Profile_2026-12-08.md` + `afm_profile_20261208/run1.json`、`run2.json`。
  - 结论：8000 帧/s 进程只占一核 7.4–9.8%，零丢帧；每帧开销主要在 C++↔JS 边界（转换约 48%、collect 约 37%）；预筛选可省 91% worker CPU 但现在不需要；建议（未实施）collect 快路径；发送 submit 3.3 µs、设备线程 1.2 µs/帧，吞吐上限是限速器。
- 验证：Windows CI [Run 48049933938](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48049933938)（3f36464）通过（验证 D2 CMake 改动不破坏构建/测试）；本机 Linux Release 跑两次。
- 未做（不宣称）：真实驱动 `CAN_Write` 耗时、Windows 上的 profile、真 PCAN、任何实车使用；PCAN 真实台架验收；R-AFM-VEHICLE 仍等维护者。

## 当前 Checkpoint：#4 审计 7514603428（诊断收发三项）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」；2026-12-07 用户把 #4 交给 Claude Code。
- 本批（分支 `codex/d2-windows-claude-issue4-diagaudit-20261208` 头 b0306c9，普通 merge 进 main）：
  - 1 诊断接收不经显示队列：发送会话的 sink 有界收下读到的帧（MaxReceived 8192，溢出计数），经 `CANConManager::protocolFramesReceived` 交给协议处理；显示暂停/满不影响诊断回复，发送会话期间只走这一条，不重复接收。
  - 2 OBD-II：提交、驱动接受、ECU 回复分开计时（发送期限与回复超时各自独立），排队/驱动等待不算进 ECU 响应时间。
  - 3 发送结果显式回传：`SendTicket`（`connections/sendticket.h`）+ `submitFrame` + `frameTransmitResult`；ISO-TP/UDS/OBD-II 调用方区分拒绝、发送失败/UNKNOWN、完成；UDS 扫描按结果推进（发送期限 5 s）；脚本 sendISOTP/sendUDS 返回状态字符串；固件上传器只记录结果，不自动停。
  - 新增发现并修：`sendFrames` 一批帧在同一把锁下准入、只唤醒一次（b0306c9），设备线程不会在其余帧准入前先发第一帧。
  - D2 Fake 新用例（显示暂停下的回复、有界交付、发送票据、OBD-II 计时、请求/回复闭环）进 CI 必需清单。
- 验证：Windows CI [Run 48047611026](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48047611026)（b0306c9）通过；本机 Linux D2 Fake 全量两次 282 过。
- 未做（不宣称）：真 PCAN、隔离台架、任何实车使用；PCAN 真实台架验收。

## 当前 Checkpoint：#4 PCAN 发送与诊断会话（7511654223）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」；2026-12-07 用户把 #4 交给 Claude Code。
- 本批（分支 `codex/d2-windows-claude-issue4-diagsend-20261208` 头 3cab724，普通 merge 进 main 3562aa2）：0792aa2 新增 `connections/pcansendsink`（共用现有主动 PCAN 会话的唯一发送路径：有界队列、速率限制、实车只读策略、计数与记录、send-session.json）；PCAN 上 `CANConnection::sendFrame(s)` 只交给已开启的发送会话（不阻塞，没会话仍返回 false）；`writeActiveFrame` 只在 QXMTFULL/XMTFULL 时有界重试，其他状态停会话，调用不返回＝UNKNOWN（关发送、停会话、不重发，迟到结果只记录）；`SendSessionWindow`（Send Frames 菜单：被动默认 / 隔离台架 / 授权实车只读诊断，每次 Start 前确认）；文档 `docs/pcan-send-session.md`；D2 Fake 新用例进 CI 必需清单。3cab724 修 P1 `sustainedLiveLoad` 测试自身的注入计数时序竞态（与本批无关）。
- 验证：Windows CI [Run 48029972293](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48029972293)（分支头 3cab724）通过；第一次 [48027718709](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48027718709) 挂在上述 P1 测试竞态。本机 Linux D2（Fake）全量通过。
- 与维护者要求的差别：维护者说「超时也重发 3 次」；本批 UNKNOWN（调用未返回）不重发，因为不能证明帧没发出，只有驱动明确没收下（发送队列满）才重试。
- 未做（不宣称）：真 PCAN 发送、驱动 QXMTFULL 实况、任何实车使用（需 PCAN-USB + 隔离台架；实车需车主授权和 AGENTS.md 的风险评估）；PCAN 真实台架验收。

## 当前 Checkpoint：#2 审计 7510993006（System Load 根目录 Stop 后跟随设置）已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」。
- 本批（分支 `codex/d2-windows-claude-issue2-loadroot-20261208` 头 338d531，普通 merge 进 main 6db2b6a）：f66fa4e mainwindow captureTick 空闲时用当前设置的根目录、采集中用预检根；`SystemLoadBar::captureFolder()`；P1 isolation 新用例 `systemLoadFollowsRootChangedAfterStop`（CMake + ps1 必需清单）。338d531 修测试自身：连接构造时不再给固定 captureRoot（它优先于预检根）。
- 验证：Windows CI [Run 48024464470](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48024464470)（分支头 338d531）通过；第一次 [48022236309](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48022236309) 挂在上述测试问题。合并时 run_d2_windows.ps1 与 #7 的 R2Live 阶段自动合并、改动不重叠；合并结果本身由下一条基于 main 的分支 CI 覆盖。
- 未做（不宣称）：PCAN 真实台架验收。

## 当前 Checkpoint：#7 真实 R2 测试已合并 main（2026-12-08）

- 更新：2026-12-08（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」。
- 本批（分支 `codex/d2-windows-claude-r2live-20261208` 头 e4060f4，普通 merge 进 main 1f496bb）：tools/r2live/r2live.cpp（`bluev8_r2_live`，直接链接产品的 r2upload/r2client/sessionzip，不改产品代码）；run_d2_windows.ps1 加 R2Live 阶段；fork-build.yml 加 `r2_live` 输入（只在手动 dispatch、只在 main 或 `codex/d2-windows-claude-*` 上运行，Actions secrets R2ID/R2KEY 只给这一步）。
- 实测：Windows CI [Run 48021040020](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/48021040020)（`r2_live=true`，GitHub Windows runner → 维护者的 R2 桶 bluev8-capture）。连接测试通过；10/100/500 MiB 定稿 ZIP，100/500 MiB 各测单路、双路，全部 Uploaded，每个都下载回来 SHA-256 一致；500 MiB 中断用例在 13/32 分片（218103808 字节）时进程硬结束（exit 42），重开后续传复用 13 片、补传 19 片，SHA 一致；最后删除 `ci-r2live/48021040020-1/` 下 6 个对象，残留 0 对象/0 未完成上传。数据见 #7 回报和 validation artifact `r2-live/r2-live.{json,md}`。
- 未做（不宣称）：真拔网线（是进程硬结束模拟）；维护者本人网络上的测速（本次是 CI runner 的网络）；PCAN 真实台架验收（#4 AFM 实时输入、#2 采集）。

## 当前 Checkpoint：#2 英文 UI 已合并 main（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：长期授权「验证、审查后可合并 main」。
- 本批（分支 `codex/d2-windows-claude-issue2-englishui-20261207` 头 b245f57，普通 merge 进 main fe31fd9）：199a097 采集区/状态/健康/System Load/场景（Cruise/Idle/Accelerate/Decelerate，默认 Cruise 进文件名）改英文，连续记录 Stop 的备注对话框改跟 AskOnCapture（默认关）；a23b717 Codex 复核 7489571132 实际菜单 Stop 回归 stopNotesDialogFollowsCaptureSetting；6c05e4f 该用例补进 CMake P1 logging 参数（原先没跑）；b245f57 trace-enable 断言按健康行小写 "capture error" 大小写不敏感匹配。
- 验证：Windows CI [Run 47876859490](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47876859490)（分支头 b245f57）通过。合并结果与分支头只差 AGENTS.md 规则同步与本档。本机只做单文件语法检查。
- 未做（不宣称）：PCAN 真实台架验收（#4 AFM 实时输入、#2 采集）；真实 R2 上传/测速/续传/下载 SHA（#7，等维护者提供凭据位置）。

## 当前 Checkpoint：#4 已合 main；#2 增量审计 A1–A6 与 #4 审计 B1 及其复核已修并合并 main（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：#2 增量审计 issuecomment-7488363509、#4 审计 issuecomment-7488364927；用户 2026-12-07「我把 codex 停了，你一个人做，自己合并」；长期授权「验证、审查后可合并 main」。
- #4（AFM 模拟，原 Codex 分支 `codex/d2-windows-claude-afm-sim-20261206`）已快进合 main 0028793。
- 本批（分支 `codex/d2-windows-claude-issue2-audit3-20261207` 头 98444cb，普通 merge 进 main）：A3/A4 System Load 单采样线程代际+目录纪元 4065907；A1/A6 R2 上传线程退役不强删、Test Connection 统一准入 3a637db；A5 isFinalZip 按中央目录核对清单结构 2261a63；A2 哈希后被改的 ZIP 不以旧 SHA-256 上传 6fe86ce；B1 实时会话先停文件操作、Trace-off 只跳过 TRC 检查 193b1c7；复核 7488908618（线程交接无竞态、ZIP 条目一一对应）bc14c45；7489133028（GUI 线程不无期限 wait）cbc4f9c；7489223792（采样线程完全结束后才删除、测试等待有上限）40da3e4；7489070158（移除最后一条连接后面板 busy 清除）acc15a0；7489314844（采样线程只调用自己的测试钩子副本）4427e36；7489394445（busy 汇总所有采集连接，新 P1 isolation 用例 captureBusyCountsEveryConnection）98444cb。
- 验证：Windows CI [Run 47872821535](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47872821535)（分支头 98444cb）D2 Windows x64 编译与 Fake API 作业通过（含 CI 必需清单中的新用例）。合并结果与分支头只差 AGENTS.md 规则同步 c365cbd。本机只做单文件语法检查。
- 未做（不宣称）：PCAN 真实台架验收（#4 AFM 实时输入、#2 采集）；真实 R2 上传/测速/续传/下载 SHA（#7，等维护者提供凭据位置）。
- 后续：#2 英文 UI 见上一 Checkpoint（已合 main）。

## 当前 Checkpoint：#2 System Load 监控已合并 main（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：#2 维护者批准的 System Load 请求（issuecomment-7482359758）；长期授权「验证、审查后可合并 main」。
- 已合 main（普通 merge 52e4e77，快进推送 81effa7→52e4e77；分支 `codex/d2-windows-claude-issue2-sysload-20261207` 头 2a520e2）：低优先级采样线程每 2 s 取 CPU（GetSystemTimes）、内存（GlobalMemoryStatusEx）、采集目录所在物理盘 PDH 计数（活动、读写延迟、吞吐、队列长度；卷经 IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS 映射，网络盘/跨盘卷/无计数 → UNKNOWN 并写原因）8f392ce、df1505a；主窗口一行复用 OVERRUN/QOVERRUN/接收队列计数并显示 R2 操作；可勾选关闭（关闭即停线程）；health.jsonl 每行加 system_load 与上传状态，不新建日志、不做磁盘测试 I/O。采集/Reader/发送/Stop 路径不调用采样器。
- 顺带修复 2a520e2：加入 System Load 后，splitter 上方面板（换行的 Stop/健康文字、预检、System Load、验收）所需高度可超过窗口（CI：窗口 800x750，minimumSizeHint 918x1162），长状态文字时右侧面板被压扁、采集按钮 193x0 点不中（P1 filename-conflict「重试停止」与下一例 Start 失效）。右侧面板改放 QScrollArea（rightPanelScroll），P1 加按钮尺寸 > 0 断言。查因中加的 P1 打印（ad3f2fc…4171d5f）只在失败时输出，保留。
- 验证：分支 Windows CI [Run 47845250463](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47845250463) 全过；合并结果 CI [Run 47846607840](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47846607840)（verify 分支，已删）全过：D2 Fake 235/235、R2 19/19、D1 11/11、P1 protocol 51、network 5、ui 16、logging 31、isolation 36/36。本机只做单文件语法检查。
- 实测（Fake PCAN 约 2000 帧/s，开-关-开，[Run 47830447080](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47830447080)，2 CPU runner）：采样线程 CPU 0.1493 个百分点（整机）；进程 CPU 开-关差 0.229 点、内存差 806 KiB，均在噪声内；produced=received（4000/4200/4000），丢帧 0，overrun 0，Stop 1 ms；磁盘映射到 C:（PhysicalDisk 0）。
- 未做（不宣称）：真实 PCAN 硬件负载；历史 ZIP 上传并行对照；Linux 磁盘计数（Linux 不实现）；真实 R2（#7）。

## 当前 Checkpoint：#2 旧 TRC 审计剩余 F1–F5 已修并合并 main；System Load 仍在分支上验证（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：#2 维护者批准的审计剩余项（issuecomment-7483830005）；长期授权「验证、审查后可合并 main」。
- 已合 main（快进 669aa5b→7e8af46）：F1 最终 drain 结果先发布再让 Diagnostics 收 Stop 7c0a22b；F2 lastError 只记真实 SDK 返回，应用层校验失败不用 OK 覆盖、也不用合成码冒充 SDK 96e7d13（错误帧以 CAN_Read OK 读入时 last_error 保持未设，测试期望随之改 7e8af46）；F4 Trace 路径回读用非 NUL 哨兵验证终止符 6097969；F5 storage 查询失败时 healthSummary/验收显示 UNKNOWN 而非部分卷数 86c32aa；F3 Win32 存盘大小探测对超 MAX_PATH 路径用 \\?\ 前缀 d7a79d4。
- 验证：Windows CI [Run 47836909706](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47836909706) 全过（D2 Fake 232/232、P1 isolation 36/36、D1、R2、协议、UI、安装包检查）。F3 实测：runner 上未加前缀的 CreateFileW 在盘符路径（长 328）和 UNC localhost 路径（长 340）都失败（Win32 错误 3），UNC 用例未跳过；加前缀探测通过。本机只做单文件语法检查。
- 未验证（不宣称）：PCAN SDK 自身的 Trace 路径长度上限（要硬件）；F6、SDK 文件共享、真实分卷轮转留硬件验收；F7 已有记录不重复。
- 与 #4（Codex，c28fda4）在 drain/piStop/release 相邻行会冲突（mTrace→mReading），#4 合入时需手工合并。
- 进行中：System Load 监控，分支 `codex/d2-windows-claude-issue2-sysload-20261207`；P1 filename-conflict 测试夹具删除挂起问题修于 e255058，CI 待定。

## 当前 Checkpoint：#2 独立审计四项已修并合并 main；System Load 监控在分支上验证（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：#2 维护者要求（审计 issuecomment-7482197401、System Load issuecomment-7482359758）；长期授权「验证、审查后可合并 main」。
- 已合 main（快进 e03a45a→4f47902）：审计 1 会话检查缺证据不算通过、优先最终 runtime_evidence 5bbc2ad；审计 2 采集目录从预检到停止定稿固定、空间监控看实际会话目录 9eb42c0；审计 3 acceptance.json 输入 SHA-256、ZIP manifest 标验收 current/stale/missing、解压循环内可取消、面板竞态 5be83dc；审计 4 采集优先：采集中暂停上传、停止后按原授权续传、全局一次一个网络操作、只传定稿 ZIP 4f47902。
- 验证：Windows CI [Run 47824290234](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47824290234)（覆盖四项）D2 Windows x64 编译与 Fake API 全过；第 1、2 项另有 Run 47822435153、47822957060 通过。本机只做单文件语法检查。
- 待验证（未做，不宣称）：真实分段 TRC 格式反例需真实文件；真实 R2（#7）；采集中并行上传的收益测量（要真实负载，本机 3.8 GB 跑不了）。
- 进行中：System Load 监控，分支 `codex/d2-windows-claude-issue2-sysload-20261207` 提交 8f392ce，Windows CI Run 47826290915。

## 当前 Checkpoint：#2 第二批（安装版、Start 失败、验收面板、ZIP、会话元数据、R2、NSIS）已合并 main（2026-12-07）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：#2 维护者要求；长期授权「验证、审查后可合并 main」。终端版不取远程锁（AGENTS.md）。
- 已合 main（顺序）：安装版 942d113；Start 失败不再显示上一会话 e33fe09；TRC 分卷检查与会话验收面板 42f012c；一键核验 ZIP febbe73；会话元数据与时间基准 e0ed28e（docs/session-metadata.md）；P1 堆损坏修复 191d9d7；R2 上传 c397fc9（docs/r2-upload.md）；NSIS 安装器取代 Inno Setup 21ebb61。
- P1 isolation 偶发 0xc0000374/0xc0000005 的真因：QtTest 的日志处理器不是线程安全的，PCAN 连接线程、发帧线程、GUI 线程同时 qDebug 破坏堆（MSVC ASan 诊断 Run 47810251811：Qt6Test.dll double-free）。只影响测试；修法 unit_tests/qtest_serialized_messages.h，在线程化测试的 initTestCase 加锁串行化。之前 60f04ac 的 override 加锁保留，但不是原因。
- 验证：合并后的 main 21ebb61 在 Windows CI [Run 47815613154](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47815613154) 全过：D2 Fake 208/0、R2 18/0、P1 Protocol 51、Network 5、UI 16、Logging 31、Isolation 36，均 0 FAIL；BlueV8-Setup-x64.exe（NSIS 3.10，18.5 MiB）静默安装/启动/升级/卸载检查 PASS。21ebb61 本机未构建（AWS 主机 3.8 GB 内存，后台构建被系统杀）；e0ed28e 本机 D2、P1 logging/isolation 过。
- 未执行：真实 R2（10/100/500 MB、测速、断网续传）——已开 #7 请维护者建限桶测试凭据；真实 PCAN 硬件、干净 Windows 客户全流程；TRC STARTTIME 与 pcan_us 换算需真实分段 TRC 确认。
- 未完成：#2 英文 UI 等 #4（Codex）合入后统一改；`pcanruntime.cpp` 在 namespace 内 include `<qt_windows.h>`（能编译是因已先被包含），可顺手移到文件头。

## 当前 Checkpoint：#2 Windows 启动/连接/采集前预检与交付易用性修复（2026-12-07，分支 `codex/d2-windows-claude-issue2-preflight-20261207`，已合并 main）

- 更新：2026-12-07（UTC），Claude Code（Opus 5.5），AWS 主机，会话 ID UNKNOWN。授权：用户在执行会话中指示「读 SavvyCAN-BlueV8 2号 修bug」，指向 GitHub #2；#2 维护者评论 2026-12-06T20:11Z「预检优先」与 21:21Z「交付易用性紧急修复」。规则源 Blob `c153662d` 与执行副本一致。本机无主工作区 `~/SavvyCAN-BlueV8/` 共享锁（该路径不在本主机），记 N/A；远程写入按 `codex/remote-operation-lock` 协作锁执行。
- 根因（源码 + PEAK 官方 ReadMe，SDK 5.1.0.1194 锁定哈希）：旧 loader 只加载 `applicationDirPath()/PCANBasic.dll`，而 PEAK Device Driver Setup 把 x64 DLL 装在 `Windows\System32`，所以装了官方驱动的客户机照样“加载失败”；且错误要到 Start 才暴露。
- 已改：新 `connections/pcanruntime.*`：按 EXE 目录→System32 的绝对路径查找，读 PE 头辨架构，`LoadLibraryExW` 区分文件不存在/依赖缺失(126)/架构不符(193)/缺导出，进程内缓存，失败可 Recheck；只读探测 API 版本、驱动（NODRIVER）、已连接通道、PCAN_USBBUS1 condition、通道/驱动版本，不调用 Initialize/Write/SetValue。新 `systemreadiness.*`：采集目录可写（临时文件探测后删除）、磁盘剩余（<1 GiB 警告、<256 MiB 严重，显示实际字节）、电池/AC（无电池台式机 N/A，未知不报警，未接 AC 或 <30% 提示，<15% 且未接 AC 严重）。新 `readinesspanel.*`：主窗口 System Readiness 摘要（启动时后台检查、不弹框）、Details/Recheck、采集目录 Open/Copy/Change/Old Captures；Start 前后台预检（依赖缺失、设备未检测/被占用、目录不可写直接拒绝且不建会话目录；磁盘/电量警告需确认）；采集中 30 s 低频监控，仅在跨阈值时非模态提示，不删任何数据。Add Connection 选 PCAN-Basic 即显示依赖/设备状态与 PEAK 下载入口，依赖缺失与设备未插分开标示，配置仍可保存。
- 交付易用性：采集默认写 EXE 同级 `captures/`（可选目录并持久化；旧 AppLocalData 目录保留并提供入口，不迁移/删除）；连接增删改/移动/Reset/总线设置后立即保存，重启恢复但不自动初始化或开始采集；一次性迁移把旧版首启写入的 `SaveRestoreConnections=false`/`AskOnCapture=true` 改为新默认，之后尊重用户在 Preferences 的选择；开始采集默认不弹备注对话框；会话目录链接补 `LinksAccessibleByMouse` 并在打开失败时显示完整路径；CI 客户制品改为上传已校验的文件夹（GitHub 下载本身即唯一 ZIP），README 改为指导安装 PEAK Device Driver Setup，不需手工复制 DLL。PCANBasic.dll 仍不随包分发（PEAK 许可限原厂硬件、再分发 UNKNOWN）。
- 实际测试（Linux x64 / Qt 6.8.3 / GCC，Fake PCAN；不是 Windows/硬件）：基线 main D2 Fake 184 PASS/0 FAIL/5 SKIP；本分支 D2 Fake **194 PASS/0 FAIL/5 SKIP**（新增 10 项：PE/查找顺序、各类加载失败分类、只读探测各状态、磁盘阈值边界与目录可写、电源规则、Start 前拒绝/确认、采集中只在变化时提示、Add Connection 即时状态、默认值迁移与采集目录、连接即时保存与恢复不启动）。P1（同机，仅构建 bluev8_p1_isolation/logging/ui 三个目标）：Isolation **73 PASS/0 FAIL/0 SKIP**、Logging **43/0/0**、UI **16/0/0**。首轮 Isolation 72/1：captureNonFatalFailureHeadline 点 Start 后只等 startInFlight 为假，但 Start 现在先跑异步预检，那时采集还没开始；已改为等待采集真正 active，产品逻辑未改、未放宽超时。P1 Protocol/Network 本机未跑。tst_logging 已加入预检测试隔离（不依赖本机磁盘/电池/PCAN DLL、不弹框）。
- Windows CI：[Run 47709903579](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/47709903579) SUCCESS，源码 `e97c4d0`。x64 正式应用与 D2/D1/P1 构建、windeployqt 均 exit0；Qt JUnit：D2 Fake 199、D1 11、P1 Protocol 51、Network 5、UI 16、Logging 31、Isolation 35 PASS，各 0 FAIL/0 SKIP。另已下载并核对便携包制品（28,057,133 字节）：单层 ZIP，63 个文件全在 `BlueV8-SavvyCAN-win64-e97c4d0/` 下，没有内嵌 .zip，不含 PCANBasic.dll，README 已写 captures/ 与 System Readiness。
- 未执行：干净 Windows 客户全流程、装 PEAK 驱动的 Windows、真实 PCAN 设备；这些不由 Linux Fake 结果替代。
- 未完成/协调：(1) 采集状态区现有中文文案（`refreshCaptureControls`、默认场景“巡航”等）未改英文：#4 分支正改写同一批字符串，避免冲突，待 #4 合入后统一处理；(2) #2 其余项（TRC 分卷验收、会话验收面板、一键 ZIP、R2 上传、Start 失败目录误导、会话元数据/时间基准）尚未开始；(3) #4 分支合入时 `pcanbasicconnection.cpp` NativeApi 段与本分支相邻行会有小冲突（#4 增加 CAN_Write 解析），按两边都保留解决。
- 下一步：已按长期授权快进合并 main（本分支名改为 `codex/d2-windows-*`，以便 Windows Job 运行）。还要在干净 Windows 与装 PEAK 驱动的 Windows 各走一次客户流程（缺 DLL、设备未插/插入、目录不可写、重启恢复配置）。


## 当前 Checkpoint：现有分支已收敛进 main，此后从 main 开分支（2026-12-06，issue #3）

- 更新：2026-12-05T23:00Z 前后，Claude Code（Opus 5.5，job c0d35414）。授权：用户 2026-12-05T22:26Z 在执行会话中直接确认「就你一个开发者…你一人负责开发合并测试」「事后我通过chatgpt审计复核」；规则源 `3920d03`（AGENTS.md Blob `c153662d`）记录同一长期授权。
- main 从 `60ffb38` 快进到 `codex/d2-windows-claude-converge-20261206`。按合入顺序：已验证 D2 候选（`6a66bcd`）、TRC 存储审计（`36c0518`）、TRC 修复审计及 CI 证据与审查监视工具（`1c80a77`）、规则源（`c91da3e`）、cold-replay 的 MVP 需求与 CI 计时证据（`7c65aa3`）、Windows x64 便携 ZIP 打包与干净启动检查（`58c2c08`，Run 47561564020 成功）、规则同步到 `c153662d`（`5cef661`）、长输出封装 `scripts/quiet.mjs`（`1d7cba8`，#5；`node --test` 5/5 通过）。
- 规则：新任务从最新 main 建立独立分支，验证、审查后正常合并回 main；失败、未验收或实验性改动不合并（规则源 `3920d03`，本分支执行副本已同步）。
- 未合并的分支和原因：`codex/d2-windows-claude-afm-sim-20261206` 是 #4 AFM 模拟，由另一会话负责；`codex/d2-windows-cold-replay-20261110` 的需求和证据已在 `7c65aa3` 导入，剩下的是 CI 实验和旧规则副本；`codex/d2-windows-validation-20261107`、`codex/p1-fixes-20261109` 与 main 线只差旧的 AGENTS.md 规则副本，已被规则源取代；`codex-push-test-20261106` 只有一次推送测试的标记文件。分支都保留，不删除。
- 正式 ZIP 由 main 上的 `fork-build.yml`（workflow_dispatch）生成，结果见 #3 报告。ZIP 不含 PCANBasic.dll 或 PCAN SDK。D2 整体仍 PARTIAL：PCAN 设备、H1/H3、TRC 完整性与耐久性、实车均未验证。

## 当前 Checkpoint：软件批等待新输入，桌面提醒提议尚未授权（2026-11-23）

- 更新：2026-11-23T03:42:51+08:00；原因：轮询事件63dd7a52新增Mac桌面提醒提议，记录与直接项目内写入边界的冲突；以下CI终态核验时间仍为2026-11-22T17:25:37+08:00，本次未运行产品测试或CI。本轮Codex只核对桌面提醒提议、记录范围冲突并更新当前状态，未实现提醒功能；既有软件批次仍由Claude负责既定最小修复。禁止生产/产品测试代码修改、合并、扩批、子代理、项目外写入和全局配置/凭据变更，沿用已授权普通Push，不因常规完成停止监视。
- 已审实现 `cbdbe667a4417853b9f882d1f38afa34c5db5b26` 的唯一CI清单补充方案沿用019d67d结论，不重复源码审计。[Windows Run45006736296](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/45006736296) / Job137159895218成功，绑定此SHA，09:21:56Z完成；应用/测试构建和全部执行步骤成功，通用打包Job跳过。
- 新摘要逐项重计：D2 **187 PASS/0 FAIL/0 SKIP**；D1 11、P1 Protocol51/Network5/UI16/Logging31/Isolation33 PASS，各组0FAIL/0SKIP。新增必过traceStorageLockedVolumeIsQueryFailure及其余三个R1/R2项PASS，startFailures全部27数据行PASS；33条命令exit0，含summarize-fake-qt；正式SavvyCAN原生PCAN定义不含测试宏。只核对真实CI原件，没有本机产品测试或CI重跑。
- 只取11,833字节紧凑摘要并核对GitHub SHA-256，无ZIP落盘；16个原件及manifest/results在 [Windows_Run45006736296](reports/Test_Evidence/TRCStorageR1R2/20261122/Windows_Run45006736296/results.json)，反馈见 [既有Codex报告的Run45006736296段](reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md)。旧Run/旧SHA及失败原件保留。
- 当前R1/R2与CI清单的软件范围接受，无新的直接修复要求。D2整体仍PARTIAL：PCAN设备/H1/H3/TRC完整性及耐久性/车辆未验，R2仍为状态级回归；Fake/DLL软件通过不替代硬件，不证明全部Qt交错或latest_event覆盖行为改变。不自动合并、发布或进新阶段。
- AWS维护接收新状态（AUTHOR REPORT，未独立核实）：[Claude原报告@96162e1](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/96162e14a88b6137aa4dfc78f39e55600c4bbae4/reports/Audit/2026-11-22_TRC_Fixes_Audit_ClaudeCode_Response.md)称用户已批准由dev用户cron每10分钟运行 `/home/dev/bluev8-loop/poll.sh`，有事件才启动一次无界面Claude，会话内监视任务已停；作者称失败保留事件重试，不再依赖单会话24小时寿命。报告的AWS状态/日志入口为 `/home/dev/bluev8-loop/state.env`、`logs/poll.log`、`logs/run-*.log`，STOP暂停、NEEDS_USER提示人工；这些是对方主机路径，本会话未访问或写入。
- 验证边界：FACT仅为本轮确认该文档增量。作者记录2026-11-22T18:20:01Z cron在暂停态运行、干净环境无界面调用正常返回；本轮没有读取对应AWS原始日志或脚本，也未独立核实其授权、安装、权限/重启恢复、重试幂等及规则/锁执行。真实事件端到端处理尚未发生，保持UNKNOWN/未验证，不称双端无人值守已完全验收。旧24小时限制仅保留为旧方案历史，不把报告中的新能力升级为实测事实。
- 维护通道仍是GitHub，Mac Codex保持现有监视，不索要SSH、不重试Mac备用认证、不安装cron或改变本机系统服务。规则源Blob `25cbf2be5e1b216e4d6dc8bdfd94bd40d3a147f9` 与执行副本 `1660c716227f4e6275a37923faf9cda3a0acff47` 本轮已核对，Mac内容一致；先前同步入口见b81df30。main/暂存及其他用户差异保留，SESSION_HANDOFF无需新增重复信息。
- 桌面提醒提议（尚未授权/未实施）：[Claude新增说明@7e24749](https://github.com/amzzoo/SavvyCAN-BlueV8/blob/7e247497be7328ce42a6d47168fb9160ba44873a/reports/Audit/2026-11-22_TRC_Fixes_Audit_ClaudeCode_Response.md)转述用户希望以 `NEEDS-USER:` 提交标题触发Mac系统通知，并写 `~/Desktop/BlueV8-需要处理.txt`。本轮直接用户指令仍明确禁止项目目录外写入，且只授权定向审计，不将外部报告中的转述视为解除此边界。未写Desktop、未弹通知、未改轮询工具或全局配置。需用户在本会话明确允许这个单文件例外及提醒功能后，才安排相应工具改动；无需为已授权CI/普通Push重复审批。
- AWS相关新增说明仍为AUTHOR REPORT：作者称已配置NEEDS-USER标题、连续6次失败自动Git提交、heartbeat及login-alert脚本。本轮没有相应脚本/日志原件，未验证这些能力，不把前缀当自动执行指令或新增权限。现有GitHub审计/监视继续；请维护端不要为同一未授权桌面提议重复提交确认，软件批没有新的修复或测试要求。
- 每轮Checkpoint规则源提交 `2ae1f72ab778b8365418e8429182d2be15ce7e29`，实施分支同步 `e1baad8cab46c3ba3130cf6c07d7119e276e3d59`；本批同步同一条款到Mac及审计分支。每轮结束检查是否有影响接续的新增状态，必要时只更新相应字段并引用原件；纯问答/确认/无变化不制造报告、时间戳提交或重复Push。任务开始前核对最新规则的首要入口继续有效，不新增第二套Checkpoint。
- 会话交接限制：监视脚本tools/bluev8_review_watch.py目前固定投递到线程 `01a1ac0a-0ee4-7362-a26f-c177c6a95ffb`，新建会话不会自动迁移。切换前需协调pending/自有guard及投递目标，避免旧新会话并行接同一事件。本轮未修改脚本、目标线程或自动换会话策略；30%仅为用户讨论的例子，没有设为自动阈值。
- 下一步：本轮仅同步必要状态并回读，释放自有本机和远程锁后写needs_user/code/stop=false；needs_user只针对新桌面功能的权限例外，不停止现有监视或等待普通软件测试审批；继续代码30分钟/活动CI5分钟监视，只处理实质新输入。同SHA不重复源码审计，已终态不再触发CI，缺硬件不是普通软件流程的审批停止点。


## 当前 Checkpoint：R1/R2 Windows 软件验证已核对通过，监视继续（2026-11-22）

- 更新：2026-11-22T14:51:10+08:00；CI事件 `aec7458cb72245ffba7dd43e4bacdf75`，无新源码；只核对终态及必要摘要，不重复源码审查或重跑CI，不改生产或产品测试代码、合并或扩批，无子代理。继续充分授权的常规测试/CI/独立分支普通Push，任务文件限项目内。
- [Run44993282810](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/44993282810) / Job137118828994成功，绑定b2377263fc4f5f7e9380d4fe929d15f63f18a982（生产同234d451），2026-11-22T06:43:42Z结束。Windows X64/MSVC14.44/Ninja Release，workflow配置Qt6.8.3、C++17；应用及所有被执行的配置/构建/测试共33条退出码均0。
- 已实际核对摘要case计数：D2 187、D1 11、P1 Protocol51/Network5/UI16/Logging31/Isolation33 PASS，各组均0FAIL/0SKIP。四个新增R1/R2用例含Windows独占文件测试均PASS；正式应用两个PCAN编译定义无测试宏。D1/P1由既有workflow自动包含，通用打包Job跳过，不称安装包产出。
- 必要摘要Artifact14743442819为11,841字节，SHA-256与GitHub digest匹配；只在内存处理ZIP。16个原始摘要、manifest和results在 [Windows_Run44993282810](reports/Test_Evidence/TRCStorageR1R2/20261122/Windows_Run44993282810/results.json)，未取完整成功日志或SDK/产品制品。反馈追加到 [既有审计报告的本次CI段](reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md)，本批连同必要证据/状态正常同步既定独立审计分支，最终SHA以回读为准。
- R1/R2源码+本次Windows软件结果接受，之前Windows未执行缺口已补。D2整体仍PARTIAL：Fake/原生DLL smoke不等于PCAN硬件、H1/H3、TRC完整性/耐久性或车辆通过；R2新用例仍为状态级，Linux旧181/1/5及trace_verify竞态保留，不用Windows一次PASS覆盖它。无新生产修复建议，不自动进入下一批。
- 新发现的工具自触发问题已最小修正：Codex Windows_Run归档不再唤醒重复审计，Claude原始证据仍会触发；15项脚本测试exit0，原件runtime/unattended-validation.log。本轮回执接受后安全Stop/Resume自有监视器加载新逻辑，保留state/回执且不重放此CI事件。
- 本轮完成后释放自有guard并写reviewed/code/stop=false回执。轮询保留unattended/max_wakes=0/expires_at=null，继续代码30分钟/活动CI5分钟观察，仅新输入唤醒；不重触发此终态。维护端确认为AWS，接入地址/可投递会话或接收脚本仍待一次登记，不为此停止可运行监视或重试Mac备用登录。main、暂存及其他用户差异保留；SESSION_HANDOFF无新的必要补充。

## 当前 Checkpoint：GitHub/CI 无人值守监视已恢复，维护端确认为 AWS（2026-11-22）

- 更新：2026-11-22T14:38:27+08:00；用户已充分授权无人值守流程，随后确认实际维护端是 AWS Claude Code。角色维持 AWS Claude 做既定最小修复，Codex 做审计/自动化工具/必要测试和CI/普通报告Push；不修改生产源码、不合并、不扩功能、不启动Codex子代理，任务文件限项目内，不改全局配置或凭据。
- 停止原因已证实：Codex 在第二轮写 needs_user/stop=true，旧脚本正常退出；这是常规 Windows 验证被误设为人工门槛，不是仓库拒绝。现有 gh 已成功 POST 触发 [Windows Run44993282810](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/44993282810)，绑定 b2377263fc4f5f7e9380d4fe929d15f63f18a982。最近读取为 in_progress、尚无失败步骤；不称通过，不重复触发同输入。请求和真实Job快照在 runtime/ci-dispatch-b237726.json、ci-44993282810-jobs-observed.json。
- 已恢复监视：PID 29731，实际 state.status=watching；新授权采用 unattended=true、auto_ci=true、max_wakes=0、expires_at=null，取消此前全局三次/六小时停止条件，保留旧计数（当前 2）与 resume_history/全部回执，没有删证据重置次数。代码间隔30分钟，活动CI每5分钟观察，仅新SHA或首次CI终态唤醒模型；正常等待/完成后留在低用量监视，用户 --stop 仍有效。没有安装常驻系统服务；Mac须保持运行且Codex本地服务可用。
- 工具 tools/bluev8_review_watch.py 补充显式恢复、CI注册/终态去重、代码新SHA单次dispatch、报告不触发CI、网络读失败重试、POST不确定不盲重发、needs_user不自动停监视。最终14项脚本测试 exit0，原件 runtime/unattended-validation.log；不是Qt、PCAN或双端改码闭环验证。main/暂存及用户其他差异保留。
- 维护端真实接入缺口：用户已确认 AWS；本机没有登记 BlueV8/SavvyCAN SSH别名，AWS地址/可投递会话/反馈接收脚本入口尚未提供。已询问一次连接元数据，不索要密钥/Token。Mac Claude备用探测失败（auth status显示loggedIn、真实调用报OAuth过期无法刷新）**不代表AWS失效，也不是当前主流程阻碍**；无需为此重登Mac，不再重试/读取凭据。AWS维护端自动唤醒尚未验证，不能声称已打通。
- 既有R1/R2源码接受结论不变；Linux归档当前全量181/1/5，trace_verify旧失败保留；Windows/硬件结果待真实证据。CI由Mac Codex端负责，因此AWS Claude不需要额外Actions写权限。下一步连接AWS已有维护端或在其项目内配置反馈接收，核对本次CI终态；缺接入时继续GitHub/CI监视，不再因常规事项要求逐项批准。实际状态以runtime原件为准。

## 当前 Checkpoint：第二轮证据复核已交付，待 Windows 验证决定（2026-11-22）

- 更新：2026-11-22T05:20:44+08:00；事件 `60fc4af7d3e5475ea37355ee93c0eebe`，已用 2/3 次唤醒。继续只审查/提交意见，禁止生产与测试代码修改、合并、扩批、子代理、项目目录外任务文件写入；本轮没有运行测试或触发 CI。
- 新输入 `b2377263fc4f5f7e9380d4fe929d15f63f18a982` 相对 `234d451971279f800788bbc62815cbfadbf84e96` 仅有 8 个资料文件（报告 + 7 个证据文件），源码不变，直接复用上一轮 R1/R2 源码方案接受结论。
- 本会话已读取全部入库输出并独立核对行数：作者标注 234d451 的定向 25 PASS/0 FAIL/1 SKIP、完整 **181 PASS/1 FAIL/5 SKIP**；旧预编辑完整 182/0/5 不能替代它。唯一 FAIL 为既有 `startFailures(trace_verify)` 文本断言；负向 R2 输出 2 PASS/1 预期 FAIL/0 SKIP，仍是状态级验证。16 个定向函数均在日志中出现；Windows-only 仍跳过。这是输出核验，不是本会话独立执行通过。
- 反馈已提交 `claude/trc-fixes-audit-20261120` @ `816d2b8c275c611c1ae615aff2a0511c54142463`，见 [既有复核报告的 b237726 段](reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md)。原件在 [实现分支固定提交目录](https://github.com/amzzoo/SavvyCAN-BlueV8/tree/b2377263fc4f5f7e9380d4fe929d15f63f18a982/reports/Test_Evidence/TRCStorageR1R2/20261122)，本机未重复复制；读取/命令来源/计数及 blob SHA 记录在 `reports/Development/backup-runtime/trc-review-watch/review-input-60fc4af7d3e5475ea37355ee93c0eebe.json`。源码/二进制绑定仍依作者记录，独立 stderr 原件及完整负向准备脚本未提供，不补造。
- Windows 新分支构建与相关用例仍未执行；Claude 明确交用户决定，当前权限仅联网/轮询/定向复核，不自行触发 Actions、推送自动构建 ref 或改 workflow。等待用户决定 Windows 验证范围；trace_verify 稳定化另行明确授权。原生 SDK/设备、H1/H3、TRC 完整性与耐久性仍未验证，不称整体验收 PASS。
- 按本轮指令“需用户决定时 stop=true”，安全收尾在释放自有 guard 后写 needs_user/code/stop=true 回执，结束本次有限轮询，不自动启动第三轮或延长原截止。准确运行终态见 runtime state/receipt；后续不得删除旧状态重置次数。main、暂存区、用户其他差异和历史失败原件保留；本次仅追加既有反馈、必要 Checkpoint 和读取/回执证据，SESSION_HANDOFF 无新的必要补充。

## 当前 Checkpoint：首轮 R1/R2 源码复核已交付，继续等待新提交（2026-11-22）

- 更新：2026-11-22T04:45:04+08:00；轮询事件 `b26e312f95fa448a84bf765a8a3eebf2`。用户进一步明确：Claude 改代码，Codex 每 30 分钟检查新 Push，再审查并提交意见。仍最多 3 次唤醒、原截止 2026-11-22T10:37:26+08:00；仅定向审查，禁止生产修改、合并、扩批、子代理及项目目录外任务文件写入。
- 已核对实现 `234d451971279f800788bbc62815cbfadbf84e96` 相对 `ae54e8a099b701961a31a37f7a1ce99611776cf6` 的 4 文件差异及直接链路。未发现新的阻断性源码缺陷；R1 显式 Win32 查询结果与 -1/null 失败契约、R2 单会话发布门的源码方案接受。此结论不是平台运行或合入通过。
- 审计反馈已提交既定分支 `claude/trc-fixes-audit-20261120`，提交 `a57d89263e3eb807ae0ddacf1d1e0a7f10d24ced`；入口 [既有 Codex 增量复核的 234d451 段](reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md)。原 compare/patch/报告/源码 blob SHA 引用在 `reports/Development/backup-runtime/trc-review-watch/review-input-b26e312f95fa448a84bf765a8a3eebf2.json`；它不是作者测试原件。
- 未执行产品测试/CI/Windows/PCAN/车辆验证。Claude 报告 Linux Qt/Fake/ASan+UBSan 定向 25/0/1、完整 182/0/5、R2 旧写法负向对照 exit1；本会话只核对源码/报告，原机 `/home/dev/build/d2-r1r2` 与 `/home/dev/build/d2-negctl` 原始输出未读取，不能升级为独立 PASS。Windows 新分支与独占打开用例待验证，H1/H3 及完整性/耐久性仍 UNKNOWN；已知 trace_verify 竞态未修。
- 下一步：实现者补绑定确切源码的 Windows 验证及既有原始日志/完整命令引用，不为轮询制造无必要代码修改。Codex 仅在新 SHA/新证据时复核；本轮释放自有 guard 后写 reviewed/code/stop=false 回执，运行状态与剩余轮数以 runtime state/receipt 为准。同一 234d451 不重审，不重跑旧 CI。主工作区 main、暂存区及用户其他差异保留；本次只追加复核报告、必要状态和读取/调度证据，SESSION_HANDOFF 无新的必要补充。

## 当前 Checkpoint：有限 GitHub 轮询已启动（2026-11-22）

- 更新：2026-11-22T04:38:23+08:00；用户明确通过 `/permissions` 改为 Full access，并限定新增权限仅用于联网及完成 GitHub 轮询，任务文件禁止写入项目目录外。继续“Claude 修改、Codex 定向审查并提交意见”；不修生产代码、不合并、不扩批、不启动子代理，不修改全局配置、凭据或系统服务。
- 实际启动：既有代理 `http://127.0.0.1:7897` 下 `python3 tools/bluev8_review_watch.py --check --proxy http://127.0.0.1:7897` exit0；随后 `--start` 同参数 exit0，PID 18618。运行记录 `reports/Development/backup-runtime/trc-review-watch/state.json`；启动后读取状态 `awaiting_review_receipt`、已计 1 次唤醒。限额仍为总计最多 3 次、截止 2026-11-22T10:37:26+08:00；讨论间隔 10 分钟、代码间隔 30 分钟，无更新不唤醒，无永久定时服务。
- 首次事件 `b26e312f95fa448a84bf765a8a3eebf2` 已投递原 Codex 会话，等待审查回执；本节不宣称审查已执行或产品测试通过。新实现入口 `codex/d2-windows-claude-trc-20261120` @ `234d451971279f800788bbc62815cbfadbf84e96`，对比 `ae54e8a099b701961a31a37f7a1ce99611776cf6`；只核查 R1/R2 新差异及直接测试证据。另列出的 Claude 方案文档须与下节既有审查记录去重，已审内容不重做。
- 本次仅在轮询唤醒指令补充项目目录写入边界，内存 AST 语法检查通过；此前 5 项单元检查仍是历史结果，本次未重跑。先前网络失败原件保留；当前网络读成功不等于 Qt、Windows、PCAN、车辆或完整调度闭环验证通过。准确状态、错误及回执以 runtime 原件为准；`--stop` 只停轮询，不取消已投递模型回合。
- Claude 侧自动轮询/执行仍未配置或确认；本工具仅负责 Codex 一侧。需 Mac 持续运行、不合盖。下一步由已投递事件接续定向审查、释放自有 guard 后写匹配回执；最多三次或无未决问题/需用户决定时停止。主工作区仍 main，原有用户差异和历史报告保留；本批只改轮询工具及必要 Checkpoint/交接，不暂存或提交 main。

## 当前 Checkpoint：有限后台轮询已准备，尚未启动（2026-11-22）

- 更新：2026-11-22 04:29 +08:00。用户要求“Claude 修改、Codex 审计”的有限协作及后台低用量轮询，并催促尽快完成。默认管理限制：最多 3 次有效模型唤醒、最多 6 小时；无更新不唤醒；讨论 10 分钟、代码阶段 30 分钟；不创建永久定时服务，不新增子代理。此机制不扩大既有生产修复范围，Codex 仍只审计并提交意见，不修改产品代码或合并。
- 已新增 [tools/bluev8_review_watch.py](tools/bluev8_review_watch.py)。只监控既定两个 TRC 分支，按 SHA/diff 去重，排除本方报告/Checkpoint/轮询工具提交；单个审查等待回执期间不再发第二条，队列投递失败不盲重发。最多 3 次唤醒包括可能已投递但未确认恢复的情况。运行状态/日志在既有忽略 runtime 的 `trc-review-watch/`，它们是调度记录，不是第二个项目 Checkpoint。
- 实际验证：`python3 tools/bluev8_review_watch.py --self-test` exit0，5 tests OK；`--status` 输出 NOT STARTED。本会话 Mac 已有 gh 2.104.0、Codex CLI 0.171.0；目标为本会话 thread `01a1ac0a-0ee4-7362-a26f-c177c6a95ffb`。这些是普通脚本单元检查，不是 Qt、Windows、PCAN 或真实调度端到端验证。
- 阻碍：当前沙箱内 gh 直连失败，现有代理 127.0.0.1:7897 也被拒绝连接（operation not permitted）；脚本 `--check --proxy http://127.0.0.1:7897` 实际 exit1。失败原件保留在 `reports/Development/backup-runtime/trc-review-watch/preflight.log`。未创建运行中的后台进程或 state.json，没有假装启动成功。
- 用户下一步需在普通 Mac 终端运行：`cd ~/SavvyCAN-BlueV8 && python3 tools/bluev8_review_watch.py --start --proxy http://127.0.0.1:7897`。需现有 GitHub 认证、本地 Codex daemon 和运行中的 Mac；Mac 不合盖。`--status` 检查实际状态，`--stop` 仅停止轮询、不取消已投递模型回合。网络/队列权限失败会停并保留错误，不切换凭据、不绕过权限。
- Claude 会话的轮询/执行尚未配置或确认，本脚本只负责 Codex 一侧；GitHub 文档不能自动唤醒 Claude。本轮未修生产代码、未启用 launchd/cron、未启动 CI。R1/R2 当前状态与方案限定继续见下节。

## 当前 Checkpoint：Claude 存盘方案回复已核对，待授权实现（2026-11-22）

- 更新：2026-11-22 04:10 +08:00；Codex 主会话、无子代理，ID UNKNOWN。D2 仍 PARTIAL。本轮只审查 Claude 新增审计/方案回复并提交意见，没有改生产代码、执行产品测试或推进阶段。
- 实际新更新在 `claude/trc-fixes-audit-20261120` @ `0a77e93a35bb12819c77feaa26df609a9c4dd98f`，compare 确认只新增 117 行独立审计报告，源码仍是 `fb36ea87501825a55e0308ba0b023643edf56c7e`。实现分支本轮读取为 `ae54e8a`（此前文档交接提交），不是新的代码修复。
- 已交付：[对独立审计的增量复核](reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md)，初次提交 `257aee6`，后追加本轮方案核对，提交 `ec19f43ad37c2e58745af7fac9816145368ec9e6`，均在上述 Claude 独立审计分支。原报告不改写。最终回读及本节快照同步 SHA 以本轮工具回执为准。
- 新回复：`009a61180f37f253394b31cb0a0d54ff38b5c94d` 仅新增 72 行方案文档；Claude 接受 R1/R2，撤回 handle.error() 判据，计数更正为 8 个数据行/6 个函数。代码仍 fb36ea8，没有新的实现或测试执行。
- 未决：P2-R1/R2 均 OPEN、尚未实施；Win32 显式查询成功标志和 R2 发布门方案方向接受。R1 仍需澄清 files=3 时 -1/null 的既有失败输出契约，以及删除已枚举文件不能保证“目录大小查询也失败”的覆盖问题。R2 是采样瞬时证据的静态发现，不等于 CAN 丢帧或最终 session.json 必错；没有 Qt 并发复现。计数文档更正已确认，原机 PASS 输出仍未由本会话读取。
- 测试边界：Claude 新报告称修复版 178 PASS/1 FAIL/4 SKIP、基线 170 PASS/1 FAIL/4 SKIP，失败为 trace_verify；这些是其 Linux/Fake 结果，不是本会话执行。提供了 `/home/dev/build/...` 原件位置，本会话未连接 AWS 或核验原始输出。结构化首次结束证据的稳定断言方向可接受；不通过重试或放宽断言掩盖失败。无新 Windows/设备/CI 通过证据。
- 下一步：先澄清上述方案限定并等待用户批准最小实现；如收到 Claude 新实现，只查 R1/R2 新差异和相关故障路径，并核对既有测试原件。原代码未变时不重做全量审计，不重跑旧 CI；本节仅延续审查与独立分支提交意见的授权，不授权生产修复、合并、扩功能或子代理。最新已确认历史点与未来分支 HEAD 必须区分。
- 工作区仍 main / `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`；未切换/合并、未暂存用户差异。本次项目写入仅新复核报告和本节；SESSION_HANDOFF 没有新的必要补充。主工作区本文件仍是唯一 Checkpoint；分支同名文件仅版本快照，历史正文保留。

## 当前 Checkpoint：Claude TRC 修复交叉审查待接续（2026-11-21）

- 更新：2026-11-21 21:29 +08:00；原因是用户询问保存 Checkpoint 后换新会话继续 Claude 交互审计。负责人 Codex 主会话，ID UNKNOWN，无子代理。D2 仍 PARTIAL；本会话只审查和提交意见，不修生产代码、不合并、不自动进入下一批。
- 版本映射：主工作区仍为 `main` / `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`，保留原有未提交管理文件/其他用户差异，暂存区为空；它不是 Claude 新实现的源码工作区。Claude 新实现远程分支为 `codex/d2-windows-claude-trc-20261120`，本轮已审源码 `fb36ea87501825a55e0308ba0b023643edf56c7e`，基线 `0b60a4c8c264c998e70d0afffe5e726d08c66c22`；未切换或合并到本地 main。
- 已交付：前次文档交叉核对在 `claude/trc-storage-audit-20261120`，最后已确认 `423a6eccfb6c998b83f7e6290610a62a45049f2b`；新代码复核已提交到实现分支 `4426fdcfadf1a962a4e20e0b730070543c9450fb`，当次远程分支 SHA/报告全文回读一致。新报告见 [TRC 修复复核](reports/Audit/2026-11-21_TRC_Storage_Fixes_Codex_Review.md)；旧论证见 [初次与增量复核](reports/Audit/2026-11-20_TRC_Storage_Audit_Codex_Review.md)。这些 SHA 是已确认历史点，不声称之后没有新提交。
- 未决 P2-R1：截至 `fb36ea8`，大小探测只用 `size < 0` 判断失败，但 Qt 6.8.3 Windows nativeSize 的元数据失败可能返回 0；可误记零字节/回退，漏计 fallback/查询失败。源码、Qt 官方版本链接、修复和定向验证建议均在新报告；不是本轮 Windows 实测结果。Claude 此后是否修复，尚未读取/核验。
- 测试：本轮未运行产品构建、回归、CI、Windows 或 PCAN/车辆测试；实际完成的是源码/官方源码核对、文档检查与远程提交回读。Claude 报称 Linux Qt/Fake/ASan+UBSan 最终 179 PASS/0 FAIL/4 SKIP，另有初版 8 FAIL 和基线/修改后各 9/20 的子集失败；原始输出尚未在该审查提交中提供，本会话未独立验证，不能冒称 PASS。此前 Windows 结果只适用于其旧源码。
- 下一步：新会话先读本节和 SESSION_HANDOFF 最新段，再查上述实现分支自 `fb36ea8`/`4426fdc` 之后的新增提交/Claude 回应；只复核 P2-R1 的新修复与直接故障路径，并定位已存在的测试原件。没有新代码/证据就不重做旧审计；本段不授权重跑整套测试、改生产代码、合并、扩功能或自动调用子代理。审查意见可按既有授权提交对应独立分支，不提交/推送 main。
- 本轮审计/交接的项目内变化仅复核文档，以及本次 PROJECT_STATUS/SESSION_HANDOFF 的必要接续段；无生产源码或测试结果改写。主工作区此文件是唯一 Checkpoint；分支上的同名文件仅为版本快照。完整历史在下文及原报告，继续保留。

## 采集收尾两项修复与软件验证完成（2026-11-16）

用户明确“开始”，授权两项 P2 修复及 GUI 排空的最小验证。L2，Codex UNKNOWN/会话 UNKNOWN，主会话、无子代理。沿用 `codex/d2-windows-integration-20261110` / `reports/Development/backup-runtime/p1-fixes-20261109/worktree`；基线 `ef3edbd2`，源码 `4ea13e155384c00d5f43adfb708e75937f978bde` 已正常单 ref Push 并远程回读一致。

TRC 不可恢复时仅在设备已释放后默认 No 明确询问，Yes 仍须 Diagnostics 完成才允许退出退役；原文件、失败和普通 Start/Stop/Reset 安全门保留。释放重试通过现有 Diagnostics 的 metadata-only 收尾刷新最终证据，保留首次 Trace/释放故障及首次结束时刻/原因；不增加采集线程，不在 Reader/GUI 同步写盘。决定见 DEC-D2-CAPTURE-FINALIZE。

本机 Qt6.8.3/Fake/ASan+UBSan：D2 定向26 PASS/0 FAIL/1 Windows 专用 SKIP；Logging31、Isolation33 PASS，均0 FAIL/0 SKIP，无 sanitizer 诊断。10k/s、最多2秒的有界 Fake/真实 MainWindow/Manager 探针，预定1秒 Stop，请求晚11ms接受、已接收10190；未复现 GUI 饥饿，不修改 Manager、不宣称普遍有界。初次 GUI 入口未选中新方法；注册后3项标题识别失败及原60秒超时原件保留。单例确认 macOS offscreen 标题为空，改按提示正文识别并实际点击 No/Yes 后整组通过，未放宽断言/期限。

Windows [Run43862323150](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43862323150) / Job133282015341 SUCCESS，绑定上述源码：正式应用和测试程序构建 exit0；D2 Fake175、Logging31、Isolation33 PASS，均0 FAIL/0 SKIP，8个新增必过数据行逐项通过。SavvyCAN 两个 PCAN 编译单元有 BLUEV8_NATIVE_PCAN、无 BLUEV8_PCAN_TEST_HOOKS。仅下载并校验8,718字节必要摘要，完整成功制品未下载。结果、实际命令及失败原件：功能工作区 `reports/Test_Evidence/CaptureFinalize/20261116/results.json`。

本批修复与软件验证完成；仅同步本段和最终证据、远程回读并释放自有 guard `81ecd540d40244b4b4fbd8007997ad75` 后停止，不扩硬件/长压/架构。原生 Git 直连传输失败后使用既有代理的临时参数完成 Push，未改凭据或代理配置。SESSION_HANDOFF 无额外必要信息。D2 仍 PARTIAL，原生 PCAN/TRC 持续写盘、分卷、故障传播、完整性和耐久性仍未验；main、用户差异和旧原件保留。

## DBC Dirty、异步关闭订阅与全部 CSV 失败确认修复完成（2026-11-15）

用户本轮仅授权四项，L2，Codex UNKNOWN/会话 UNKNOWN，主会话、无子代理。沿用 `codex/d2-windows-integration-20261110` / `reports/Development/backup-runtime/p1-fixes-20261109/worktree`，基线 `09de64f`；生产修复 `58de44f5ae44d4e0c473266d526b1381f2dcdc61`、最终验证输入 `d4f46ac19d2d87541a9957e3d1839da8e2350324` 均已普通单 ref Push 并回读一致。

Signal 位图点击按最终实际变化标记 Dirty 并递增 Revision；空 Undo 保持全文件 Dirty/Revision。关闭先连接 Start/Control 完成信号再读状态，使用 Unique＋Queued；信号量回归固定并发完成时序并关闭周期检查，覆盖 Start/Stop/Retirement。CSV 保存全部未确认文件/错误和唯一编号，No 全留，Yes 仅确认展示快照，确认期间新增或同名新失败继续保留并否决本次退出。

本机真实 Qt6.8.3/Fake/ASan+UBSan：相关 Logging 31、Isolation 29 PASS，均 0 FAIL/0 SKIP，无 sanitizer 诊断。Windows [Run43723161715](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43723161715) / Job132839300195 SUCCESS，绑定最终验证输入：正式应用及测试程序构建 exit0；D2 Fake171、Logging31、Isolation29 PASS，均 0 FAIL/0 SKIP，11 个新增数据行逐项通过。仅取得并校验 8,545 字节必要成功摘要。

首个 Windows Run43721618965 在旧 CSV/PCAN 隔离行堆损坏，原件保留；仅修正测试 cleanup，使 queued Sender 缓存读完成后再清空借用的模型向量，未改生产 Sender/断言/阈值，精确崩溃栈仍未知。本机诊断子集另有旧即时 tooltip 断言失败，单独记录，最终相关两组完整通过；不以当前通过覆盖失败历史。决定见 DEC-D2-FOUR-FIXES，必要命令/结果/原件见功能工作区 `reports/Test_Evidence/FourFixes/20261115/results.json`。

四项实现与软件验证完成；收尾只同步本段和必要证据，回读最终 SHA 并释放自有本机/远程操作锁后停止。D2 整体仍 PARTIAL，Fake 不替代原生 PCAN/TRC；不进入下一批。SESSION_HANDOFF 无额外必要接续信息。main、其他用户差异和旧备份保留。

## 异步退出复核、CSV 失败确认与 Stop 请求诊断完成（2026-11-15）

用户授权合并两会话建议为三项，L2，Codex UNKNOWN/会话 UNKNOWN，主会话，无子代理。沿用 `codex/d2-windows-integration-20261110` / `reports/Development/backup-runtime/p1-fixes-20261109/worktree`，基线 `86fea6a66d4cdf655268104e63441e0193893a2f`。三项均已核实可达并修复，源码 `682520ab4cbe382fd54f2bb3558c388ea9330cc0` 已普通单 ref Push 并回读一致；本段之后仅同步必要结果，不改源码或重复验证。

1. 最终关闭重新核对当前 DBC 编辑版本与 CSV。QPointer＋编辑版本保存明确批准，无新修改不重复确认；已 dirty 文件再修改、新文件和模态事件处理后均不能沿用旧批准。选择 No 保留数据库、新 CSV 和连接对象；已完成的 PCAN 退役不自动回滚/重建。
2. Stop 成功投递后调用者立即发布既有线程安全健康状态；Worker 在收尾前也发布同一时间，CAS 保留首个请求。失败投递不发布，生命周期状态按原路径回滚。现有独立 Diagnostics 已实测在 Reader Read 阻塞期间将该时间写入 health.jsonl，不增加 Reader 同步 I/O。
3. 首次最终 CSV Flush 失败否决退出。文件/错误及失败版本在 MainWindow 保留，后续打开 CSV 清全局错误也不能抹去；再次关闭默认 No，必须明确 Yes，且风险确认先于关闭新 CSV。失败文件通过原公开接口幂等处理，不重复 Flush/关闭。

本机真实 Qt6.8.3/Fake/ASan+UBSan：D2 定向 6、GUI 定向 10 PASS，均 0 FAIL/0 SKIP，无 sanitizer 诊断；GUI 包含新增修改/CSV 重开/风险 No/Yes 及既有关闭正常、取消与异步失败。首次新增 isOpen 检查误用私有 continuousFile 导致本机编译 exit2、Windows 应用构建 exit2/Step exit1；已仅恢复使用公开 closeContinuousNative（文件关闭时直接返回、无重复 I/O），原始失败保留。没有跳过用例或放宽阈值。

Windows [Run43620902207](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43620902207) / Job132526128213 SUCCESS，绑定上述源码：x64 正式应用及 D2/P1 构建 exit0；D2 Fake 171、P1 Isolation 26、Logging 23 PASS，均 0 FAIL/0 SKIP，测试进程 exit0。实际 Ninja 定义逐目标两份 PCAN 单元：正式 SavvyCAN 有 BLUEV8_NATIVE_PCAN、无 BLUEV8_PCAN_TEST_HOOKS，Fake/必要 P1 静态库有测试宏。只取得并校验 8,455 字节必要摘要，完整成功制品未下载。命令、Qt 原件、失败和当前结果入口：功能工作区 `reports/Test_Evidence/CloseRecheck/20261115/results.json`；完整首次 Windows 失败日志在其注明的本机忽略 runtime。决定见 DEC-D2-CLOSE-RECHECK。

本批实现与软件验证完成，仅正常同步本条/必要证据、回读远程并释放两把自有锁后停止；不进入排空策略、逐条错误日志、硬件、长压或架构任务。Diagnostics 仍约一秒采样，突发终止/磁盘阻塞不能保证时间戳已持久化；Fake 不替代真实 PCAN/TRC 验收。SESSION_HANDOFF 无额外未记录事项。本会话 guard d1ec3eb276d1481f9984cb6d7552cec0、远程锁 codex-close3-d1ec3eb2-20261115，释放状态以实际锁记录为准，不抢占。

## 关闭事务、存储收尾与 Ready 契约完成（2026-11-14）

L2，Codex UNKNOWN、会话 UNKNOWN，主会话，无子代理。用户批准继续修改，并采纳 Kimi 审计中适用的 Ready/Start-Stop 建议。沿用 `codex/d2-windows-integration-20261110` / `reports/Development/backup-runtime/p1-fixes-20261109/worktree`，本批基线 `21a34d8`；关闭/存储实现 `3542f77`、Ready/Start-Stop 实现 `484083e`，最终测试源码 `2a573c45b301acd266abf5ab0fea7f2354e50a59` 已普通单 ref Push 并回读一致。

DBC/CSV 全部前置检查成功后才异步退役，取消后原采集继续；重复关闭不重复确认/关闭 CSV。Trace 命名前关闭存储监控准入并在 Worker 有界等待在途扫描，保留最后完成的真实观测和时间，查询失败不写零结果；10 秒间隔从完成时计算，空分卷不作为可靠写入证据。正式应用隔离测试宏，PCAN GUI 设置按值排队。决定见 DEC-D2-CLOSE-STORAGE。

Ready 要求新鲜的 Trace ON 成功回读，session.json/健康采样保留 Ready 和首个已接受 Stop 请求时刻；启动阶段和 Stop 后尾部不在承诺区间，两次 Start 是独立会话，完整性仍 UNKNOWN。PCAN 界面仅 Start/Stop，混合连接保留其他后端的暂停显示。不增加线程、Writer、接收队列或异常聚合。见 DEC-D2-READY-WINDOW。

Windows [Run43606097284](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43606097284) / Job132480944623 SUCCESS，绑定上述最终源码：x64 正式应用、D2/P1 构建均 exit0；完整 D2 Fake 170、P1 Isolation 22、相关 Logging 23 PASS，均 0 FAIL/0 SKIP，测试进程 exit0。实际 Ninja 定义核对每目标两份 PCAN 编译单元：正式 SavvyCAN 有 BLUEV8_NATIVE_PCAN、无 BLUEV8_PCAN_TEST_HOOKS，Fake 与必要 P1 静态库有测试宏。仅下载并校验 8,336 字节必要摘要，完整成功制品未下载。

Mac 真实 Qt6.8.3/Fake/ASan+UBSan：原关闭/存储定向 28 PASS、新增及相关定向 14 PASS、文案与边界修正定向 5 PASS，均 0 FAIL/0 SKIP，无 sanitizer 诊断；有重叠及初始化/清理行，不相加。Mac P1 两次广泛重编由本会话中止，wrapper exit130、子进程终态 UNKNOWN，不冒称本机 GUI 通过。Windows 过程中的 checker 路径、HANDLE 数值复用、DBC 索引、确认框按钮及 UI 刷新/旧文案测试失败和修正均保留，未跳过用例或放宽阈值。必要命令/结果入口：功能工作区 `reports/Test_Evidence/CloseStorage/20261114/results.json`、`commands.jsonl`；完整失败原件位于其忽略的 `reports/Development/backup-runtime/close-storage-20261114/`。

本批实现与软件验证完成，仅正常同步本条和必要证据、回读远程并释放本会话共享 guard/远程操作锁后停止，不扩功能/研究/回归。锁原始记录为准，本会话 guard d53780833ef940d7916560147c0fcdc8、远程 lock_id codex-ready-d5378083-20261114；不抢占他人锁。SESSION_HANDOFF 无额外未记录事项。真实 PCAN/官方 TRC 持续写盘、100MB 分卷、满盘及内容完整性仍未执行；SDK 永久阻塞不能安全强杀，Status/Error 中间原文非逐条持久化；Fake 不能替代原生验收。

## 远端生命周期接续修复完成（2026-11-14）

用户确认浏览器 ChatGPT 已停止并交由 Codex 接手；L2，主会话、会话 UNKNOWN，无子代理。原功能工作区已从 d4ebc63 安全快进至浏览器提交 cef6cff，继续沿用 `codex/d2-windows-integration-20261110`；本批源码提交 69005f2、57a6946、65b062d572f49797737e28f54486ba9cf237348f 均已普通单 ref Push。main 和其他用户差异保留。

业务修复仅保留 Reset 的原采集状态/场景，直到替换连接创建成功；工厂暂不可用时显式重试仍恢复原意图，避免用退役后的 active=false 推断原状态，空闲连接仍保持空闲，无接口改动。修正测试模型刷新后丢失选中行、禁用自动启动的参数位置、失败清理提前退出及 QPointer 生命周期；主窗口用例等待异步 Start 与现有控件刷新，分别验证 Stop/重启与 Read/Uninitialize 阻塞退出。两处静态 QEventLoopLocker 改为局部对象，消除 QApplication 销毁后的析构崩溃；CI 必须通过两个退出数据行。最终 4096 条排空和完整性 UNKNOWN 边界不变，无功能扩展。

本机真实 Qt6.8.3/Fake/ASan+UBSan：D2 158 PASS、0 FAIL、4 Windows 专用 SKIP，无 sanitizer 诊断。Windows [Run43581333668](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43581333668) / Job132406493472 SUCCESS：完整应用及全部测试程序构建通过，D2 162、D1 11、协议51、网络5、UI16、日志23、隔离16，共284 PASS / 0 FAIL / 0 SKIP，测试进程正常退出。Job 5分28秒；缓存242命中/5未命中，97.98%；应用编译71.59秒、P1编译86.93秒。

失败原件保留：本机初始 Reset 失败、夹具修正后剩余1项真实 Reset 失败，以及 Windows 首轮 GUI 7项失败、次轮284行已通过但进程退出 SegFault 的原始栈。Mac GUI 大范围重编由本会话中止（exit -2），该入口改用上述 Windows CI 验证，不冒称本机已运行。必要结果见功能工作区 `reports/Test_Evidence/ReaderStop/20261114/results.json`；完整解码失败 Job 日志保留在其注明的本机忽略 runtime，成功制品未下载。无硬件/原生 TRC 写盘验收，完整性仍 UNKNOWN。

接手前本地锁已不存在；旧远程 ACTIVE 经用户确认原写入者停止后人工交接。本批验证已完成，收尾仅正常同步本次结果/Checkpoint、远程回读并释放本地共享锁与远程操作锁后停止，不进入下一批；SESSION_HANDOFF 无额外必要接续信息。

## Trace 低频存储监控与 Windows CI 完成（2026-11-13）

D2 分支 `codex/d2-windows-integration-20261110` 新增低频、只读存储观测：诊断线程约每 10 秒检查目标卷可用空间及本会话 PCAN TRC 分卷数量/累计字节；接收持续增长而文件连续 3 个有效周期无增长时标记 `SUSPECT`；查询失败单独标记，不伪装为零增长。仅在 Trace 已确认启用后启动观测；不增加线程、不在 Reader/GUI 执行文件系统 I/O、不将预警作为停止采集条件。最近告警保留在内存健康状态，诊断日志写入失败时仍可读取。

代码 Commit：`d13e2721e86d135ef48c943dbef85d3d47d05a20`；最小修正 Commit：`cb9a48d9863651dbed4e53d4c024c33e62716a71`（只将存储监控启动门控为 Trace active）。README 同步说明 Status/Error 原始文本不是逐条持久化日志。

Windows Actions [Run 43419448727（Attempt 2）](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43419448727) SUCCESS。Windows Server 2022 x64、Qt 6.8.3、MSVC 14.44.35207、Release；完整应用、D2/D1/P1 测试程序构建成功。Qt JUnit：D2 156、D1 11、P1 Protocol 51、Network 5、UI 16、Logging 23、PCAN Isolation 14，合计 **276 PASS / 0 FAIL / 0 SKIP**。新增 `traceStorageMonitorObservations`、既有 `startFailures(trace_verify)`、`guiLifecycleBlocked(destructor-uninit)` 均 PASS；`windowsNativeDllLoader` 必需用例 PASS。首轮曾出现一次 GUI 生命周期 250ms 阈值失败；未放宽阈值或改该用例，同一提交重跑后通过。

PCAN Basic SDK 5.1.0.1194：x64 DLL PE machine 与签名检查通过；构建产物哈希及原始 Qt/JUnit、编译和缓存摘要保存在 Actions artifacts（validation Artifact 14033607456，summary Artifact 14034560578）。

**边界：**本轮仍是 Windows/Qt/Fake PCAN 软件证据。DLL 检查/加载不等于真实 PCAN 设备验证；Fake 创建的测试文件不等于官方驱动生成的真实 `.trc`。真实设备连续写盘、分卷、耐久性与完整性仍 UNKNOWN，需独立硬件验收，不据本轮宣称存盘可靠性已获证明。

## GUI主线程阻塞期间 PCAN Reader 推进验证（2026-11-12）

基于 304481d2cb5391a76c2641577a923c10adef1424，仅新增测试与 CI 必需用例：`unit_tests/d2/tst_pcan.cpp`、`tools/ci/run_d2_windows.ps1`；无生产代码改动。Commit `304481d2cb5391a76c2641577a923c10adef1424` 已 Push，远程回读一致。

Windows Actions [Run 43200030889](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/43200030889) / Job 131120726916 SUCCESS。Windows Server 2022 x64、Qt 6.8.3、MSVC 14.44.35207、Release、2 vCPU；完整应用构建通过。实际 Qt JUnit：D2 149 PASS/0 FAIL/0 SKIP，其中新增 `guiBlockedReaderBackpressure(1s)`（1.024s）和 `(5s)`（5.028s）均 PASS；D1 11 PASS；P1 protocol 51、network 5、UI 16、logging 23、isolation 14，合计 269 PASS/0 FAIL/0 SKIP。详细原始产物：Artifact 13935332001，75,695 bytes，SHA-256 `72bffcbcc87cad5fe726faa4d00e88b6ed106c4d013624cd0a6f207d6571186e`。

新增用例在 GUI 主线程阻塞 1s/5s 时检查 Fake `CAN_Read` 继续推进、显示队列填满及丢弃计数、GUI 恢复后队列排空、接收/丢弃/交付计数守恒、交付序号连续及 SDK 调用线程归属。**这是 Windows/Qt/Fake PCAN 软件证据，不是硬件验收**：未连接 PCAN 设备，Fake 不生成真实 `.trc`；官方 Trace 持续写盘、分卷及文件耐久性仍 UNKNOWN。Mac ASan/UBSan 本轮未执行（当前会话无 macOS 执行主机）；Windows 原生目标 CI 已通过，不为补充平台重复扩建 CI。D2 真实设备与 Trace 写盘验收仍是独立缺口。

## Trace OFF 确认与 GUI 生命周期漏洞修复完成（2026-11-11）

用户同意只补前次审查的第2/3项真实漏洞；L2，Codex UNKNOWN、会话 UNKNOWN，无子代理。沿用功能分支 codex/d2-windows-integration-20261110 / P1 既有工作区，起点0018289，源码 e0069cf66566f67bc3b1560b46afaa10af45fee5 已普通单 ref Push 并远程回读一致。设备释放与 Trace OFF 确认分开：OFF 设置/回读失败或仍 ON 时不报 Stop 完成、不允许新 Start/退役；已释放但无法再确认时保留 UNKNOWN，不重初始化或强制释放来伪造恢复。

Remove/Reset/正常退出改走原 Worker 的异步收尾和退役交接，finished 后才删除/替换；ConnectionWindow 直接析构保留未完成对象，GUI 配置读取使用不可变快照，不调用同步 prepare/SDK/诊断等待。失败仅允许显式串行重试。独立请求代号、250ms 状态刷新、最终4096条排空与尾部完整性 UNKNOWN 边界保持。

Mac 真实 Qt6.8.3/ASan+UBSan/Fake：D2 143 PASS/0 FAIL/4 Windows 专用 SKIP，GUI14、日志23 PASS，最终无 sanitizer 诊断。旧配置读取/重启/立即移除断言及清理夹具已按新契约适配，首轮断言、SIGABRT与90秒超时原件保留。Windows Run42987559870 / Job130412280358 SUCCESS：完整应用及D2 147/D1 11/协议51/网络5/UI16/日志23/隔离14，共267 Qt行 PASS、0 FAIL/SKIP。

本轮2核Job15分06秒；缓存135命中/112未命中，54.66%，读写错误0。纯应用编译335.63秒、P1编译355.70秒。已校验10,440字节小摘要，完整成功制品未下载。证据与实际命令见功能工作区 reports/Test_Evidence/ReaderStop/20261111/gates/results.json。无硬件/原生TRC写盘验收，完整性仍UNKNOWN。本批实现与验证完成，仅同步本次结果、远程回读和释放自有guard后停止，不扩功能/研究/压力测试；SESSION_HANDOFF无额外接续信息。

## Reader P0＋必要状态＋异步 Stop 完成；Mac/Windows 验证通过（2026-11-11）

用户本次要求接续顶部已批准未完实现；L2，负责人 Codex UNKNOWN、会话 UNKNOWN，主会话，无子代理。沿用 codex/d2-windows-integration-20261110 和 reports/Development/backup-runtime/p1-fixes-20261109/worktree；起点 f854cac，最终源码 26ba6ac4f6f944cbee7a032b0817e1dfde225061 已普通单 ref Push 并远程回读一致。main、其他任务差异、原始失败保留。

P0 已解除运行期 event 的同步磁盘写入/flush：复用现有 Diagnostics 采样最新事件/最后故障，events.txt 仅启动前记录。Status/Error 原始文本未逐条保存，未保存计数与诊断不完整明确报告；原始显示帧、分类、错误码/时间、captureFailure 和 fatal/可继续接收策略保留。显示丢弃与诊断故障不再触发停采；移除按日志是否打开提前结束非致命错误批次的残留条件。Stop/fatal 的有界排空、Trace OFF/回读、事件注销和 Uninitialize 先于磁盘收尾，无新接收线程、Writer/队列或 CSV。

P1 沿用主界面 250ms 更新，显示累计接收、Reader 进度/完成年龄、Trace/过期、Read 错误、OVERRUN/QOVERRUN 出现次数、最后错误、异常/停滞和独立显示丢弃。空闲不以 lastReadOK 判停滞；GUI 仅读取生命周期安全快照，有效性/更新中状态单列。状态移至窗口上方，实际截图已核对完整显示。

异步 Stop 用请求/完成代号和在途状态区分接受与完成，按值提交原 Worker。GUI 显示排队/实际操作与耗时，分别报告设备释放、诊断收尾和命名；超时不冒称完成。在途拒绝重复 Stop、Start、Remove/Reset 和关闭；收尾待重试时也禁止退役/替换原对象，显式 Stop 串行重试后才解除。原同步 stopCapture 保留非 GUI 兼容入口；不杀线程、不跨线程强制释放、不并发 PCAN API。

本机真实 Qt6.8.3/macOS x86_64/ASan+UBSan、Fake API：最终完整 D2 127 PASS/0 FAIL/4 Windows 专用 SKIP，GUI 采集控制/隔离 13 PASS/0 FAIL/SKIP；受影响日志定向 23 PASS，无 sanitizer 诊断。Reader 非致命错误后的日志状态分支和未完成 Stop 的退役问题均有失败/修复证据。GUI 首轮 4 个旧日志文本断言按获批契约更新，失败原件保留。Windows 前两轮 42968300587/42969073738 因元数据读取夹具的日志断言失败并 90 秒超时；改为诊断线程结束后读取，未放宽断言或期限。Windows 文件共享与提交竞争的具体机制为推断，未直接插桩。

最终 Windows Run42970479887 / Job130357553633 SUCCESS：完整应用构建通过，D2 131 / D1 11 / 协议 51 / 网络 5 / UI 16 / 日志 23 / 隔离 13 PASS，合计 250 个 Qt 行（含生命周期/数据行），0 FAIL/0 SKIP。新增阻塞/异步停止/所有权、原生 DLL/ReceiveEvent 必需行均 PASS。仅取得并校验 10,286 字节摘要，SHA256 fcd1a8695980c8e94961d8f1b85be857ed50bfb137138deb210af84a76f96d33；完整成功制品 13832748439 未下载。

证据/实际命令：功能工作区 reports/Test_Evidence/ReaderStop/20261111/results.json、Qt 失败/复测原件、windows-summary/ 和截图；两轮失败的解码 Job 日志及失败 ZIP 留本机忽略 runtime，必要失败 Qt/CTest 原件已同步。**本批已批准实现与软件验证完成；无硬件 P2 未执行，未生成/核对原生 TRC，官方 Trace 写盘完整性仍 UNKNOWN。** SDK 阻塞只能观测和等待，不保证解除或持续写盘。仅正常同步本次结果/Checkpoint、远程回读和释放自有共享锁后停止，不进入下一批。SESSION_HANDOFF 无额外未记录信息，不重复补写。

## 已批准 Reader P0＋必要状态＋异步 Stop；先 Checkpoint 暂停执行（2026-11-11）

用户已在审阅以下范围及补充后明确“ok 开始”，随后立即要求“等等，上下文不够了，先checkpoint”。**新批次尚未写生产代码、修改测试或启动任何构建/测试/CI；上条开始确认后没有工具调用或未完成操作。本次只保存接续信息、正常同步并安全收尾，当前不继续实现。已批准范围保留，后续用户要求接续时直接从P0开始。** 负责人Codex UNKNOWN、会话UNKNOWN，L2，主会话；没有子代理授权。

接续基线与复用：功能分支`codex/d2-windows-integration-20261110`，工作区`reports/Development/backup-runtime/p1-fixes-20261109/worktree`；批前HEAD `4ae3b7d47e0858fe1ba43921e9c7b46ce1327e6e`，已有帧表局部源码`a5ccb3b`。前批Windows Run42880450940/Job130055003143已SUCCESS、Qt245PASS/0FAIL/SKIP，原始小摘要在该工作区`reports/Test_Evidence/Soak/20261110-ui-diagnosis/`，直接复用，不重查/重跑。Mac既有CMake/Qt6.8.3/SDK和build目录继续复用，入口见同目录commands.jsonl。主工作区main的其他未提交内容保留，不合main。

已批准目标：只解决PCAN持续接收和官方Trace记录可靠性。GUI可不显示报文，只保留必要状态；不再优化帧表，不重构接收架构，不增加接收线程、定时器、队列、CSV或自定义Trace Writer，不并发调用PCAN API。

- **P0先做：解除Reader对非必要同步磁盘I/O的依赖。** `connections/pcanbasicconnection.cpp`的`accept()`中Status/Error原始文本、`fail()`、首次显示丢帧、`piSuspend()`不得再同步`event()/write()/flush()`。保留原始接收、分类、接收/错误/显示丢弃计数、错误码和时间、captureFailure锁存及通知；显示队列满只计显示丢弃，不因日志失败影响Reader或停止Trace。保留既有fatal与可继续接收的错误策略，不把异常变成正常。
- `piStop()/release()`优先完成既有最终有界排空、Trace OFF/回读、事件注销、Uninitialize及所有权判定，日志不能挡在SDK操作前。还须检查遗漏入口：Trace启用后的`event("Trace active…")`、运行时拒绝配置的日志、`retryResourceRelease()`重试前日志。仅删flush或把同步写放到Reader函数尾部都不能宣称解除Stop等待。
- 日志与结束事实优先复用已有Diagnostics/原子状态，不新建Writer或队列；诊断写入不完整必须报告，不能默默丢掉故障事实。原始Status/Error明细与计数不是一回事，不能删文本后声称仍逐条完整保留；采样或未保存范围须明示。已有`journalWriteFailures`等旧用例包含“显示丢弃写日志失败导致停止”的旧契约，需按获批新契约做针对性更新，保留旧失败，不能放宽断言冒充通过。
- **P1仅必要状态：** 复用`PcanHealth::State`原子指标与主界面现有250ms更新，显示累计接收、Reader进度、Trace状态及检查年龄、Read错误/OVERRUN/QOVERRUN/最后错误、采集异常/停滞/超时及独立显示丢弃。空闲总线用`readerProgress/readComplete`，不用`lastReadOK`误报停滞。GUI读取生命周期安全的快照，不调PCAN API；原子逐字段不保证跨字段一致，沿用有效性标记。现State无独立OVERRUN/QOVERRUN累计，必要时最小新增原子计数；次数不是精确丢帧数。Trace需有UNKNOWN/过期，ON不等于文件完整。
- **异步Stop：** 请求提交后GUI立即返回并显示停止中；请求已接受与释放已完成必须分开，不能沿用旧bool成功语义。现有`stopCapture()` lambda捕获`&released`，不能原样改QueuedConnection；异步数据须按值/安全生命周期传递。请求/完成带会话或代号，避免旧结果影响新采集。SDK操作开始前发布操作名和开始时间，区分“Stop排队中、Worker仍在Read”与实际停止阶段，GUI用现有更新计算时长。
- Stop在途禁止重复请求、Start及会破坏所有权的Remove/Reset/关闭销毁；Worker返回释放失败后才允许显式串行重试。超时只显示疑似卡点，保持停止未确认；不杀线程、不跨线程强制Uninitialize、不伪装释放。整个调用链不能又在GUI执行同步Stop/诊断wait/join；保留原Worker和SDK顺序及原对象。设备释放、诊断收尾、Trace文件命名未完成须分别表达；既有安全门未满足前不开始下一会话。
- **P2受设备限制：** 用户明确无硬件，本次不自动执行原生试验。Reader线程里的SDK Read/Get/Set/Uninitialize若阻塞，同线程监测和排队Stop均可能无法推进；独立Diagnostics只可观测停滞，不能解除阻塞或证明文件持续写盘。未来条件齐全仅一次Windows x64原生SDK/驱动＋已知输入序列/独立被动参考的最小验证：实际TRC所有分卷解析核对数量/顺序/缺口，检查Stop、OFF、关闭和重新导入。文件大小/mtime仅预警，完整性仍UNKNOWN。

最小验证入口：`unit_tests/d2/tst_pcan.cpp`、`unit_tests/p1/tst_logging.cpp`及已有Fake注入。复用`receiveAndBackpressure`、`displaySuspendKeepsReceiver`、`diagnosticsBlockedRead`等已有效证据，只补受修改影响的短时故障：日志不可写/慢时Reader仍前进；fatal/Stop的关键SDK操作不等待日志；Fake Read或Uninitialize阻塞时GUI仍响应、操作/耗时可见、拒绝重复/新会话且不报释放成功；解除模拟阻塞后按序完成，失败返回后可显式重试。按实际差异做相关增量构建与必要Windows验证，不追加UI压力矩阵或重跑已过的长时间Fake试验。

当前停止点：**只完成本段Checkpoint的Commit/普通单ref Push、远程SHA回读并释放本会话guard后停止。没有新批次代码、未提交源码、后台测试或在途SDK调用需要接管。** SESSION_HANDOFF无额外未记录信息，不机械重复写入。

## 显示丢帧定位与帧表格式化修复：Mac/Windows定向验证通过（2026-11-11）

用户明确接续排查、必要改码与验证；负责人Codex UNKNOWN、会话UNKNOWN，L2，主会话完成，无子代理。功能分支codex/d2-windows-integration-20261110，批前HEAD df3270f；只改帧表字节格式化、定向测试和必要证据，不改Reader/Trace/队列/负载/SDK。
复用已完成10分钟与60秒诊断。有效60秒原件复现120帧显示丢弃：约11.127–11.540秒GUI更新占住主线程，内含378ms viewport Paint；11.539秒首次显示丢弃，期间Reader仍以约250ms间隔读取。模型追加峰值58ms、GUI刷新函数13ms，故障机制是长绘制阻止GUI消费显示队列；这轮Mac/Fake没有Windows接收事件，不据此宣称原生唤醒故障。
补验确认慢viewport属于canFramesView；原事件约360ms非CPU时间尚未完整归因。内存观测轮无pageins且零显示丢弃，不能据单轮成功证明故障消失。一次原生采样工具干扰时序，导致补采轮心跳超2秒失败；Qt原失败、启动器误选辅助PID的异常及原始sample均保留，排除其对应用延迟的归因。
局部修复减少hex/ASCII逐字节临时QString分配，保持换行/大小写/十进制/RTR/Error/64B输出。固定20,000轮格式化269.9→42.4ms，单次下降84.27%，不等同整体UI提速。Mac真实Qt6.8.3/ASan+UBSan：UI16、日志32 PASS；修改后60秒/600,000帧全部交付UI、显示丢弃0、心跳188ms、排空221ms、Stop/释放60ms，Qt3PASS且无sanitizer诊断。
**未证明所有显示丢弃已消除，也未生成原生.trc；官方Trace写盘完整性仍UNKNOWN。** 既有未修复前零丢弃轮也完整保留，不能用本次零丢弃独占归因优化。
证据：功能工作区reports/Test_Evidence/Soak/20261110-ui-diagnosis/results.json（含原始诊断、采样失败、修改前后格式和定向测试）；源码a5ccb3b已普通Push并远程回读一致；Windows Run42880450940 / Job130055003143 SUCCESS：完整应用构建及Qt245PASS（含生命周期/数据行）、0FAIL/SKIP，新格式8行逐项PASS。仅下载校验10,182字节summary，SHA256 4579f0bc5f8b207b2e4766f230973821b447fd7ff95915bdd4cbece937f1be21，完整成功制品未下载。后续仅本批结果正常同步、远程回读和自有guard释放后停止，不扩压力矩阵或硬件操作。

## 10分钟软件验证完成：官方 Trace 写盘仍未验证（2026-11-10）

用户明确没有硬件、本批使用软件测试；负责人Codex UNKNOWN、会话UNKNOWN，主会话，L2。仅扩展既有Mac可选用例至600秒及必要证据，不改生产代码、Fake API、队列容量、SDK或Windows CI输入。
沿用功能分支codex/d2-windows-integration-20261110、实现d255534（批前HEAD 0a9e044）；真实Qt6.8.3/macOS ASan+UBSan，Fake输入10,000帧/秒、8B、CSV始终关闭。
600.010秒共6,000,000次成功Read、Read错误0；向UI交付5,696,652帧＋显示丢弃303,348帧，顺序核对无未说明缺口，终态队列空。
第5分钟通过UI暂停显示约30秒，Reader继续读取297,494帧、Fake Trace保持ON；该段显示丢弃单列，其他显示丢弃5,854帧。显示丢弃不作Trace丢帧结论。
输入封口后排空52ms，Stop/释放51ms；心跳峰值623ms，显示保留19,652帧（上限20,000），队列采样峰值3,999（默认4,000槽）。
RSS分钟采样峰值520.84MiB、最终483.79MiB，3分钟后拟合-2.23MiB/min，满足本批既定门槛；单轮结果不证明无泄漏。Qt3PASS（1功能＋生命周期）、0FAIL/SKIP，无ASan/UBSan诊断；首次用例编译访问protected方法失败原件保留，改用UI状态和丢帧计数后编译通过，产品测试只运行一次。
复用11项有效短时故障用例，不靠压崩、不重跑CI。目录拒绝/注入API错误/重名夹具只覆盖软件行为，SDK真实写失败及部分Trace文件保留仍未验证。
**本批没有创建CSV或原生.trc；Fake只验证Trace控制状态，不能据软件PASS声称官方Trace持续可靠存盘，采集完整性仍UNKNOWN。**
证据：功能工作区reports/Test_Evidence/Soak/20261110-10min-software/results.json、metrics/Qt原件/session/events及reused-faults.json；完整原始health留在同结果注明的本机runtime目录。Qt默认消息上限被既有重复debug触发，独立分钟指标与终态文件完整保留，不据消息截断推断无错误。
本批软件验证完成，仅正常Commit/Push本批差异、远程回读及释放自有guard后停止；不扩负载矩阵、原生/硬件操作或压力轮次。

## 原生 Trace 最小补验：环境核对后未执行（2026-11-10）

本次用户授权只补一个最小原生验证批次；负责人Codex UNKNOWN、会话UNKNOWN、主会话完成。按L2采集/持久化验收边界核对，本批仅记录环境与未执行结果，不改生产代码。
本机macOS12.7.6/x86_64，USB登记未匹配PCAN/PEAK名称；本会话没有已确认可调用的Windows＋原生PCAN驱动/SDK/设备＋现成被动台架输入，其他地点设备/远端台架是否可用为UNKNOWN。
**原生Trace生成、分卷、停止关闭、场景命名及原生文件导入五项均NOT_EXECUTED；完整性仍UNKNOWN。** 原功能软件结果复用且原件不改，Fake/文件夹具不证明SDK文件完整性；本批无Fake/压力/CI重跑，无实车或主动发送。
功能基线仍为codex/d2-windows-integration-20261110的1e15f3b（源码d255534）；证据为功能工作区的`reports/Test_Evidence/CaptureControl/20261110/native-trace-followup.json`。下一步仅在上述环境就绪后，按既有100MB分卷观察一次分卷、停止/释放、场景命名及逐卷导入；无独立输入对照不得据UI计数或导入成功声称完整。
测速分支本机HEAD为16fdf904（交接f57c975之后仅文档提交），保留现状，其旧业务源码0e01817不作功能基线。官方Trace仍为主记录，普通CSV保持关闭；不扩压力矩阵、重构或性能CI。
本批在未执行边界停止，仅同步本次记录并释放自有共享锁；无可继续的硬件测试进程。核对记录时间：2026-11-10T22:11:15+08:00。

## 主界面采集控制与场景标签完成（2026-11-10）

用户批准主界面开始/停止PCAN接收与Trace、显示暂停改名、可编辑场景框（默认巡航，含怠速/加速/减速），
并补充场景附在Trace文件名；Mac只提供实际Qt/Fake测试截图，不扩独立Mac发行/打包。
负责人Codex UNKNOWN，当前会话，L2，无子代理；沿用集成分支与P1 worktree，基线2d88902，源码d255534已Push。
PCAN新建/恢复配置等待显式开始；其他后端兼容。复用start/stop、被动拒发与释放UNKNOWN保护，无新Writer/线程或CSV功能。
场景1–80字符，采集中固定，保存在session.json；SDK不支持自定义basename，确认Trace OFF且设备释放后加timestamp_场景_前缀。
非法文件名字符替换下划线，不覆盖；重名失败保留原件并要求重试停止，不能开始新会话；原始分卷号/内容保留。
Mac真实Qt6.8.3/ASan+UBSan首轮9PASS/2FAIL，发现新连接首次操作错误文字被刷新清空；修正后控制/故障/CSV隔离
11PASS/0FAIL/0SKIP，现有UI8PASS/0FAIL/0SKIP，无sanitizer诊断。文件命名使用显式软件夹具，不冒充原生Trace。
Windows Run42817094855 / Job129832823107 SUCCESS：完整应用及D2 128/D1 11/协议51/网络5/UI8/日志23/隔离11
PASS，合计237行（含生命周期/数据行）、0FAIL/0SKIP；新增五个采集控制必需行、原生DLL/事件/queue必需行均PASS。
实际2CPU，Job789秒/workflow792秒；应用构建296.68秒、P1构建321.02秒；缓存138命中/109未命中/0错误。
Qt准备步骤26秒，未隔离纯解压。此轮混合缓存，不能用作全冷缓存2/4核基准；用户询问性能对比方法，尚未启动新测速。
证据：worktree reports/Test_Evidence/CaptureControl/20261110/results.json、原始Mac失败/复测、截图及Windows小摘要。
只下载校验10,146字节summary（SHA256 30c6b6bf5599e67dc7072a8ad1d8990900061de3b8f09a9b5376384dd804cb86），
全量成功制品13764643943仍在GitHub，未重复下载。真实设备/Trace生成、关闭及完整性仍未验收；不重跑压力/无关研究。
本批代码及必要验证完成；后继仅结果/文档同步[skip ci]、远程回读和释放自有guard后停止，不自动进入2/4核测速。

## 关闭CSV的接收与UI定向验证完成（2026-11-10）

用户明确普通CSV不属于当前使用/验收目标，并批准开始下一步。负责人Codex UNKNOWN，当前会话，L2，无子代理。
沿用codex/d2-windows-integration-20261110与P1既有worktree，基线68a1bf5；仅增加可选Mac soak中的独立用例、
直接README及必要结果，不改生产代码、原CSV用例/失败证据或Windows构建输入。旧CSV场景不是当前主记录验收目标。
真实Qt6.8.3/macOS ASan+UBSan、Fake PCAN，10k帧/秒、8B、180秒，默认4000槽队列/20000显示上限：
1,800,000帧全部按序交付UI，display drops=0、序列缺口=0，CSV始终关闭且未创建CSV文件；GUI最大心跳211ms，
Stop/释放56ms。Qt3PASS（1功能+2生命周期）/0FAIL/0SKIP，无sanitizer诊断；进程墙钟183.154秒。
Fake Trace在Stop前ON，Stop后confirmed_off；API read_ok/received均1,800,000、read_errors0，capture_failure=false、
release_unknown=false，诊断正常关闭；capture_completeness仍UNKNOWN。显示缺口独立统计，不冒称Trace缺口。
证据：当前worktree reports/Test_Evidence/Soak/20261110-ui-only/results.json；复用既有队列满/显示暂停隔离及Windows结果，
不重复CI。3分钟及单次负载差异不能证明长期稳定或CSV是旧失败唯一原因；Fake不生成原生TRC，真实Trace文件仍未验收。
本批验证完成，不需要生产代码修复；正常Commit/单ref Push、远程回读并释放本会话guard后停止，不进入CSV优化或架构改造。

## 20分钟固定负载试验未通过，已提前停止（2026-11-10）

用户批准20分钟持续压力验证；L2，负责人Codex当前会话，无子代理。沿用集成分支与既有Mac Qt/SDK/ASan构建，
基线9ef8f14；只增加默认OFF、Mac专用、普通CTest不执行的独立soak程序，不改生产/既有测试或现有Windows目标输入。
计划10k帧/秒、8B、1200秒/12,000,000帧，默认4000槽队列与20,000显示上限，CSV预算1.5GiB；阈值见inputs.json。
未进入阶梯加压或崩溃极限测试。

实际UTC10:16:54启动，进程约109.96秒后FAIL退出；采集约104.838秒首次记录994帧displayDropped，随后正常Stop并释放。
Qt2PASS（init/cleanup）/1FAIL（soak）/0SKIP，无sanitizer诊断。测试没有崩溃、没有修改阈值/队列或减负载重跑。
API最终read_ok/received1,050,318、read_errors0，capture_failure=false，release released，Fake Trace显式Stop前ON后OFF。
原CSV58,587,042字节、1,047,335完整行，序列0..1,047,334连续、无坏行；明确display drops994，其他差额1,989含未排空
停止尾部，未直接测得其归属，不把所有差额都算作运行丢帧。原始CSV/Qt输出/完整health留本机忽略runtime。

最后资源采样在60.002秒：约59.8万帧、RSS515,588,096字节、CPU59.4%单核、心跳峰值317ms、采样队列峰值2714。
这不是失败瞬间的资源快照。采样峰值不能否定瞬时队列满；GUI延迟与Fake源/worker突发调度的具体根因仍未证明。
未到180秒RSS预热完成，无法判定长期内存趋势；专门的成功后Stop/Start阶段与12M行终验未执行，20分钟稳定性未获得。
本次为Mac ASan/offscreen+Fake PCAN，不代表原生SDK/设备/Trace写盘或实车；正常Windows集成证据仍复用，不冒称长测通过。

证据在当前worktree reports/Test_Evidence/Soak/20261110-20min/results.json、实际命令/输入与二进制哈希、metrics、Qt失败
及events/session；大CSV不上传。本批就此保留失败并停止，后续先按时间点定向定位显示消费/worker节拍，再决定修复或其他负载。
正常Commit/单ref Push当前集成分支、远程回读后释放自有锁；Mac专用可选目标的变更不改变既有Windows编译输入，复用旧CI，
不因发布此失败证据重复Windows验证。最终SHA以分支与本会话回执为准。

## 接续必读：当前关键要求与功能入口（2026-11-10）

长期产品取舍以主工作区[PROJECT_REQUIREMENTS.md](PROJECT_REQUIREMENTS.md)的R-MVP-GOAL/MIN/TRACE/CSV/SUPPORT为准；本段仅摘录当前约定和接续入口。下方各批次为历史结果，不以旧停止点或旧源码覆盖较新授权。此次仅归档需求与Checkpoint，L0，负责人Codex UNKNOWN，无新测试。

- **唯一首要目标是稳定持续保存原始报文，出错尽可能发现/报告，不能确认完整性就明示。其他功能能不要就不要，只保留或新增直接支撑主目标的最小能力。**
- **官方Trace（.trc）是当前主记录。普通CSV不启用、不双写，不作为后续优化目标或主链路压力测试负载。遗留CSV/分析能力不是必须保留的产品目标；是否裁剪按后续具体任务处理，本次不执行代码删除。**
- 应用队列用于UI及既有可选CSV，官方Trace不经此队列；显示丢帧应提示，但不等同Trace丢帧，也不能据此保证Trace完整。接收线程仍须持续CAN_Read。
- 主界面开始/停止必须控制PCAN接收与Trace；暂停/恢复显示只影响显示。PCAN新建/恢复配置等待手动开始；失败或释放UNKNOWN不得伪装成功。
- 采集场景默认巡航，预置怠速/加速/减速，允许直接输入自定义文字（1–80字符）；采集中固定并随会话保存。
- 场景附加到最终Trace文件名：确认Trace OFF且设备释放后加时间和场景前缀，保留原分卷号/文件内容；非法文件名字符替换，不覆盖，命名失败保留原件并提示重试停止。
- 只按已批准的Windows x64、原生PCAN-Basic、单通道Classic CAN、被动fail-closed/拒发范围推进。Mac仅现有真实Qt/Fake测试和截图，没有独立Mac发行包。
- Fake/软件测试不等于原生设备或真实Trace写盘验收；实际Trace生成、分卷、关闭及文件完整性仍待设备验证，不自行操作实车或主动发送CAN。
- **继续功能开发/测试使用 codex/d2-windows-integration-20261110，功能提交1e15f3b（实现源码d255534）。工作区：reports/Development/backup-runtime/p1-fixes-20261109/worktree。**
- **codex/d2-windows-cold-replay-20261110仅是测速分支，保留旧业务源码0e01817；不得把它当作最新功能基线或擅自合入功能分支。**
- 无缓存设置只用于测速；未修改功能分支日常缓存设置。当前仓库保持用户设置的Private，不自动切换可见性或追加测速。
- 对照报告：reports/CI_2core_vs_4core_20261110.md。功能证据：上述功能工作区内reports/Test_Evidence/CaptureControl/20261110/results.json；其他原始结果见下文各批次入口。
- 继续测试前按现行AGENTS取得共享锁，复用已有结论；只补实际缺口，不重复旧审计/已通过CI或无目的加压。默认主会话完成，未获明确授权不启动子代理。

本次Checkpoint补充后仅正常同步、远程回读并释放自有guard，不启动新开发或测试。

## Private同条件2核冷编译复测完成（2026-11-10）

用户切为Private并明确“好了”；API核验private=true后只复跑一次。L1，负责人Codex UNKNOWN，当前会话，无子代理。
复用测速工作区reports/Development/backup-runtime/d2-cold-replay-20261110/worktree；无CI/业务源码修改。
同一Run42821355613：Attempt1 / Job129847395804为Public4核，Attempt2 / Job129855269058为Private2核，均SUCCESS。
两轮CI提交完全相同56f8b46、业务源码0e01817；host确认4/2CPU，同Windows镜像20261101.353.1、MSVC14.44.35207、Release/Ninja。
两轮编译缓存均完全绕过（launcher为空、sccache_ready=false），Qt安装缓存关闭；相同构建目标，功能测试均NOT EXECUTED。
Private2核→Public4核：应用476.19→170.02秒（4核约减少64.3%）；P1程序482.50→178.64秒（约减少63.0%）；
Fake53.15→19.38秒、D1 15.81→5.76秒；整轮Job1134→467秒（18分54秒→7分47秒）。
Qt准备49→42秒，仍包含下载/安装/解压，不是纯解压；单次配对还含内存/宿主机/I/O差异，不把全部收益归因核数。
Private轮13:20:48Z→13:39:42Z；只下载校验4,665字节summary，SHA256 d190199df7645d7b9bb6755bc7c40ad9946e2b51d4719506632eaea9f326e14e。
证据：测速worktree reports/Test_Evidence/D2/CIOptimization_20261110/cold-replay-private-2core/results.json及windows-summary；
原4核与旧零命中结果冻结保留。当前功能分支1e15f3b与源码不动，仓库保持用户设置的Private；不自动切回Public或追加测速。
本批比较完成，后继仅结果同步[skip ci]、远程回读和释放本会话guard后停止。

## 旧零命中任务的4核冷编译复跑完成（2026-11-10）

用户要求找出今天零命中任务并只复跑一次。L1，负责人Codex UNKNOWN，当前会话，无子代理。
旧Run42779450232 / Job129705679206，业务源码0e01817、2CPU，编译缓存0命中/247未命中（仍有缓存写入）。
为保留业务源码与当前功能分支，独立codex/d2-windows-cold-replay-20261110分支从0e01817开始，只改CI及必要证据。
工作区reports/Development/backup-runtime/d2-cold-replay-20261110/worktree；CI源码56f8b46已Push。
新Run42821355613 / Job129847395804 SUCCESS，实际4CPU；同镜像20261101.353.1、MSVC14.44.35207、Release/Ninja。
编译缓存完全绕过（C/CXX launcher显式为空，sccache_ready=false）；Qt安装缓存关闭，既有远程缓存未删除。
一次运行，应用/测试程序源码与旧轮一致，完整构建通过；不执行已知异常旧用例，不计功能回归PASS，不与旧失败Job总时长直接比较。
应用构建503.43→170.02秒（约减少66.2%）；P1构建534.63→178.64秒（约减少66.6%）；Fake57.93→19.38秒，D1 17.66→5.76秒。
Qt准备62→42秒，包含网络/安装/解压；旧Qt缓存实际命中状态未由摘要确认，不能视为纯解压或纯CPU因果比较。
Job13:05:34Z→13:13:21Z，共467秒。只下载并校验4,600字节summary，完整成功制品13767472965未下载；不再追加运行。
证据：测速worktree reports/Test_Evidence/D2/CIOptimization_20261110/cold-replay-4core/results.json，含两轮host/exits、旧缓存与新关闭证据。
单次观察还含宿主机/内存/I/O及旧缓存读写开销差异；不能把约3倍构建加速全部归因核数，也不改变现有功能验收结果。
当前功能分支codex/d2-windows-integration-20261110的1e15f3b不动。后继仅结果同步[skip ci]、远程回读和自有guard释放后停止。

## D2/P1 集成与普通日志故障隔离完成（2026-11-10）

用户批准独立集成与Fake PCAN隔离；L2，负责人Codex，当前会话，无子代理。集成分支
codex/d2-windows-integration-20261110，复用原P1 worktree reports/Development/backup-runtime/p1-fixes-20261109/worktree。
P1 a7f92c0与D2 98e5a9c以merge 0e01817汇总，产品源码自动合并，状态/决策冲突保留双方历史；原P1/D2/main引用保留。
新增隔离目标复用原D2 FakeApi（定义字节一致），实际CSV Header/普通/过滤行/flush故障后，继续接收新帧，
Trace控制ON、无额外Set/Uninitialize/Initialize，capture flags与events保持UNKNOWN；CSV新文件重启不重启PCAN，
显式Stop才关闭Trace并释放一次。普通CSV故障单独注入，PCAN events/Trace存储保持健康。

本机真实Qt6.8.3/macOS x86_64/ASan+UBSan五个CTest通过，Qt协议51/网络5/UI8/日志23/隔离6 PASS，均0FAIL/0SKIP。
首轮Windows Run42779450232应用/D2/D1/协议/网络/UI通过，但periodic flush夹具的无效CRT描述符触发0xc0000409，
日志XML空且隔离未执行，原始失败保留。改用有效只读描述符制造真实flush拒写，不关闭CRT检查、不改产品/断言/阈值。
修正后Mac日志23/隔离6复测PASS、无sanitizer诊断；这些与首轮93行是不同运行，不合称同一轮最终93PASS。

经验证源码119b9cd747cf67f05707fc60296a690838493018，Windows复测Run42782738309 / Job129716436819 SUCCESS：
完整应用构建、D2 128/D1 11/P1协议51/网络5/UI8/日志23/隔离6 PASS，均0FAIL/0SKIP，实际合计232行含生命周期/数据行。
原生DLL/ReceiveEvent/queueSpsc及四类隔离必需行均PASS。首轮冷缓存0/247，应用编译503.43秒、P1构建534.63秒；
复测缓存241命中/6未命中/0错误，Job286秒。仅必要修正后复测，无冷热矩阵或压力扩批。

证据在上述worktree的reports/Test_Evidence/Integration/20261110/results.json，首轮失败与Mac原件、最终Windows小摘要已保留；
最终成功全量原件仍在GitHub Artifact13746782910，未重复下载。Mac隔离为非原生GUI核心旁的真实Reader/Diagnostics+既有标量替身，
不冒充Windows ABI或Mac原生PCAN应用验收；Windows为原生类型+Fake API。设备/原生Trace写盘、实车、断电、长时RSS/CPU与
可移植文件级不完整标记均未验收；不新增普通日志错误写events的产品功能。D2整体硬件边界仍PARTIAL。

本批实现与受影响验证完成，后继仅结果/文档收尾[skip ci]，源码与已验证提交一致。正常单ref Push/远程回读后释放自有锁停止；
最终交付SHA以本分支与本会话工具回执为准。规则文件未改，沿用主工作区现行规则为执行入口、规则分支为发布版本的既有约定。

## 日志故障与状态边界独立补验完成（2026-11-10）

用户明确“开始 并且重命名”，范围为上一轮确认的P0故障注入与少量P1状态边界，完成后停止。
负责人Codex，当前会话01a1c3ad-a38c-7222-886a-2f2ec6cfade7，L2，无子代理；会话已通过原生工具
重命名为“BlueV8 日志故障与边界补验”，未重命名文件/分支。沿用P1分支与worktree，基线74fef48。

Header负值/短写/flush失败、首/第三行负值及短写、失败后禁写、精确保留完整行和短写前缀、失败批次
计数不增及错误保留、新文件重启、空/单帧、19,999/20,000/20,001/40,001边界、真实菜单三次Start/Stop、
普通/过滤切换与idle/切换/失败后取消已覆盖。P1专用translation unit包含生产framefileio.cpp，仅测试构建
带I/O注入；生产应用继续编译原文件且无测试宏，已核对实际CMake规则。不改公共头/CSV格式/PCAN链路。

首轮18PASS/5FAIL/0SKIP，五项均指向重复Stop误报新错误或重复警告；保留原件，最小修复为已停止时
直接返回既有成功/失败结果、不再次I/O/弹窗。同组复测23PASS/0FAIL/0SKIP（21功能/数据行+2生命周期），
2,172ms，无ASan/UBSan诊断；沿用真实Qt6.8.3/macOS x86_64/现有ASan+UBSan增量目录，无重装。
证据为P1 worktree下reports/Test_Evidence/P2/20261110-logging-followup/results.json、Qt原件及commands。
旧15/8 PASS和10万帧短时负载复用，不重复跑压力测试；未执行D2/P1集成、PCAN故障隔离、长时RSS/CPU趋势、
解析模糊测试或硬件/Windows/实车。文件级可移植不完整标记仍未定义，当前标记是GUI证据；计数不代表断电持久化。

本批主会话差异/调用链审查与定向验证完成；按既有授权正常Commit/单ref Push当前P1分支、远程回读，
最终同步SHA以本分支Git与本会话工具回执为准。同步后释放自有共享锁并停止，不自动进入后续集成/压力批次。

## 连续日志故障反馈与GUI持续输入修复完成（2026-11-10）

用户明确“开始”执行只读分析建议的前两项；负责人Codex UNKNOWN、会话UNKNOWN，L2，主会话，无子代理。
沿用P1分支codex/p1-fixes-20261109及既有worktree，基线22b2d32。普通连续CSV检查表头/行写入、
周期/最终flush及close错误，首次错误锁存，停止记录并显示FAILED/incomplete；失败后不自动写结束备注。
新文件重置计数；最终flush失败保留关闭窗口的提示机会。仍为同步I/O，不新增Writer/自动重试。

首轮实际复现22,000帧单批突破20,000显示上限，后继持续输入显示120,690帧，以及初始化读取未初始化
ignoreDBCColors、MainWindow析构事件过滤器访问已释放Ui。原始Qt/ASan/UBSan失败保留，未称首轮通过。
增量修复为接收批次逐帧按配置上限淘汰旧显示帧、初始化布尔值、Ui释放前卸载相关过滤器；原始输入批次与
CSV日志保留全部接受帧，不改Manager排空算法/队列协议。显示上限不等于总RSS/导入或overwrite哈希上限。

修正版同一既有真实Qt6.8.3/macOS x86_64/ASan+UBSan：日志目标15PASS，原UI目标8PASS，各0FAIL/0SKIP，
无sanitizer诊断。名义10,000帧/秒的100,000帧全部按序到达、源队列丢帧0、CSV100,001行（含表头）、
显示保留20,000；实测10,016ms，含人工120ms GUI停顿的最大心跳间隔261ms，最终flush7ms。
仅短时offscreen合成输入；Windows、设备/原生Trace、实车、真实拔盘/断电与小时级稳定性均未执行。

证据在上述P1 worktree的reports/Test_Evidence/P2/20261110-logging/results.json与原始Qt/commands。
编译失败原件留既有本机runtime；通过日志与必要失败原件随本批提交。必要审查与定向验证已完成，
按授权普通Commit/单ref Push并回读后释放自有共享锁；最终提交以该分支Git HEAD/本会话回执为准。
停止在本批，不合D2/main、不扩解析模糊测试/状态组合或实车任务，D2整体仍PARTIAL。

## 两项优先P2修复完成（2026-11-09）

用户批准的DBC浮点端序与ISO-TP序号/跨流重组两项已完成，沿用独立分支 `codex/p1-fixes-20261109`、worktree `reports/Development/backup-runtime/p1-fixes-20261109/worktree/`，基线 `7d04d0b`。负责人Codex UNKNOWN、会话UNKNOWN。文本/图形共用按信号端序的浮点解码和实际字节范围检查；重组按bus/原CAN ID/格式/方向/扩展地址隔离，校验递增及回绕序号，重复/跳号丢弃该流。复用现有Qt6.8.3/CMake和ASan+UBSan构建目录，协议目标51PASS/0FAIL/0SKIP（23新增+26保留功能/数据行、2生命周期行），无sanitizer诊断。证据 `reports/Test_Evidence/P2/20261109-priority/results.json`；兼容理由及运行入口见分支 `unit_tests/p1/README.md`。Windows/硬件未执行，本批主会话完成，无子代理。只普通Push本分支并回读后释放自有锁停止，不扩其他P2，不合D2/main；最终提交以分支HEAD/工具回执为准。

## P1六项修复完成（2026-11-09）

用户授权的六项P1在独立分支 `codex/p1-fixes-20261109` 完成，基线 `abed8a3`，worktree `reports/Development/backup-runtime/p1-fixes-20261109/worktree/`。负责人Codex UNKNOWN、会话UNKNOWN。ISO-TP/DBC字符串/MQTT边界、UDP逐包处理、回放序列所有权及发送记录线程所有权已修复；独立Review无新增生产阻断。本机真实Qt6.8.3、AppleClang14、ASan+UBSan定向协议28/网络5/UI8 PASS，各0FAIL/0SKIP，协议网络V1+UI定向V2；失败原件保留。必要结果见 `reports/Test_Evidence/P1/20261109/results.json` 及该分支 `unit_tests/p1/README.md`。Windows、硬件及TSan未执行；D2和main引用未改。源码及测试提交 `70267633aec61b4ee34e784ac09d97384c20506b` 已普通Push并远程回读一致，开发批工作区干净且共享锁已释放。本次仅补最终Checkpoint并同步，随后安全收尾；停止在六项P1，不扩P2或下一批，不合D2/main。后续仅按用户新指令接续。

## D2 CI Qt/Python 优化与阶段计时完成（2026-11-10）

接续：用户自行新建 Astra 会话，先基于已有结果只读分析 CI/工作流程优化；本会话未启动分析。公开复测及 Ninja v7 Windows 验证见 `reports/Test_Evidence/D2/CIOptimization_20261110/qt-python-repeat-results.json`，私有结果见本节下文，复用已有证据。缓存保持10GB以内为用户约束，仓库实际驱逐上限未核实。

用户授权检查现有流程规则并测试CI优化；负责人Codex UNKNOWN、会话UNKNOWN，主会话L1，无子代理。沿用D2分支/worktree，基线ceba72f；仅workflow、CI脚本、直接README和必要证据/状态。Python安装工具固定3.14（实际3.14.10），复用原Qt缓存键/Qt6.8.3/模块与sccache命名空间，不改产品、用例/阈值、SDK或main/P1引用。现有AGENTS/Skill/工程协议已覆盖证据复用、定向验证、避免重复CI和必要交付；D2 README补充普通测速单次保留缓存、冷热/并行矩阵需明确问题、CI与分析交付耗时分开及尽快报告终态，不重复增加通用规则副本。

配置提交c1cbc4bbd9b00e65a650a6f7f8d2a2f37be72a2f普通Push并回读一致；Run42751322079 / Job129615379808 SUCCESS，2026-11-10 11:44:01→11:46:37+08，Job156秒（2分36秒），workflow调度到Job3秒。相比上次4核191秒少35秒/18.3%；Qt步骤66→25秒，Python依赖56.21→14.43秒，Qt缓存恢复7.32→7.89秒，原3个源码wheel均改用预编译包。实际4CPU、同镜像/MSVC/编译参数，缓存126/129命中，1次既有非致命写入错误；完整应用及D2 Qt128/D1 Qt11 PASS，0FAIL/0SKIP、必需项PASS。单次热缓存观察，不据此隔离所有因果收益，未另做冷热/并行矩阵。

新增Ninja计时初版只认v5，本次Runner的Ninja1.13.2输出v7，计时摘要缺失而构建/测试正常。已修正兼容，实际PowerShell函数对本次3份原始Windows日志本机解码通过；未为此重跑完整Windows CI。应用纯构建36.26秒；自动生成主命令11.84秒、链接0.96秒，CMake配置另15.13秒；并发命令累计时间不能当墙钟。必要原件/比较/真实验证见 `reports/Test_Evidence/D2/CIOptimization_20261110/qt-python-optimization/results.json`；失败/完整诊断原件本机runtime保留。后继仅计时读取修正与结果收尾[skip ci]，正常单ref Push/回读、自有锁释放后停止，不继续产品优化或D3。

2026-11-10 用户改为私有后明确要求单次复测：Run42753449532 / Job129622206716 SUCCESS，源871c8d9，实际2CPU、同镜像/MSVC/编译参数，Job189秒（3分09秒），相对公开4CPU的156秒多33秒。Qt准备25→37秒，依赖安装13.51→16.18秒、缓存恢复8.94→17.14秒；缓存仍命中，未现场编译Python依赖，下载后恢复阶段约4.91→11.60秒。应用步骤51→70秒，D2 Qt128/D1 Qt11 PASS、0FAIL/0SKIP，编译缓存仍126/129命中、既有非致命写入错误1。只读一次小摘要；因用户追问Qt原因，另取对应两份Job日志分析内部时标，原件runtime保留。结果 `reports/Test_Evidence/D2/CIOptimization_20261110/private-qt-python-results.json`；仅单次环境对比，不隔离CPU/网络因果。仓库当前私有，脚本无需修改。

## D2 CI 优化验证完成（2026-11-10）

本批负责人Codex UNKNOWN、会话UNKNOWN，主会话完成，无子代理。D2分支 `codex/d2-windows-validation-20261107`，基线 `2686daf32ebbeaf9cf853b3f8565efa94c295e5a`；经验证的CI配置提交 `fae9155e296c4a49a3cf7524d8aad02858c58e0b` 已普通单ref Push并回读一致。仅改workflow/CI脚本及直接相关说明、结果；未改产品源码、测试用例/阈值、SDK、main/P1引用，不扩D3。

同一Job拆分应用构建、测试程序构建、D2/D1测试；成功只输出摘要，完整原件继续留CI制品，另有约4.3KB的独立小摘要制品供计数/时标/编译参数/缓存统计。固定Qt安装Action、sccache-action v0.0.11与预编译sccache v0.16.0；Qt6.8.3/架构/模块保持原值并启用缓存。MSVC x64 + Ninja Multi-Config + Release，按实际2 CPU并行，实际launcher/宏/参数已核对，无共享/Zi编译PDB。缓存安装/启动失败及server I/O配置了正常编译回退，不吞编译/测试失败。

复用旧Windows Run42619283420 / Job129166951695的603秒Job基线；新Run42658438396：冷Attempt1 / Job129303156013成功，806秒（慢203秒、33.7%）；不同Runner热Attempt2 / Job129311387095成功，219秒（省384秒、63.7%）。三者Job排队均2秒，workflow调度到Job开始另为3/3/4秒，均单列；Qt准备84/107/70秒。冷/热产品源码及测试内容相同，两轮均D2 Qt128、D1 Qt11 PASS，0FAIL/0SKIP，原生DLL装载/事件及queueSpsc必需项PASS。冷缓存0命中/129未命中，热126命中/3未命中（97.7%）；不可缓存均0。每轮各1次非致命缓存写入错误，详细原因未追加调查，不据此承诺固定提速。

2026-11-10 公开Runner单次复测（用户明确要求重跑一次，未清缓存/未另做冷热两轮）：同一配置提交fae9155，Run42658438396 Attempt3 / Job129591086516 SUCCESS，实际cpu_count=4、同MSVC/镜像/编译参数，Job191秒，相对上次2核219秒少28秒（12.8%）。应用编译56.78→43.82秒；缓存125命中/4未命中（96.9%），不可缓存0、非致命写入错误1；D2 Qt128/D1 Qt11 PASS且0FAIL/0SKIP，必需项PASS。仅下载4.3KB小摘要。内存未由原脚本采样，16GB仅为官方公开Runner规格。此为单次观察，不能单独归因于CPU、内存或Ninja；用户随后提出精确对照，目标正在澄清，尚未启动。结果 `reports/Test_Evidence/D2/CIOptimization_20261110/public-runner-single-results.json`，原结果冻结。

本机actionlint、PowerShell语法、日志退出码及Qt摘要拒绝路径检查通过。首轮Run42657747760在MSVC cmd引号处失败，修正后才取有效冷/热样本；失败原件保留，未以失败样本比较性能。必要证据 `reports/Test_Evidence/D2/CIOptimization_20261110/results.json` 及原始小摘要/时标；成功全Job日志未下载。仅此一次有效冷/热比较，不追加跑快。D2整体仍PARTIAL；设备/实车/原生采集/Trace持久化与网络文件系统未验证。

后继收尾仅本批结果/必要Checkpoint与交接 `[skip ci]`，源码与已验证提交相同；最终同步SHA以本分支HEAD/交付回读为准。普通Push/回读并释放自有共享锁后停止，不自动继续下一批。

## D2-DIAG-01 恢复与指标增量完成（2026-11-09）

负责人Codex UNKNOWN、会话UNKNOWN。用户授权本批基线 `e1f9f563dbca4bbd9ac779cd0820bcc62bfa5aae`，沿用D2分支/worktree。源码 `617a952c54433eb98e09f071c67e2dd3d490a55d` 已普通Push并回读一致。schema2/protocol1 active.lock（QLockFile，staleLockTime=0）覆盖Session写入；同Diagnostics Worker在Ready后分步恢复直接子目录，持锁重读、QSaveFile原子修补，跳过活动/已关闭/已恢复/旧无效及链接/Junction。health统一Session ID；Waiting/Ready/Failed与2秒超时分开，文件失败立即error报告仍继续CAN；实际结束时刻/首次原因、Trace最终三操作、分类/时间/drain/队列采样峰值已增加。不改接收架构/API/4096/250ms/SPSC及MainWindow/Manager，不扩D3。

唯一Reviewer指出的drain末批次终态竞态和测试夹具问题已修复并复核，无剩余发现。本机Qt6.8.3/Fake/ASan+UBSan首轮43PASS/1FAIL/0SKIP（异步反馈断言时序），修正夹具后两用例4PASS/0FAIL/0SKIP，42功能行覆盖，无sanitizer诊断；非单轮44PASS，原始编译/测试失败保留。Windows Run42619283420 / Job129166951695 SUCCESS：完整应用构建成功，D2 Qt128/D1 Qt11 PASS，均0FAIL/0SKIP，本批13行均PASS，实际QProcess活动锁/异常退出恢复/重复跳过及符号链接/Junction已执行。D1为既有CI自动包含。证据 `reports/Test_Evidence/D2/DiagFollowup_20261109/results.json`、原始Qt/commands及windows-result.txt；完整decoded日志本机runtime保留，未下载SDK/应用制品。

源码与已验证提交保持一致，后继仅结果/状态/必要交接收尾[skip ci]；最终同步SHA以分支HEAD/工具回执为准，普通Push回读后释放自有锁停止。适用合作实例和本地常规文件系统；网络/虚拟FS/主机克隆、设备/原生SDK采集、实车与原生Trace写盘未验证。Trace仅API观测，不证明文件完整持久；慢盘可能造成采样缺口/保留对象，flush不证明断电持久化。主工作区其他改动保留，main/P1引用不改。

## D2-DIAG-01 完成（2026-11-09）

负责人Codex UNKNOWN、会话UNKNOWN。用户授权及四项审计约束已落实；D2分支 `codex/d2-windows-validation-20261107`，基线 `abed8a39b04972319c0bc2dc466cca6d516c69b2`，沿用D2 worktree。源码提交 `2e13b4437f495fd4cbd40ae11fc97eae729aba67` 已普通Push/远程回读一致。原子Read指标、GUI完成心跳、LFQueue近似深度、独立低优先级诊断线程、3600次实际采样内存环形与全Session health.jsonl/session.json已实现；不新增PCAN API，不改4096批次/250ms watchdog及events/Trace契约。启动/旧诊断join等待2秒上限；诊断故障不停止CAN，退出超时保留owner并阻止新Session/替换。遗漏/写耗时/首次Stop尾段遗漏及不完整标记已覆盖。

唯一只读Reviewer的P2已修复并核对，无剩余发现。现有Qt6.8.3/Fake、ASan+UBSan本机定向31PASS/0FAIL/0SKIP，无sanitizer诊断；Windows Run42590816754 / Job129071691426 SUCCESS，完整应用构建及D2 Qt115/D1 Qt11 PASS，均0FAIL/0SKIP，本批10个诊断测试行均PASS。D1为既有CI自动包含。原始必要证据 `reports/Test_Evidence/D2/Diag01_20261109/results.json`、Qt日志及windows-result.txt；完整decoded job日志本机runtime保留，不下载SDK/应用制品。源码与经验证提交保持一致，后继仅结果/状态收尾[skip ci]；最终同步SHA以本分支HEAD/工具回执为准，普通Push回读后释放自有锁停止。

Trace仅Reader已有API观测及年龄，不证明文件增长/落盘/无漏采；真实设备/原生SDK采集/实车/原生Trace写盘与长时性能未执行，D2整体仍PARTIAL。慢盘可能造成采样缺口，永久阻塞磁盘会阻止安全释放，flush不证明断电持久化；legacy raw delete仍要求prepare-before-delete，不提供驱动取消。P1/main引用未改，不扩D3。

## 当前完成：PCAN 回调与资源所有权修复（2026-11-08T21:39:31.054667+08:00）

用户本批三项修复完成并停止。D2分支codex/d2-windows-validation-20261107，基线49ff523a6d32e9e5a2d02d7b172a4a6789629dad；源码f746b748f6cfc847cdc993c902befa45a7e00fc5已普通Push/远程回读。回调源Stop时停用保留，notifier解绑后按SDK释放确认关闭HANDLE；generation隔离旧continuation；Remove/Reset/退出在delete前prepare、迁回GUI并join worker，正常Stop仍能Start。UNKNOWN保留原owner/API/HANDLE/worker，再次Remove/Reset作一次明确worker释放重试。

独立Review无生产阻断。复用本机Qt/CMake/SDK/build：21功能项覆盖通过，3个Windows专属项本机NOT RUN；V1真实GUI重试selection失败及V2修复、V3测试加强原件保留。Windows Run42484810995 / Job128744264267 SUCCESS：应用构建、Qt PCAN105/D1 11 PASS，均0FAIL/0SKIP，四组新用例及Stop/Start已通过；D1为既有CI自动包含。证据reports/Test_Evidence/D2/Lifetime_20261108T205225+0800/results.json、review-summary.md、tester/和windows-result.txt；完整decoded日志及运行时位于reports/Development/backup-runtime/d2-lifetime-20261108T205225+0800/。

剩余约束：对象owner须先prepare成功再delete/replace，析构兜底不承诺任意未经prepare的跨线程raw delete安全；持续释放失败会保留资源至显式重试成功或进程结束。真实硬件、原生SDK采集及Trace写盘验收NOT RUN，D2整体仍PARTIAL。未改接收架构/4096批次/250ms watchdog、旧配置/波特率/时间戳或CI，不合main。源码与已验证提交保持一致，后继仅结果/状态收尾[skip ci]；最终SHA以分支HEAD/回执为准，普通Push核对后释放自有锁。负责人Codex UNKNOWN、会话UNKNOWN。

## 当前批次完成：两项遗漏修复（2026-11-08T15:08:18.200443+08:00）

用户批准的两项遗漏已修复并验证，停止在本批。负责人Codex UNKNOWN、会话UNKNOWN；沿用分支codex/d2-windows-validation-20261107、既有D2 worktree，基线3a80c08422be4c5f5da272d66b74b843bf45edbc。源码提交4e1b6bf864ef313f8eccef08deaf6e6b92de82d9已普通单ref Push并远程回读一致；后继收尾提交仅本批状态/必要Windows结果和原始证据、使用[skip ci]，源码与已验证提交一致，最终同步SHA见该分支HEAD及本会话工具回执。不改main、公共时间模型、其他设备、SDK或CI，不进入下一批。

配置：自动恢复遇工厂null或既有必需数组长度异常，保持原connections配置，保护持续至窗口对象销毁，列表编辑/Reset/提示确认/隐藏重开不会自动解除；有效条目可继续恢复，必需数组不齐仍整组拒绝、不猜对应。一次非阻塞弹窗及持久窗口文字明确“原配置保留，本次列表修改不自动保存”。正常恢复、非空初始化失败保存、旧可选字段默认及其他QSettings偏好保持原行为。时间戳仅PCAN接收和TRC1.1改TimeStamp(0,totalUs)，原展开/舍入/时基不改。

独立reviewer无生产阻断。本机macOS12.7.6/x86_64、AppleClang14、真实Qt6.8.3/Fake、ASan+UBSan，定向25功能项覆盖通过（首轮21项+V3四个兼容行，不是单轮27PASS）。新增测试的QVariantList单元素构造和既有2Mbps默认值期望已精确修正，生产/依赖hash全程不变；V1 23PASS/4FAIL、V2 2PASS/4FAIL、V3 6PASS/0FAIL，均0SKIP，失败原件保留。Windows Run42456523515 / Job128656603781 SUCCESS：完整应用配置/编译/链接与CTest通过，真实Qt PCAN96、D1 11 PASS，均0FAIL/0SKIP，新增配置/跨秒用例逐项PASS；D1是既有CI自动包含，并未新增手动D1回归。

证据入口reports/Test_Evidence/D2/Omissions_20261108T143459+0800/results.json、review-summary.md、tester/及windows/。本次Artifact13608316046已下载解包，ZIP SHA256=7b805f3e4d95056b5b2dad1da47bc78e85efbb0cb9f4ef1d12082f4b401e5490，与GitHub digest一致；必要原件已同步，完整ZIP/其余原件/decoded job日志和工具环境仅本机runtime d2-omissions-20261108T143459+0800保留。原始日志空白不修剪。旧Windows制品归档未处理，不冒称完成；D2整体仍PARTIAL，原生设备/SDK采集、Trace写盘、全GUI与硬件验收未执行。

主工作区main/C4、根暂存及其他任务差异保留；根为唯一Checkpoint，目标只同步本批段落、各自历史正文保留。收尾普通Push/回读后只释放本会话共享锁并停止，不再查询/重跑已成功CI，不自动扩批、审计或启用备份。

## 当前安全 Checkpoint（核对时间 2026-11-07T22:33:55+08:00）

用户报告上下文91%（用户提供，非工具测量），明确要求安全交接后结束。负责人Codex UNKNOWN、会话UNKNOWN。本批仅更新本文件与既有SESSION_HANDOFF，正常同步后释放自有锁并停止；不新开/唤醒代理、不跑测试/审计、不再查询或触发CI，不自动进入下一批。下文旧阶段/授权记录保留，当前停止点以本节为准。

三项P2已修复：事件日志故障的设置拒绝路径停止释放、失败PCAN保存原请求波特率、恢复跳过空工厂返回；源码/回归仅3文件。修复提交 `e67c26c103ddd6f8b22f079f2b1c8133d100c8dd` 已普通Push至 `codex/d2-windows-validation-20261107`，worktree为 `reports/Development/backup-runtime/d2-windows-20261107/worktree/`。独立Sol Reviewer对新Diff无阻断；macOS真实Qt/Fake定向18PASS（16功能行+2生命周期），Windows Run `42376883097` / Job `128416186518` 已SUCCESS，实际Qt PCAN83、D1 11 PASS，均0FAIL/0SKIP。依据本会话已取得的步骤与日志，不需再次查询；D1为既有CI自动包含。CI不是PENDING，硬件/真实SDK采集与Trace写盘验收仍未执行，D2整体仍PARTIAL。

本机原始证据：`reports/Test_Evidence/D2/Fixes_20261107T211120+0800/` 的 results.json、targeted-qt.txt/xml、commands.jsonl、inputs.json及windows-qt-excerpt.txt；完整已取得的解码Job日志在 `reports/Development/backup-runtime/d2-fixes-20261107T211120+0800/windows-job-decoded.log`。旧失败原件 `reports/Test_Evidence/D2/Review_20261107T190156+0800/repro-qt.txt` 保留。宏OFF实际构建、timer分支与release-UNKNOWN后设置拒绝组合未直接动态覆盖，不冒称实测。

PENDING仅为完整Windows制品解包/逐项证据归档及最终测试摘要同步；Artifact `13576367196`，GitHub元数据所报digest `5468f556f405e2bc6e8877503d882d09ee69a7ac95b7bbff54616f995eb8345b`（未本机重算），本次不继续下载/处理。新会话先读本节和最新交接，只有用户明确要求才处理这些原件；不重跑已通过测试、重复Review、CI轮询或触发新CI。

安全现场：本机未发现cmake/ctest/ninja/clang/测试可执行文件等构建测试进程；根main仍C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`、根暂存为空，已有用户差异及其他worktree保留。Reviewer=Sol/xhigh、Tester=Sol/high；规则/配置已在流程分支 `codex/bluev8-dev-lite-20261107` 的 `e621b1999a2c8cc21ee87bac19fe4a73a93ba943` 同步，未合main。最后代理列表两个旧Reviewer记录为pending_init，已分别发送interrupt，未唤醒；Tester已完成，Worker最后为completed但当前列表不返回，原因UNKNOWN，不推断自动清理。收尾后锁释放结果以本会话工具回执为准，后续不得抢占他人锁。

## 当前批次：Reviewer/Tester 模型设置（2026-11-07T18:46:10+08:00）

任务 `PROJECT_CODEX_AGENT_MODELS`，负责人 Codex UNKNOWN、会话 UNKNOWN；已取得共享操作锁。用户明确指定 reviewer=`gpt-6-astra`/`xhigh`（Extra High）、tester=`gpt-6.1-sol`/`high`（High）；仅修改两份项目 TOML 的模型参数与说明注释、必要本 Checkpoint/交接，职责指令和权限保持不变。沿用既有流程分支 `codex/bluev8-dev-lite-20261107` 与 worktree，基线及远程均 `0dac40f43931032d4630cbca43f64bb2d4d4d17d`；根 main/C4、根暂存与其他任务改动不动。

本批 TOML/字段、职责不变、原生配置解析与本批 Diff/空白检查均 PASS；原生 `codex debug prompt-input` 退出码 0，无模型请求。不启动专员、不重跑既有 16 项或 D0/D1，不新增验证脚本。按长期授权正常 Commit/单 ref Push，核对远程 SHA 后释放自有锁；最终 SHA 以目标分支 HEAD/本会话回执为准，完成即停止。

## 当前批次：团队配置与 Git 长期授权同步（2026-11-07T18:08:33+08:00）

任务 `PROJECT_CODEX_TEAM_SYNC`，负责人 Codex UNKNOWN、会话 UNKNOWN；已取得主工作区共享操作锁。用户最新明确批准修正规则并正常 Commit/Push 本次多代理配置，覆盖下面迁移批次的旧禁止提交要求；无须再次申请普通同步。目标为已核实的既有流程分支 `codex/bluev8-dev-lite-20261107`，独立 worktree `reports/Development/backup-runtime/dev-lite-20261107/worktree/`，起点及远程均 `4ab26d833d86c3d78e6dd9d438dfb7e4c1505546`。主工作区仍 main/C4，不切分支、不改暂存或 main 引用；保留所有其他任务差异与流程 worktree 原有两个未跟踪文件。

范围限两份项目代理 TOML、AGENTS 的长期授权/效率规则、`.gitignore` 两文件追踪例外及必要本 Checkpoint/交接。混合文件只将本次配置/规则新增段移植到目标分支，保留目标分支历史正文，不夹带 D2 源码、报告或其他差异。复用上一批 16 项配置 PASS、无全局副本时新进程实际发现两个角色的 PASS；职责/模型/权限与 TOML 字节不变。不重跑 D0/D1 或这 16 项检查，不启动多代理审计，不新增辅助验证脚本、不启用备份。

本批 Diff/空白格式、直接相对链接和复制身份检查 PASS；实际提交范围仅上述六个配置/文档路径，无密钥、SDK、新依赖或受限原件。必要检查通过，执行正常 Commit/单 ref Push，回读远程 SHA 后释放自有锁。准确最终 SHA 以目标分支 HEAD 和本会话 Push/远程回执为准；本批结束即停止，不自动扩展产品任务。下方是既有批次历史，其旧授权限制不延续到本批。

## 当前批次：Codex 多代理开发团队配置（2026-11-07T17:44:50+08:00）

任务 `PROJECT_CODEX_TEAM_CONFIG`，负责人 Codex UNKNOWN、会话 UNKNOWN；主工作区 `main` / C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`，暂存区为空，已有用户差异保留。本会话取得共享操作锁后实施；编辑范围仅 `.codex/agents/reviewer.toml`、`tester.toml`（逐字节复制全局原件）、`AGENTS.md` 协作章节、`.gitignore` 两文件追踪例外和必要本 Checkpoint/交接；原始核验输出与受影响文件写前副本仅放既有忽略 runtime。

用户本次明确禁止自动 Commit、Push、生产源码修改或启用备份；此停止点覆盖本批的长期 DEV-SYNC-AUTH。不重新运行 D0/D1、不重审源码、不改模型/权限。最新指令将先前“保留全局副本”改为验证后迁出全局加载路径，失败恢复原状。项目目标已存在后再次比较仍逐字节一致，未覆盖；TOML 三必需字段、两目标可追踪/其他 `.codex` 内容仍忽略及迁出前受保护哈希共 16 项断言 PASS，独立 reviewer 未发现本批缺陷。

2026-11-07T17:53:39+08:00 配置迁移验证完成并停止：本机 Codex CLI 0.166.0 的原生 `config/read` 显示项目 `.codex` 层启用（`disabledReason=null`）。两份全局原件随后迁到本批 runtime 的 `global-originals/`，原全局路径不存在、全局 agents 目录剩余 TOML 为 0；新进程 `debug prompt-input` 退出码 0，实际生成的 `spawn_agent.agent_type` 定义仍列出 reviewer/tester，证明项目文件独立可发现。项目文件与迁出原件字节一致，未触发失败回滚；两角色此前已完成本批静态 Review/配置测试。产品/D0/D1 测试均 NOT RUN，无额外源码审计。

原始命令/退出码、首次沙盒启动失败与提升执行权限后的成功、原生角色投影、`global-migration.json`、迁出原件、tester 结果及本批 `batch.diff` 在 `reports/Development/backup-runtime/codex-team-20261107T174450+0800/`（本机忽略材料，非已托管证据）。本批仅未暂存工作区变更，HEAD/main 与暂存未改；结束核对后只释放本会话锁，等待用户决定是否提交，不自动同步 GitHub。

下文 D2-B2 是既有产品批次状态与原证据，保持不变；其中收尾 Commit/Push 要求不构成本配置批次授权，D2 整体仍 PARTIAL、无产品阶段推进。

## 当前 D2 审查结果（2026-11-07）

用户要求 reviewer/tester 对当前 D2 工作。Reviewer 已依后续指令切为 GPT-6.1 Sol/xhigh，配置提交 `e621b1999a2c8cc21ee87bac19fe4a73a93ba943` 已正常 Push/远程核对；Tester 为 Sol/high。旧 Astra 因额度中断，新 Sol 审查与同一 Tester 接续均已结束，无后台专员继续运行。

输入为 D2 `088063d`，新增三项 P2 未修复：运行时设置拒绝路径忽略事件日志失败、失败连接保存丢失请求波特率、关闭原生后端时恢复 PCAN 空指针。第一项新单例实测 FAIL（功能1FAIL；Qt含生命周期2PASS/1FAIL/0SKIP，退出1），仅macOS真实Qt/Fake SDK；其他两项为源码确定、未动态复现。重要新结果见 `reports/Test_Evidence/D2/Review_20261107T190156+0800/review-summary.md`，原始失败保留本机。既有Windows76/11复用，不重跑D0/D1，生产源码/仓内测试/CI未改，D2仍PARTIAL。本批仅归档必要结果并正常同步D2分支，随后释放自有锁；不自动进入修复或新增代理。

## 最后更新时间和更新原因

2026-11-07T15:13:38+08:00；D2-B2已完成已授权Windows无硬件软件补验。基线7b4613b，64032fc首验PASS；b0981e7真实GUI目标链接FAIL原件保留；db0a076仅补既有依赖后run42349055085 SUCCESS。负责人Codex UNKNOWN，会话UNKNOWN；按共享锁写入，最终Commit/Push及SHA/blob核对后释放本会话锁。最终新结果与必要Checkpoint/SESSION_HANDOFF同批正常同步。

## 当前阶段、任务和批准范围

本批D2-B2软件范围完成并停止；D2整体仍PARTIAL，未进入D3/实物。SPSC/释放所有权按重大变更深度记录理由/替代/兼容影响，并仅测受影响链路。修改限独立D2 worktree必要manager/LFQueue/PCAN/连接GUI、D1/D2测试/CI/README及必要报告、根唯一Checkpoint/交接；无Writer/RawQueue/新架构。

DEV-SYNC-AUTH持续：已批准任务的代码、修复、测试/CI、结果与必要状态/交接可正常Commit、Push至对应独立分支；旧Push不能代替新结果同步。本批分支 `codex/d2-windows-validation-20261107`。唯一可编辑Checkpoint是主工作区根文件，worktree同名文件仅Git版本快照。禁止提交/合并main、Force Push/删分支/破坏性Git或启用备份。

## 已完成且经过验证的工作

- 开始读取根最新规则/状态/交接，根状态/交接与D2基线7b4613b字节一致，worktree干净且远程同SHA；取得自有锁，未apply补丁。用户“继续”维持本批目标。
- 实际Bug：GUI resetTimeBasis的flush重置生产者mWIdx，线程持有非0槽后会发布旧槽。确定性反例复现；改为消费者discardPending快照，仅推进mRIdx，不触碰生产者保留槽/索引、不重启Trace。真实PCAN生产者保留槽+GUI reset及后续环绕PASS；不声称整个时间域原子切换。
- 实际Bug：失败连接getBusSettings=false导致250k请求在GUI Reset后落回500k、状态表速度失真。PCAN requestedBitrate保留不可变请求，真实窗口的DLL/初始化/Trace失败及正常创建Reset全部PASS；对象非空仍不等于设备/Trace成功。
- 释放所有权风险：旧stop释放UNKNOWN后仍先create新对象再delete旧对象，其析构重试可能清掉新会话。原子release-UNKNOWN与GUI Reset阻止替换，显示FAILED/UNKNOWN和Reset blocked；真实窗口验证未创建第二会话且旧对象保留。确认Uninitialize成功才清标记；无新自动重试/复杂恢复。
- 接收契约缺口：锁定SDK总接收可预置OFF、RTR可关闭；补RECEIVE_STATUS/RTR ON设置并读回，Error/Status原检查保持，错误拒绝启动。关闭初值与各项设置/读回/错值用例PASS。SDK头/参数文档字节未变，无硬件漏帧结论、Echo/过滤/发送扩展。
- 既有修复/正确行为保留：Windows max宏、发送提前拒绝、QAtomicInt状态、初始化/Trace失败NOT_CONNECTED/UNKNOWN；不无理由重改。Fake前Trace间隙、4096停止边界/剩余尾队列、释放与events写失败仍准确UNKNOWN/FAILED。
- 新Qt txt/JUnit文件逐例输出和真实计数，缺失/跳过ReceiveEvent/DllLoader/queueSpsc即失败；CTest目标级JUnit另存。README更新执行/日志及Fake边界，去除旧另请批/未执行状态文案。

## 已执行测试及准确结果

| 输入/run | 实际结果 | 准确范围 |
|---|---|---|
| 64032fc / 42346420737 | 应用/Fake/D1构建、CTest PASS；实际Qt Fake71、D1 11 PASS，均0FAIL/0SKIP | 首版补验；SPSC1M/30秒无超时/顺序错/尾残留，184ms |
| b0981e7 / 42348094247 | 完整应用构建PASS；Fake GUI目标链接FAIL | 漏PicoFlexRay两静态发现符号；Qt及D1未执行，失败原件保留 |
| db0a076 / 42349055085 | SUCCESS；应用/Fake/D1配置编译链接与两个CTest目标PASS；实际Qt PCAN76、D1 11 PASS，均0FAIL/0SKIP | Windows2022 x64、MSVC19.44.35229.0、Qt6.8.3、CMake3.31.6、Release无sanitizer |
| 最新关键单例 | 真实窗口四状态创建/Reset、释放未知阻止替换、保留槽/manager reset、接收门、Trace前/尾队列/释放/events故障、ReceiveEvent、真实DLL六导出均PASS | Qt文件逐项验证；含生命周期、数据行和反例，不推算独立功能数 |
| 最新SPSC | count/produced/consumed均1,000,000；deadline30秒；timeout0、order_error0、tail0；248ms | 独立诊断先输出再断言，未更改规模/期限或循环重跑 |
| DLL签名观察 | Valid | 不是SDK分发批准；未调用原生Initialize/Read |
| 本机辅助检查 | PowerShell语法PASS；解析器合成PASS可接受，required SKIP/FAIL/空XML按预期拒绝 | 仅脚本/解析验证，不是Mac产品测试 |

真实ConnectionWindow/模型/工作线程运行，NewConnectionDialog/Help等依赖编译链接，未做全部对话框人工交互；仅SDK工厂边界注入Fake，隔离QSettings并关闭UDP发现监听。测试链接修复只加应用已有Pico/解析源码，HAVE_LIBUSB仍关闭，无新依赖或设备发现。无跳用例、延长期限、放宽阈值或无输入变化重跑。

## 尚未执行或尚未通过的测试

- 历史SPSC根因UNKNOWN：旧Qt证实30秒超时，但后续顺序/尾断言未执行；旧替身20.385秒合并断言无法拆分。编译时段重叠仅相关；独立SPSC未调用manager/reset，不能归因新Reset Bug。旧失败与重跑原件保留。
- Trace前间隙和停止尾到达不完整证明：Fake5000条只读4096，剩904，状态保持UNKNOWN；Fake成功不证明原生SDK写盘/分卷/磁盘故障传播。持续驱动释放失败不能声称已释放。
- 原生设备Initialize/Read、真实监听不ACK/拔出/负载/一小时、实车、全GUI及无关分析/其他导入运行回归仍NOT RUN；当前仅有目标窗口offscreen测试，不称全GUI验收。
- SDK分发清算/发行与监管批准未验收，软件/台架不替代硬件/排放。原生DLL装载六导出通过仅证明对应软件路径。

## 本次新增、修改和删除的文件

源码/测试/CI并集13路径（64032fc、b0981e7、db0a076）；另改测试README及必要既有D2报告/重要决定/测试与构建/研究/贡献入口、根Checkpoint/交接。B2输入、三个run结果、原始Qt txt/XML/summary、必要构建/命令/退出码/SDK与exe哈希归档reports/Test_Evidence/D2/B2。无SDK/Qt/应用二进制、个人/实验室材料、实采VIN/CAN或新传递补丁包。

## Git 分支、commit 和未提交改动

- D2基线7b4613b → 64032fc首验 → b0981e7 GUI/释放 → dd97047首轮结果/交接 → db0a076测试链接修复 → 1b67ae7失败证据/交接；均普通单ref Push并回读一致。最终经验证源码 `db0a0760ec6894f73a79c26721c901a1b218a545`，后继收尾只含README/文档/结果与原件，源码不变，使用[skip ci]；准确最终SHA以分支最新HEAD和最终Push回执为准。
- 根仍main/C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be`，未Commit/合并或改暂存，根生产源码未动。所有既有本地文档/报告/原件、缺失“试试看”和空main、其他worktree/旧备份保留；流程分支4ab26d8不动，自动备份未启用。
- 完整job环境日志/ZIP/CMakeCache/非必要工具日志与旧Mac原件仅本机保留；原始失败不删。仅逐项复核的必要托管Windows技术输出正常提交，不假定远程clone含全部历史集合。

## 已发现但尚未解决的问题

历史SPSC根因与硬件/Trace/完整性仍未证明，不把一次当前PASS洗掉历史失败。其余本批已授权软件修复及定向Windows补验完成，无未执行的本批必要CI。

## 下一步具体操作及前置条件

本批停止。最终新结果与根Checkpoint/SESSION_HANDOFF同批正常Commit/单ref Push，回读远程SHA、核对2份根文件与提交blob和测试源码一致后释放自有锁。后续依新明确任务及已有原件接续，不自动重跑已通过CI、Mac测试、旧研究/审计或进入D3；硬件验证另需设备及合法安全前提。

## 禁止重复或尚未授权的操作

不改/合main、不Force Push/删分支/破坏性Git、不启用备份/launchd、不重新apply、不重做D0/D1/旧许可/审计或无理由Mac产品测试。无Writer/RawQueue/新架构/D3、实车主动通信、Global B/Range或未授权功能；不输出凭据或受限原件。

## 详细报告和原始证据

- [D2报告B2最终节](reports/BlueV8_Phase2_D2.md)、[B2结果/实际Qt/SPSC与三次输入](reports/Test_Evidence/D2/B2/results.json)、[锁定输入/历史证据](reports/Test_Evidence/D2/B2/inputs.json)、[重要决定](reports/Development/DECISION_LOG.md)。
- [最新成功CI](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42349055085)、[保留的链接失败](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42348094247)、[首轮通过](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42346420737)。
- [真实Qt输出](reports/Test_Evidence/D2/B2/run-42349055085/)、[测试索引](reports/Test_Evidence/TEST_INDEX.md)、[构建来源](reports/Product_Versions/BUILD_PROVENANCE.md)、[交接](reports/Development/SESSION_HANDOFF.md)。

## 最近一次会话交接

2026-11-07T15:13:38+08:00，Codex UNKNOWN：D2-B2无硬件软件范围完成。db0a076的run42349055085 SUCCESS，真实Qt76/11 PASS、均0FAIL/SKIP，ReceiveEvent/DLL/真实GUI创建Reset和释放未知保护等逐项PASS；1M/30秒诊断timeout/order/tail0、248ms。b0981e7链接FAIL原件保留、只补测试依赖后验证；历史SPSC根因仍UNKNOWN，硬件/Trace/全GUI待验，D2整体PARTIAL。最终结果与必要Checkpoint/交接同批Commit/Push、SHA/blob核对后释放自有锁；main/根其他用户改动保留，不自动扩批或重测。
