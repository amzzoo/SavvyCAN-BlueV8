# D2 native PCAN-Basic minimal capture

Codex-assisted BlueV8 changes against C4. This target builds the complete production
CANConnection and PCANBasicConnection with real Qt. CAN functions are injected through
FakeApi. It also compiles the verbatim PCAN importer and its helpers from framefileio.cpp;
the application build compiles the entire file. No custom frame Writer is implemented.

Obtain the official PEAK SDK separately. Set PCAN_BASIC_INCLUDE_DIR to its Include
directory. No PEAK header, import library or DLL is committed or published as a CI artifact.
The recorded development input is PCAN-Basic 5.1.0.1194; hashes are in the D2 evidence.

## macOS build and simulation

Use Qt >=6.7 with Core, Widgets, Test, SerialBus, SerialPort, Network, PrintSupport
and Qml for this target (the application also needs Help and OpenGL). With a matching Qt installation:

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

## Windows x64 build and execution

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
Actual execution results are recorded in the root PROJECT_STATUS.md and D2/B2
evidence, rather than inferred from these commands. Hardware Trace writes and
device behavior require separate device validation.

## Capture behavior and evidence limits

Only PCAN_USBBUS1, one Classic CAN bus, is accepted. Listen-only is set and read
back before Initialize and verified again afterward. RECEIVE_STATUS, RTR, Error
and Status reception are explicitly enabled and read back; a failed setting or
readback refuses capture. The worker is the only CAN_Read consumer; Windows uses a receive event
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
the destructor attempts final cleanup without resetting/restarting the bus.
GUI Reset preserves the requested bitrate after failed startup. If release is
UNKNOWN, Reset keeps the old owner and does not create a new capture that its
destructor could uninitialize. The row reports release UNKNOWN / Reset blocked.
A driver that keeps failing release can leave resources pending process exit.

TRC 1.1 import recognises the actual RTR marker (and legacy R), Warng and Error.
Health rows use CommFrame::ErrorFrame/UnknownError because CommFrame has no native
PCAN status kind. Their eight-byte opaque payload is the original four-byte big-endian ID/code
(FFFFFFFF denotes Warng), then the original four data bytes. They are not ordinary CAN IDs or
decoded signals. RTR retains DLC as the payload length with zero placeholder bytes.
Malformed 1.1 rows return false rather than manufacturing missing data.
No TRC 3.0 importer is added.

Device/Trace/hour-long acceptance is separate from the no-hardware tests. Refer
to the current checkpoint and raw results for PASS/FAIL/SKIP and remaining limits.

## D2 Windows Actions

The existing `.github/workflows/fork-build.yml` runs `d2windows` for code pushes to
`codex/d2-windows-validation-20261107`, or explicit manual dispatch on a
`codex/d2-windows-*` branch. The original `fork-ci` trigger remains supported;
Linux/package jobs are skipped for D2 validation. Authorized tasks use ordinary
single-ref Commit/Push; no main merge is required. Documentation-only closeout
commits use `[skip ci]` only when source matches the tested commit.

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
SDK/Qt files and application binaries are not uploaded or packaged. Actual Windows
results, input commits and preserved failures are linked from the root checkpoint.
Local actionlint/PowerShell parsing are only configuration checks.
No PCAN driver is installed; hardware Trace output and device behavior stay untested.

## B2 focused reliability and actual QtTest output

Both test targets write `qt-test.txt` and QtTest `qt-test.xml` (JUnit format) in
their CTest working directory. The Windows script copies these as `fake-qt.*`
and `d1-qt.*`, prints the actual case output, and runs `tools/ci/qt_test_results.py`.
Its counts come from individual QtTest JUnit records, including lifecycle and
data rows. The separate `*-junit.xml` files generated by CTest count executables.
Missing/skipped `windowsReceiveEvent`, `windowsNativeDllLoader`, or `queueSpsc`
cannot satisfy their required-PASS validation. Failure output is retained.

The million-record SPSC test keeps the 30-second deadline and logs independent
timeout side/progress, first ordering mismatch, remaining tail, waits and elapsed
time before asserting. The isolated test does not call manager reset; a passing
run does not resolve a historical timeout without evidence.

The Fake target includes a deterministic old-flush reservation counterexample,
a real PCAN producer-thread reservation during GUI manager time reset, disabled
receive/RTR starting values, startup/Trace/journal/release failures, pre-Trace
arrivals and the bounded stop tail. It also compiles the production connection
window/dialog/model. Only the PCAN SDK factory boundary is injected; settings are
isolated and discovery sockets are closed. The dialog's existing PicoFlexRay
source dependencies are linked with libusb disabled, as in the CI application
build. No unrelated backend is connected. GUI create/Reset tests assert requested
bitrate and failed/UNKNOWN status; uncertain release must retain the old owner.

Input/commands, actual results and historical evidence limits are in
[the B2 results](../../reports/Test_Evidence/D2/B2/results.json) and
[the D2 report](../../reports/BlueV8_Phase2_D2.md). The current authorization and
stop point remain in [the root checkpoint](../../PROJECT_STATUS.md).

## Callback and owner lifetime regression

The focused cases are `guiRemoveQueuedContinuation`, `receiveEventFatalRead`,
`monitorCallbackRelease`, and `guiReleaseRetry`. Supplemental cases verify
Stop/Start generation isolation, a retired Reset factory-null owner, and window
shutdown retaining UNKNOWN ownership. `windowsReceiveEvent` also checks restart.
The actual ReceiveEvent/HANDLE cases require Windows and are NOT RUN on macOS.

Normal Stop preserves the worker for Start. Before deleting/replacing a PCAN
object, its owner must successfully call `prepareForDestruction()`. This stops
and releases in the worker, retires the object, hands affinity back and joins the
worker. UNKNOWN returns false and retains the original object; the next explicit
Remove/Reset retries resource release in its worker. No automatic retry is added.
The destructor retains a compatibility fallback, not support for arbitrary
unprepared cross-thread raw deletion. See this batch's decision and evidence.

## D2-DIAG-01 runtime diagnostics

Each PCAN Start creates an independent session. Before acquisition, a separate
low-priority worker attempts to create `session.json` and `health.jsonl`. Setup
wait is bounded to 2 seconds; timeout or diagnostic I/O failure permits CAN
acquisition and latches diagnostic evidence incomplete. Existing `events.txt`
and SDK Trace failure/stop behavior is unchanged. Health contains counters and
state only, never CAN IDs or payloads. No additional PCAN API call is introduced.

The worker retains 3600 actual samples and writes a baseline sample followed by
one nominal sample per second to the same health file for the whole session.
`interval_ms` is the actual steady-clock sampling interval; `missed_periods` is
`max(0, floor(interval_ms/1000)-1)`, with a cumulative total. Samples are never
backfilled. On shutdown, metadata also counts due but unsampled periods from the
last sample to the first Stop request (`tail_missed_periods`), excluding disk
cleanup after Stop. Gaps latch evidence incomplete. `previous_write_ms` and
`max_write_ms` include health write/flush latency. The file grows with the session;
there is no rotation/deletion. A short/error write stops further appending behind
a potentially damaged line, while in-memory sampling continues. Initial metadata
has `closed_normally=false`; successful diagnostic shutdown commits final counts,
error flags and `closed_normally=true`. That flag does not assert CAN/Trace
completeness. QFile flush does not guarantee survival of power loss or OS failure.

Read metrics have a bounded, single-pass consistency observation. The odd/even
sequence and `read_fields_stable` apply to start/completion/counters/last Read error
and maximum Read duration. An unstable observation is not an atomic snapshot and
must not be used to infer exact counter equalities. A blocked Read cannot prevent
diagnostic sampling. Received counts include API outputs passed to `accept`,
including health/RTR and outputs subsequently rejected as invalid; display drops
include intentional suspension as in the existing display counter. Queue depth
is approximate, excludes the producer's unpublished slot and has capacity N-1;
it never controls the queue. Storage is fixed while the observer runs. All ages
use the shared process steady clock, separate from PCAN's timestamp epoch. GUI
heartbeat is written only after the existing MainWindow tick completes; -1 means
unobserved. Trace fields are the Reader's existing API observations and their age;
they do not verify file growth, durability or loss-free capture.

Stop requests diagnostic shutdown after existing capture/events cleanup without
waiting for diagnostic disk I/O. Start waits up to 2 seconds for the prior worker;
a pending old worker blocks the new Start. Remove/Reset/destruction preparation
also waits up to 2 seconds, returning false while preserving the owner and queue.
After a timed-out destruction preparation, the retired owner can only be removed
or reset after explicit retry succeeds. No terminate is used. A permanent blocked
filesystem can therefore prevent clean disposal; legacy unprepared raw deletion
waits to preserve memory safety. Existing Reader/PCAN calls can themselves block:
this feature observes them, and does not cancel or redesign those calls.

`diagnostics*` cases cover blocked Read, empty/error counters, GUI heartbeat aging,
queue/drop pressure, metadata/open/short-write failures, setup timeout, a slow
sink that does not block the Reader, missed sampling, bounded join failure and
retry, Stop/Start isolation, and deterministic 3605-sample ring coverage. GUI
heartbeat aging is simulated through the production heartbeat function; it is
not an interactive MainWindow freeze or real-device acceptance test. The existing
GUI Remove/Reset/shutdown and Windows ReceiveEvent cases verify affected owners.
