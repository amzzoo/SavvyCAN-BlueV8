# 已知测试环境与缺口

| 环境ID | 已有原始证据 | 可支持范围与限制 |
|---|---|---|
| ENV-P1 | Phase1报告及归档失败txt/Python结果 | Python3.10语义模型；当时C++编译缺工具，Qt/Windows/PCAN未运行。原精确Python补丁版本/各运行时间UNKNOWN。 |
| ENV-D0 | D0结果JSON compiler/command、D0报告 | Apple CLT clang14、x86_64 macOS，C++17/O1/g/pthread，ASan+UBSan与单独TSan，std::atomic替身。不是Qt环境。 |
| ENV-D1 | [D1环境](../BlueV8_D1_Environment.json)、[编译命令](../BlueV8_D1_Test_Results.json) | Apple clang14.0.0(1400.0.29.202)，Darwin21.6 x86_64；ASan+UBSan/Debug/TSan；Qt/CMake未找到。 |
| ENV-GOV | 本轮完整性与建立记录 | Git2.37.1存在，项目非仓库；文档/哈希/链接检查，没有重跑测试/安装软件。 |
| ENV-WIN/PCAN/VEHICLE | 待填写 | Windows/Qt/MSVC、驱动/API/DLL/硬件固件、车辆环境均未实际测试。 |

正式run还需OS/补丁、CPU/RAM/磁盘/文件系统/剩余空间、工具版本/依赖哈希、编译配置、输入/负载/seed、设备/接线/监听、车辆/条件、命令及超时；未知不填猜测值。测试机名称/用户路径/序列等原始证据受限，提交/共享先审脱敏，不默认把现有环境JSON全上传。
