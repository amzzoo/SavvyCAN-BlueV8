# 软件、固件与硬件关联

| 关联ID | 产品/PC软件 | 固件 | 硬件/驱动/API | 适用车辆/验证 |
|---|---|---|---|---|
| MAT-PC-D1 | BV-PC / D1-batch1-unreleased | 无BlueV8设备固件版本 | 本地Mac仅跑独立C++；无真实PCAN运行配置 | 无车辆；软件模拟范围，不代表Windows/PCAN。 |
| MAT-PC-PLAN（计划） | Windows x64原生PCAN采集 | 外部PCAN设备固件版本UNKNOWN | PEAK PCAN-USB候选IPEH-002022；设备是否持有/实际型号/序列/驱动/API/DLL均待核 | 无实物/车型兼容结论。 |
| MAT-OBD-TEMPLATE（待填写） | BV-OBD配置工具/软件UNKNOWN | MCU/bootloader/应用固件、源码/二进制/配置哈希UNKNOWN | PCB版、BOM/器件/组装批次、供电/收发器UNKNOWN | GM V8具体车型/校准UNKNOWN；NOT RUN。 |

正式测试需锁定每列并链接原始run。硬件固件配置变更逐项评估已有测试/合规覆盖；不同PC端或相同显示版本而内容哈希不同都不能合并成同一实物结论。个人序列/VIN等受限保存。
