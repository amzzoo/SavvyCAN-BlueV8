# D2 native PCAN-Basic minimal capture

Codex-assisted BlueV8 changes against C4. This target builds the complete production
CANConnection and PCANBasicConnection with real Qt. CAN functions are injected through
FakeApi. It also compiles the verbatim PCAN importer and its helpers from framefileio.cpp;
the application build compiles the entire file. No custom frame Writer is implemented.

Obtain the official PEAK SDK separately. Set PCAN_BASIC_INCLUDE_DIR to its Include
directory. No PEAK header, import library or DLL is redistributed in this patch.
The recorded development input is PCAN-Basic 5.1.0.1194; hashes are in the D2 evidence.

## macOS build and simulation

Use Qt >=6.7 with Core, Widgets, Test, SerialBus and SerialPort (the application also
needs PrintSupport, Help, Network, OpenGL and Qml). With a matching Qt installation:

```sh
cmake -S . -B build/app -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/path/to/Qt
cmake --build build/app --parallel 3
cmake -S unit_tests/d2 -B build/d2 -DCMAKE_PREFIX_PATH=/path/to/Qt -DPCAN_BASIC_INCLUDE_DIR=/path/to/SDK/Include -DBLUEV8_ASAN_UBSAN=ON
cmake --build build/d2 --parallel 2
ctest --test-dir build/d2 --output-on-failure -V
cmake -S unit_tests/d1 -B build/d1 -DCMAKE_PREFIX_PATH=/path/to/Qt -DBLUEV8_ASAN_UBSAN=ON
cmake --build build/d1 --parallel 2
ctest --test-dir build/d1 --output-on-failure -V
```

The macOS application excludes the native backend and disables its creation button.
The separate D2 test defines BLUEV8_PCAN_FAKE and uses a scalar-name shim to include
the **unmodified official header**. This validates C++ logic and actual Qt threading;
it does not validate Windows ABI, HANDLE, QWinEventNotifier or DLL loading.
The Windows receive-event test is explicitly skipped on macOS.

## Windows x64 — commands prepared, NOT RUN on this Mac

Use a Visual Studio x64 developer shell, Qt for MSVC x64 >=6.7, and the official SDK:

```powershell
cmake -S . -B build/app -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64 -DPCAN_BASIC_INCLUDE_DIR=C:/SDK/Include
cmake --build build/app --config Release --parallel 3
cmake -S unit_tests/d2 -B build/d2 -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64 -DPCAN_BASIC_INCLUDE_DIR=C:/SDK/Include
cmake --build build/d2 --config Release --parallel 2
# Put the matching Qt bin directory on PATH before running the test executable.
ctest --test-dir build/d2 -C Release --output-on-failure -V
```

The application loads all six required native entry points from the absolute
application-local PCANBasic.dll path using QLibrary. There is no import-library
link and no Qt PeakCAN plugin dependency for this backend. Supply the separately
licensed official **x64** DLL beside SavvyCAN.exe. Missing DLL/exports fail closed.
DLL load, exports, Windows compilation/event delivery and real Trace writes still
need actual Windows validation. No GitHub Actions job or Push was performed.

## Capture behavior and evidence limits

Only PCAN_USBBUS1, one Classic CAN bus, is accepted. Listen-only is set and read
back before Initialize and verified again afterward. Error and status frames are
enabled. The worker is the only CAN_Read consumer; Windows uses a receive event
with a watchdog, and bounded drain continuations keep stop/monitor requests
serviceable. Pausing the display or filling its SPSC queue does not stop reception.
Display drops are counted and shown in the existing connection status column.

Each capture has a unique directory under Qt AppLocalDataLocation/captures (or the
explicit constructor root in tests), an events.txt, and official segmented Trace
files, 100 MB/segment. Classic Initialize selects official TRC 1.1, 100 us file time
resolution. This is not the hardware timestamp accuracy. Events retain UTC,
monotonic elapsed time, numeric API status, and raw health-frame fields/timestamps.

Integrity failures remain latched for the session. The UI and stop event always
say completeness UNKNOWN, or FAILED/UNKNOWN after a detected capture fault.
The pre-Trace initialization interval and arrivals/unread tail at stop are not
certified. Trace health is polled every 250 ms and checked on stop. A failed journal
write stops capture; its error signal is the fallback because a broken journal
cannot reliably record its own failure. Failed Uninitialize is reported UNKNOWN;
the destructor attempts cleanup once more without resetting/restarting the bus.
A driver that keeps failing release can leave resources pending process exit.

TRC 1.1 import recognises the actual RTR marker (and legacy R), Warng and Error.
Health rows use CommFrame::ErrorFrame/UnknownError because CommFrame has no native
PCAN status kind. Their eight-byte opaque payload is the original four-byte big-endian ID/code
(FFFFFFFF denotes Warng), then the original four data bytes. They are not ordinary CAN IDs or
decoded signals. RTR retains DLC as the payload length with zero placeholder bytes.
Malformed 1.1 rows return false rather than manufacturing missing data.
No TRC 3.0 importer is added.

No vehicle, PCAN-USB, native driver or hour-long acquisition was tested.

## D2 Windows Actions proposal (2026-11-07; not dispatched)

The local `codex/d2-windows-validation-20261107` worktree applies the original
16-file D2 patch. CI preparation adds no capture features. It reuses the existing
`.github/workflows/fork-build.yml` manual entry point and selects `d2windows` only
for a manually dispatched `codex/d2-windows-*` branch. The original `fork-ci` push
filter stays in place; Linux/package jobs are skipped for these D2 branches.

After separate approval, prepare/review commits, push only that branch, and select
it in **Fork Build (Linux + Windows) → Run workflow**. An equivalent command is:

```sh
gh workflow run fork-build.yml --repo amzzoo/SavvyCAN-BlueV8 --ref codex/d2-windows-validation-20261107
```

This command has NOT been executed. No main merge is part of this proposal.
The Windows 2022 job installs Qt 6.8.3 `win64_msvc2022_64`, downloads the official
SDK and verifies `tools/ci/pcan-sdk-lock.json`, then invokes:

```powershell
python tools/ci/prepare_pcan_sdk.py --output build/pcan-sdk
./tools/ci/run_d2_windows.ps1 -QtRoot $env:QT_ROOT_DIR
```

The ZIP, official header, x64 DLL and ReadMe are pinned to the prior 5.1.0.1194
input. A changed download is rejected; no fallback version is selected. The DLL
must identify as PE AMD64. The official import library is not linked: the adapter
uses SDK `decltype` signatures and QLibrary resolution. No ABI shim is defined
on Windows. The job builds the complete app with `BLUEV8_NATIVE_PCAN=ON`, the Fake
target and D1 Qt target via the existing CMake projects, using VS 2022 `-A x64`.
Optional libusb is disabled for this D2 validation job.

Only after all builds finish does CTest run, once per target. The actual DLL is
copied next to app/test executables; `BLUEV8_PCAN_DLL_SMOKE=1` requires the actual
NativeApi/QLibrary constructor and six exports to be available. This test never
calls start/Initialize/Read on that native adapter. Other capture cases inject
the Fake API. The Windows HANDLE/QWinEventNotifier test also runs there.
On macOS these two Windows-specific cases are explicitly skipped.

The job observes Authenticode status without calling it redistribution approval.
It uploads only command/output logs, JUnit, input/binary hashes and build metadata;
SDK/Qt files and application binaries are not uploaded or packaged. Windows MSVC
build/test, DLL loading and signatures remain NOT RUN until an actual Actions run
is obtained. Local actionlint/PowerShell parsing are only configuration checks.
No PCAN driver is installed; hardware Trace output and device behavior stay untested.
