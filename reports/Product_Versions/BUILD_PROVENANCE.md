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
