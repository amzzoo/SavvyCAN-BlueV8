# D0 独立 C++ 队列测试

本目录三个测试输入文件逐字节复制自之前未能编译的临时测试；`test.cpp`直接包含项目原 `utils/lfqueue.h`。`QObject`只提供用std::atomic实现的QAtomicInt替身，`QDebug`是输出替身。没有Qt库、QObject对象、真实QByteArray或PCAN调用。因此这不是实际Qt并发、Windows、PCAN API或硬件验证。

执行证据：`../BlueV8_D0_Queue_Test_Results.json`，含编译argv、stdout/stderr、退出码、原头文件SHA-256；CLT clang14，x86_64 macOS。

在项目根目录重现ASan/UBSan版：

```sh
clang++ -std=c++17 -O1 -g -pthread -fsanitize=address,undefined -Ireports/D0_tests reports/D0_tests/test.cpp -o /tmp/BlueV8_D0_queue_asan_ubsan
/tmp/BlueV8_D0_queue_asan_ubsan
```

TSan须另一次构建（不能与ASan混用）：

```sh
clang++ -std=c++17 -O1 -g -pthread -fsanitize=thread -Ireports/D0_tests reports/D0_tests/test.cpp -o /tmp/BlueV8_D0_queue_tsan
/tmp/BlueV8_D0_queue_tsan
```

4项assert均完成：容量3999/FIFO；满队列仍queue导致表观空；get与commit之间flush读取旧槽；两个std::thread进行百万次SPSC整数交换。其中两项缺陷复现的PASS只表示成功观察到既有错误，不表示生产队列正确或缺陷已修复。flush交错测试是确定顺序模拟，不是运行中的并发flush压力测试。两种sanitizer未报错不等于证明无全部数据竞争；每种构建仅运行一次，没有做24h压力。

本次不修改原测试输入或项目实现。测试中的绝对include路径对应当前用户项目位置；移动项目时需单独调整测试输入路径并记录新哈希，不能宣称与历史测试逐字节相同。
