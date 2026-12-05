# 构建来源与产物身份

## 当前已知

D1不是正式Windows构建。可复现的输入、逐字方法提取哈希、真实队列头、编译器和每个命令在[原始JSON](../BlueV8_D1_Test_Results.json)；测试夹具/Qt原子替身范围见[README](../../unit_tests/d1/README.md)。源代码/构建文件哈希在[D1完整性](../BlueV8_D1_Integrity.json)，本轮不改这些记录。

以下是本轮只读观察仍存活的测试可执行文件，观察时间：2026-11-06T12:05:27+08:00。不是当时运行前已记录的哈希、不证明中间从未改变；它们是macOS测试程序，不是Windows/PCAN软件发布包。原始位置来自JSON的compile argv末项，仍在临时目录，可能清理丢失；本轮只留身份观察，不复制二进制备份。

| 变体 | 当前文件SHA-256 | 范围 |
|---|---|---|
| asan_ubsan | `323bd0ca33248e373b9f85f4c779a7e9aae67c86cabfa7909f32915200d7deed` | 仅当前临时文件观察，未复制/重跑 |
| asan_ubsan_debug | `f0ac5f1158fa34b009f0424bff2a4e033330ecd495344360a28d04b52dd263b8` | 仅当前临时文件观察，未复制/重跑 |
| tsan | `ab519e8c77ddefdd241a33a2316b219f1ab50e6c7278faa85d0fdfc06f91ef2e` | 仅当前临时文件观察，未复制/重跑 |
| baseline_asan_ubsan | `492175cc54bf36385fddcbdf67211a0f76aa851de2e10693fa9d8a14764ee198` | 仅当前临时文件观察，未复制/重跑 |

## 正式构建记录模板（PLANNED）

产品版本；真实commit/tree/tag及dirty差异；源码/构建脚本/锁定依赖/SDK哈希与许可；OS/Qt/MSVC/CMake/工具链版本；生成命令/参数；Actions workflow commit、run/artifact ID与来源；产物/安装器/DLL清单及SHA-256/签名；测试/人工审查；硬件/固件/车型矩阵；实际发布与升级/回滚验证。

当前Actions Windows run/安装器/签名/驱动部署均UNKNOWN/NOT BUILT。GitHub地址为用户提供，未连接私有仓库。本轮无构建/发布/tag/push，正式版本与版权完成/发表日期不能从这些临时测试二进制推定。

## D2 第一批本地构建 Delta（2026-11-07T01:06:16.766848+08:00）

基于C4 `9b34a45e0fd084aab634ae4d4e76e0c1fa3f28be` 的隔离未提交补丁，无新tag/发布。macOS 12.7.6 x64、Apple clang14、CMake4.4.4、Qt6.8.3；完整应用编译/链接PASS，D1真实Qt及D2 Fake ASan/UBSan PASS。输入、命令、失败/重跑和临时产物SHA见[D2来源清单与结果](../Test_Evidence/D2/results.json)、[源码清单](../Test_Evidence/D2/source_manifest.json)及[阶段报告](../BlueV8_Phase2_D2.md)。临时工具/可执行文件位于/private/tmp，可能被OS清理；无Windows/DLL/实物构建验收或安装包。不改上文历史D1原件身份记录。

## D2 Windows准备worktree构建（2026-11-07T10:39:29.622027+08:00）

分支codex/d2-windows-validation-20261107仍以C4为HEAD，无新Commit/Push。真实worktree初始16文件等于交付哈希，新增CI测试6文件增量，合计20候选路径，未改生产采集逻辑。新Mac构建和测试产物/命令见[本轮证据](../Test_Evidence/D2/Windows_Preparation/local-build-artifacts.json)及[源码清单](../Test_Evidence/D2/Windows_Preparation/source_manifest.json)。与上轮临时构建分开记录，SPSC新失败/重跑保留。CI草案本地检查通过不等于Windows构建或正式版本，Windows/签名/设备仍NOT RUN。

## D2 Windows实际构建（2026-11-07T13:41:27+08:00）

输入9cc730f13c985df3281557c9d097998986dda6ff，[Actions run42342696162](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42342696162) SUCCESS；Windows2022 x64/MSVC19.44.35229.0/WindowsSDK10.0.26100.0/Qt6.8.3/CMake3.31.6，Release无sanitizer。完整应用和两个测试exe构建PASS，两个CTest目标PASS；[构建哈希](../Test_Evidence/D2/Windows_CI/run-42342696162/build-hashes.json)、[命令/退出码/SDK字节及签名观察](../Test_Evidence/D2/Windows_CI/results.json)。artifact13561699370，ZIP SHA256 c331d7833b5a423eb4af2b8a31d338dbc5c9d6644edb05b701b2a39e24176823；仅日志，SDK/Qt/应用二进制没有分发，无安装包/tag/Release。首次失败run及旧Mac原件保留；文档收尾未改已验证源码。

## D2-B2 Windows（2026-11-07T15:11:30+08:00）

基线7b4613b → 64032fc首验 → b0981e7释放/GUI增量（应用构建PASS、Fake链接FAIL）→ db0a0760ec6894f73a79c26721c901a1b218a545仅补测试链接，[run42349055085](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42349055085) SUCCESS。Windows2022 x64/MSVC19.44.35229.0/SDK10.0.26100.0/Qt6.8.3/CMake3.31.6 Release，无sanitizer。artifact13564689714，ZIP SHA256 a58acfd40e9801b9469285e109506f1cc8bd706c13f740e65b04154067b8095e；[exe哈希](../Test_Evidence/D2/B2/run-42349055085/build-hashes.json)及[三次原始输入/输出/退出码](../Test_Evidence/D2/B2/results.json)可复核。SDK字节与许可输入未变，额外链接源是应用既有Pico/解析实现且libusb关闭，无新依赖/二进制分发/tag/Release。
