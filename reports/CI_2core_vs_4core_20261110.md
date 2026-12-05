# BlueV8：2核与4核无缓存构建对比

日期：2026-11-10。两轮构建均成功；本报告比较构建性能，不是功能回归或实车/Trace写盘验收。由Codex根据GitHub Actions原始摘要整理。

## 结论

同一提交、同一工具链和镜像，编译缓存及Qt安装缓存均关闭。这次4核runner的应用构建耗时比2核减少64.3%，P1程序构建减少63.0%；整轮从18分54秒降至7分47秒。这是单次配对观察，不能把全部差异归因于核数。

## 同条件对照

| 项目 | Private：2核 | Public：4核 |
| --- | ---: | ---: |
| 应用构建 | 476.19秒 | 170.02秒 |
| D2/Fake测试程序构建 | 53.15秒 | 19.38秒 |
| D1测试程序构建 | 15.81秒 | 5.76秒 |
| P1测试程序构建 | 482.50秒 | 178.64秒 |
| Qt准备 | 49秒 | 42秒 |
| 整轮Job | 18分54秒 | 7分47秒 |

构建时间为各构建命令墙钟时间，包含相关自动生成和链接；不是各编译器进程CPU时间之和。Qt准备包含下载、依赖安装与解压，不能据此判断纯解压速度。

## 输入与验证边界

- 同一CI提交：`56f8b46af18a8d93be7690c018c91c2c47366b81`；业务与测试源码来自`0e018177edf045e8c417db5b200d923dc275f957`，未修改。
- 同一Windows镜像：`20261101.353.1`；MSVC工具版本`14.44.35207`，Ninja Multi-Config / Release，Qt固定6.8.3。
- 两轮`host.json`分别确认4核、2核；编译器launcher为空，`sccache_ready=false`；Qt安装缓存关闭。没有删除已有远程缓存。
- 两轮只构建相同的应用与测试程序，功能用例均未执行。旧源码存在已知I/O测试夹具异常，未重复运行或伪报通过。
- 实际内存与物理CPU型号未采样；宿主机、内存和I/O资源也可能影响结果。本次不是严格隔离CPU核数的实验。

## 运行与证据

同一GitHub Run：`42821355613`。4核为Attempt 1 / Job `129847395804`；2核为Attempt 2 / Job `129855269058`。

- [4核运行](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42821355613/attempts/1)
- [2核运行](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42821355613/attempts/2)
- [两轮同条件对照及原始摘要](https://github.com/amzzoo/SavvyCAN-BlueV8/tree/05bc9ece6f5ebcdb94ee39739fbb0066872912ab/reports/Test_Evidence/D2/CIOptimization_20261110/cold-replay-private-2core)
- [4核与最早零命中任务的参考对照](https://github.com/amzzoo/SavvyCAN-BlueV8/tree/05bc9ece6f5ebcdb94ee39739fbb0066872912ab/reports/Test_Evidence/D2/CIOptimization_20261110/cold-replay-4core)

只下载并校验必要的小摘要。4核summary ZIP SHA256：`bfe934b52cf2cc4f1b1b4e1014924dbcba0dfff072de58bf30c2a5fc46191b65`；2核summary ZIP SHA256：`d190199df7645d7b9bb6755bc7c40ad9946e2b51d4719506632eaea9f326e14e`。完整成功制品仍保留在GitHub。

## 更早运行的区别

- Run `42779450232`：2核，编译缓存0命中/247未命中，但仍启用缓存写入；应用503.43秒、P1程序534.63秒。其后功能测试因旧夹具异常退出，不宜与上表整轮时长直接比较。
- Run `42817094855`：截图中13分12秒那轮，编译缓存138命中/109未命中；它是混合缓存运行，不纳入上述无缓存配对。

当前功能分支未改动，仓库保持用户设置的Private；本次比较到此结束。
