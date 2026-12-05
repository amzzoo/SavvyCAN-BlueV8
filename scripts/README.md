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
- **未实测：** 本机没有 Qt、CMake、CTest，编译和 CTest 经 quiet 跑的情况还没有测过。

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
