# BlueV8 D1 regression tests

These tests concern connection ordering and LFQueue index safety only. They do not
exercise PCAN, Windows deployment, a CAN device or a vehicle. The execution record
in `reports/BlueV8_Phase2_D1.md` takes precedence over the presence of test code.

## Executed standalone C++ target

From the project root, using the existing Apple Command Line Tools:

```sh
python3 unit_tests/d1/run_standalone.py --baseline reports/D1_baseline_b085b6f6379f/source
```

The runner builds in a fresh temporary directory and writes one result file to
`reports/BlueV8_D1_Test_Results.json`. It compiles the **actual LFQueue header** and
verbatim-extracted production definitions for manager/model replacement, manager/
model movement, both ConnectionWindow movement slots and synchronous sendFrame.
Each extraction has a source line and SHA-256 recorded in the result file.
The extraction is deliberately limited to methods without braces in strings or
comments; it is not a general C++ parser. Recheck it if these methods change.

QAtomicInt is replaced by std::atomic with acquire/release operations. Qt
containers, meta-object calls, QObject-like objects and UI selection are test
doubles. **Neither complete production classes nor Qt implementations are built
by this target.** Its SPSC run is real C++ concurrency with substituted atomics;
it is not a Qt concurrency or event-loop test. The sendFrame worker branch is not
executed. The QT_DEBUG build tests the conditional state guards, using a no-op
QDebug substitute; it does not verify Qt logging behavior.

There are 14 distinct cases, each run in ASan/UBSan, ASan/UBSan with QT_DEBUG and
TSan builds (42 patched runs). The baseline additionally runs five cases that must
fail, including an ASan heap-use-after-free from the old two-connection movement
path. These five failures are defect reproductions, not successful application
tests. Sanitizer findings in the baseline are expected. An unexpected patched
stderr message, timeout, compilation error or test failure fails the runner.

The baseline argument is optional; without it the 42 patched runs still execute.
The named baseline must contain original, unmodified source. Do not overwrite the
baseline to make this negative control pass. This runner expects `/usr/bin/clang++`
and Python 3 and is intended for the current macOS environment.

## Real Qt target (not executed in the current environment)

This target compiles the complete production CANConnection, CANConManager,
CANConnectionModel and CANBus with actual Qt Core/Test/SerialBus and AUTOMOC.
It uses a no-hardware connection subclass. The nine cases include QObject weak
pointers and destruction signals/counts, actual QList/model reset signals,
nontrivial CommFrame/QByteArray queue contents, SPSC with actual QAtomicInt, and
the real BlockingQueuedConnection sendFrame worker path. It does not compile the
complete ConnectionWindow; UI slot bodies are covered only by the standalone
target. Full GUI testing remains required.

The existing production constructor checks the bool result of moveToThread; the
test target requests Qt 6.7 or newer. Do not lower the requirement to hide an
incompatible production API use. No Qt/CMake installation is performed here.
When dependencies are already available, run from the project root:

```sh
cmake -S unit_tests/d1 -B /tmp/BlueV8-D1-qt-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBLUEV8_ASAN_UBSAN=ON -DCMAKE_PREFIX_PATH=/path/to/Qt
cmake --build /tmp/BlueV8-D1-qt-asan --parallel
ctest --test-dir /tmp/BlueV8-D1-qt-asan --output-on-failure
```

Use a separate build directory with `-DBLUEV8_TSAN=ON` instead of
`-DBLUEV8_ASAN_UBSAN=ON` for TSan. On MSVC use a plain build; the supplied sanitizer
options require Clang/GCC and do not establish MSVC sanitizer compatibility.
Never enable ASan and TSan together. Save actual native test output in reports
when it can be run; do not mark these tests passed merely because this target
exists. Current environment status: `reports/BlueV8_D1_Environment.json`.

## Contracts and limits

LFQueue remains SPSC with an effective capacity of allocation size minus one.
Only commit after a successful get/write, and only dequeue after a successful
peek/read. Resize/flush/destruction require both users to have stopped and no
borrowed slot pointer to remain. These tests do not validate concurrent flush,
resize, destruction, multiple producers or multiple consumers. A full/empty
guard is not a reservation protocol: committing without a successful get while
the consumer frees space is still caller misuse.

Connection movement remains a GUI/manager-thread operation. Existing global bus
number changes from reordering, mutable manager list exposure, model-reset
reentrancy and worker shutdown risks are not redesigned in this batch. Invalid
replace indices and replacement with an already-owned pointer are also outside
the fix; destructive replace remains available for genuine replacement.
