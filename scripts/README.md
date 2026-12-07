# Scripts

To run this scripts, first you must authorize your terminal to run:

```bash
chmod +x script/*.sh
```

Then you can run by using this command:

```bash
./scripts/the/script/you/want/to/run
```

## Claude Code 会话工具（BlueV8 #5）

### `quiet.mjs`：长输出命令只印摘要

- **来源：** 原样复制自 Temple 的 `scripts/quiet.mjs`（Temple main `007a73a`）。测试 `quiet.test.mjs` 来自 Temple 的 `test/quiet.test.js`，只改了脚本路径。需要 Node.js。
- **用法：** `node scripts/quiet.mjs [--name 名字] [--lines 40] [--tail 0] -- <命令> [参数…]`，例如：
  `node scripts/quiet.mjs --name ctest -- ctest --test-dir build --output-on-failure`
- **输出：**
  - 成功：只印一行摘要和完整记录的路径；
  - 失败：印 `FAIL`、原结束码和最后 40 行。跑 `node --test` 时改印失败的测试。
- **结束码：** 原样传回。
- **完整记录：** 存在 `QUIET_DIR`；没设就存 `$CLAUDE_JOB_DIR/tmp/quiet`，再没有就存系统暂存目录的 `quiet/`。只留在本机，不提交、不上传。
- **遮挡：** 印出来的片段会遮掉看起来像密钥的字串；完整记录原样保留。
- **本机实测（2026-12-05，Windows 11，Node v26）：**

  | 命令 | 结束码（直接跑 / 经 quiet） | 完整记录 | 印出 |
  |---|---|---|---|
  | `node --test scripts/quiet.test.mjs` | 0 / 0 | 13 行 | 1 行，149 字节（`tests 5 pass 5 fail 0`） |
  | `git log --stat -n 300 origin/main` | 0 / 0 | 4,557 行，190 KB | 1 行，146 字节 |
  | `python -m unittest -v tools/test_bluev8_backup.py` | 1 / 1 | 283 行，21 KB | 41 行，2.9 KB，以 `FAILED (errors=14)` 结尾 |
  | 以 42 结束的命令 | 42 / 42 | | |

  第三项失败的原因是这些测试写死了 `/usr/bin/git`，还要建立符号链接，Windows 上跑不了，与 quiet 无关。
- **CI 不改用 quiet：** Windows CI 已有 `tools/ci/run_d2_windows.ps1` 的 `Invoke-Logged` 和 QtTest `--quiet`。
- **Linux 实测（2026-12-06，Ubuntu 24.04 x64，Node v26.13.1，Qt 6.8.3 / GCC / Ninja，Fake PCAN）：** 补上了 Windows 那次没测的编译和 CTest。

  | 命令 | 经 quiet 的结束码 | 完整记录 | 印出 |
  |---|---|---|---|
  | D2 `cmake --build` | 0 | 20 行，1.9 KB | 1 行 |
  | D2 `ctest` | 0 | 8 行 | 1 行 |
  | D2 QtTest `bluev8_d2_fake -o -,txt` | 0 | 910 行，74 KB | 1 行，136 字节（194 PASS / 0 FAIL / 5 SKIP） |
  | 故意编译失败的 CMake 小项目（未定义符号） | 1 | 8 行 | `FAIL（结束码 1）` 加编译器报错和 `ninja: build stopped` |
  | 以 42 结束的命令 | 42 | | |

### Mod 调度（本机后台 Claude Code 会话）

- **用的是 Temple 的 Mod：** 用户级插件 `wake-sched@jingshan-sched`，说明见 Temple 的 `scripts/sched/README.md`。本仓库不重做。
- **登记和退回：**
  - 登记：`node <temple>/scripts/sched/install.mjs --add <job> <待办档> <交接档>`；
  - 清空上下文后的开机提示：`--boot <job> "<开机提示>"`；
  - 退回：`--remove <job>`。
  - 待办档和交接档放在仓库外（`~/.claude/<名字>/`），不改 Claude Code 的 `state.json`。
- **每个 job 只留一个叫醒来源：** GitHub 监看改用背景 shell，把变化行写进待办档，由 Mod 决定什么时候叫醒会话；不要再用 Monitor 工具。
  - 2026-12-05 本机实测：Monitor 到期或用 TaskStop 停掉以后，它的 bash 进程还在，查到 9 个这样的孤儿轮询。
- **自动清空：** 照 Temple 现行规则，上下文到 15 万 token、会话真的闲着才清。每一轮结束前把进度写进交接档或 issue。
- **固定 job：** 要由维护者在 agent view 里选中 job 按 Ctrl+T 固定，否则闲置 60 分钟会被收回，Mod 也跟着停。
- **Linux 实测（2026-12-06～07，Ubuntu 24.04 x64，Claude Code 2.1.337，Node v26.13.1）：** Temple 只在 Windows 验过，这台机器是第一次。
  - **来源：** Temple main `da096c4`，插件 wake-sched 0.1.2，`mod=547-bgwait`。复制到 `~/.claude/sched/market` 当本地 marketplace `jingshan-sched`，用 `claude plugin install wake-sched@jingshan-sched --scope user` 装。装前先备份了 `~/.claude/plugins/known_marketplaces.json`。
  - **Temple 测试：** `node --test test/sched.test.js` 36 通过、0 失败。这份测试也会读 `scripts/wake/`，要一起取下来。
  - **`claude plugin validate`：** 通过，有提醒：没写 author；`register.ts` 引入 `scheduler.mjs` 时报 TS7016（缺型别声明）；有 2 项只影响上架插件目录。都不影响本机安装和载入。
  - **Windows 专用的部分没用：** 没装 `collector.ps1`。
  - **首次载入：** 正在跑的会话不会自己载入刚装的 Mod，要 stop 再 resume。Temple 的 `reload.mjs` 要求 mod.log 已经存在，第一次用不了，所以另写了 `~/.claude/sched/tools/first-load.mjs`（放在仓库外）。它照 Temple「会话自己迁自己」的步骤，从分离进程执行：
    - 暂停叫醒；
    - 等 job 的 `state.json` 显示闲着满 20 秒（只读，不改这个档）；
    - `claude stop <job>`，等 job 从 `claude agents --json` 列表消失；
    - `claude --resume <sessionId> --bg <开机提示>`；
    - 等 mod.log 出现 `] registered: `。

    本机全程 44 秒（07:52:53 → 07:53:37Z）：
    - stop 和 resume 都回 0；
    - resume 后 2 秒，mod.log 记到 `registered: mod=547-bgwait job=45fcd466`；
    - job ID 和名字不变，是 `busy`/`working` 的背景会话；
    - session ID 变了（`45fcd466-…` → `33b35553-…`）。
  - **resume 就会清空上下文：**
    - 新 session 的记录从 `/clear` 开始，原来的对话一点都没带过来；
    - 量测（transcript 里每轮的输入 token：input + cache read + cache creation）：清空前最后一轮 128,571，清空后第一轮 33,927（系统提示、工具和记忆的底）；
    - 会话靠交接档和待办档接上了，所以 stop 以前一定要把进度写进这两个档。
  - **未验：**
    - Mod 自己在 15 万 token 时清空（这次是 resume 清的，没到 15 万）；
    - Mod 看到待办档有新事时叫醒闲着的会话；
    - 额度不够时延后；
    - 没固定的 job 闲置 60 分钟被收回。
  - **退回：**
    - `node ~/.claude/sched/tools/install.mjs --remove <job>`；
    - `claude plugin uninstall wake-sched@jingshan-sched --scope user`；
    - `claude plugin marketplace remove jingshan-sched`；
    - 再 stop、resume 一次。
