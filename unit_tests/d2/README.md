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

The application loads all six required native entry points with QLibrary from an
absolute path: the official **x64** PCANBasic.dll that PEAK's Device Driver Setup
installs in Windows\System32, else a copy beside SavvyCAN.exe. Issue #4 7522363555
item 7: a file is loaded only if its Authenticode signature is valid (checked
offline) and names PEAK-System Technik GmbH (certificate: "PEAK - System Technik GmbH"), and only if the module Windows maps is
that very file; the session metadata records the loaded path, file version and
signer (UNKNOWN when not readable). There is no import-library link and no Qt
PeakCAN plugin dependency for this backend. Missing, unsigned or mismatched
DLL/exports fail closed.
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
resolution. This is not the hardware timestamp accuracy. Runtime Status/Error
raw text is not persistently journalled: Diagnostics samples only latest events,
last failure, counters and timestamps; `raw_health_text_not_saved` records omissions.

Integrity failures remain latched for the session. The UI and stop event always
say completeness UNKNOWN, or FAILED/UNKNOWN after a detected capture fault.
The pre-Trace initialization interval and arrivals/unread tail at stop are not
certified. Trace health is polled every 250 ms and checked on stop. Runtime
diagnostic write failure marks evidence incomplete and reports through the error
signal; it does not stop the Reader or official Trace. After confirmed Trace OFF
and device release, finalization checks expected volume names, non-empty files,
unexpected .trc files and each rename result. Missing/empty files after received
API frames, name mismatch, collision or rename failure keep Stop/Start gated for
an explicit retry. No received frames and no non-empty file is recorded as
no_data_not_saved, not a storage PASS. Non-empty files are not content-validated;
capture completeness remains UNKNOWN. Failed Uninitialize is reported UNKNOWN;
the destructor attempts final cleanup without resetting/restarting the bus.
GUI Reset preserves the requested bitrate after failed startup. If release is
UNKNOWN, Reset keeps the old owner and does not create a new capture that its
destructor could uninitialize. The row reports release UNKNOWN / Reset blocked.
A driver that keeps failing release can leave resources pending process exit.

If Trace files cannot be finalized after confirmed device release, normal Stop and
Reset remain gated. Application exit offers an explicit default-No acknowledgement;
Yes permits shutdown retirement only after device release and Diagnostics completion.
Original files and failure flags remain, and no new capture is authorized. Metadata
records `final_state.trace_files_abandoned_for_shutdown`; completeness remains UNKNOWN.
Release retries refresh stale final metadata on the existing Diagnostics QThread after
joining the prior run, with the session lock and QSaveFile. This metadata-only pass
retains health.jsonl and `first_end_evidence`, including the first Trace/ownership
failure, and preserves the original end time/reason. Lock/write failure is reported
as incomplete diagnostic evidence; it never becomes a Trace integrity PASS.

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
target and D1 Qt target via the existing CMake projects, using MSVC x64 with
`Ninja Multi-Config` and `--config Release`. Initialize the MSVC x64 developer
environment before invoking the script manually; VS-only `-A` is not used.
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
The D2 job caches the same Qt 6.8.3 architecture/modules via install-qt-action.
Python 3.14 is selected explicitly before Qt setup so its installer dependencies
can use prebuilt Windows wheels instead of compiling them on newer Python.
It uses pinned sccache-action v0.0.11 and prebuilt sccache v0.16.0, with the GitHub
Actions cache backend for reuse across runners on this branch. Only Ninja
compiler launchers are enabled; Release retains `/O2 /Ob2 /DNDEBUG /MD` and no
shared compile PDB (`/Zi`). Parallelism follows the runner's actual CPU count.
Cache install/start failures fall back to the normal compiler, server I/O errors
use sccache's compiler fallback, and cache backend errors can reduce hits. None
of these paths ignore a compiler or test failure. Cache statistics include
hits, misses, errors and non-cacheable reasons; they are not test evidence.

Application build, test-program build, D2 tests and D1 tests are separate steps
on the same runner (`-Stage`); omitting it runs all stages for manual validation.
Commands, exit codes and elapsed seconds are retained in `logs/exits.jsonl`.
The small `BlueV8-D2-summary-*` artifact contains Qt case summaries, command
timings, Ninja phase timings, runner/compiler metadata and cache statistics; read it for successful
validation without downloading the full validation-log artifact.
Successful console output contains compact counts, with every Qt case still in
`*-qt-summary.json` and the original Qt/CTest logs preserved in the artifact.
Failure output shows the command tail and Qt failure context. Native SDK/Qt DLLs
and plugins remain available locally to tests but are never uploaded.

For CI inspection, check run/job/step status first. Read the small Qt JSON/JUnit
only for exact counts. On failure, obtain the failed step's log through
`GET /repos/{owner}/{repo}/actions/jobs/{job_id}/steps/{step_number}/logs`, filter
errors and nearby context before returning it to the session, and expand to the
full job only if that evidence is insufficient. Successful full job logs are
not downloaded by default. Ordinary speed checks use one run with existing caches.
Cold/warm or concurrency/cache matrices are separate controlled experiments with
an explicit question and identical product/test sources. Report queue, job/step
execution and the agent's analysis/delivery time separately; report CI completion
promptly while any necessary delivery work continues. Prefer one relevant CI run
per logical change rather than triggering builds for evidence-only follow-up commits.
The initial cache validation used one cold/one fresh-runner warm run.
Ninja command intervals are retained in the full logs and summarized by phase in
`*-ninja-timing.json`; overlapping command durations must not be added as wall time.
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

## D2-DIAG-01 recovery/metrics increment (schema 2)

`PcanDiagnostics` owns `active.lock` through initialization, health writes and the
final metadata commit attempt. Both owner and recovery use QLockFile with
`setStaleLockTime(0)`: elapsed file age is not evidence of abandonment. Recovery
uses Qt's process/native-lock handling, never a force-delete or a home-grown PID
check. This protocol assumes cooperating instances on a regular local filesystem;
unknown or unacquirable locks are skipped. A failed final commit leaves the last
metadata unclosed and emits an error; the worker then releases its session lock
when it finishes, allowing a later session to recover it. There is no retry loop.

Initial metadata advertises `schema=2`, `recovery_protocol=1`, fixed
`lock_file=active.lock`, and `recovery_status=not_needed`. Recovery requires a valid
UUID suffix, matching directory/session ID, the exact supported protocol, explicit
unclosed/uninterrupted flags and regular metadata/lock paths. Only direct children
of the current captures root are inspected; symlinks and Windows Junctions are
excluded. Initialization/Ready is completed before scanning; the same worker
checks at most one directory per sampling cycle, with Stop checks. Candidate
metadata is validated before locking and again under the acquired lock. QSaveFile
patches original fields atomically, sets interrupted/incomplete/recovery status
and recovery UTC, and preserves closed_normally=false. Recovery is idempotent;
legacy, malformed, normally closed and already recovered records are unchanged.
A recovery timestamp never invents the session's actual end time.

Startup has Waiting/Ready/Failed states. Waiting after 2 seconds means timeout;
known metadata/health/lock creation failure reports immediately through the
existing CANConnection error signal, independently of the Reader event loop.
Neither stops CAN acquisition, and memory sampling continues. Runtime diagnostic
write failure retains its existing incomplete/short-write behavior.

Each health record carries the exact metadata session_id. End UTC/steady time is
captured at the actual release event before SDK/events/disk cleanup, with the
first reason preserved: normal_stop, startup_failure, capture_failure or
resource_release_unknown. Diagnostic initialization failure is separate from CAN
startup failure. closed_normally still describes diagnostic finalization only.
Trace final evidence records the existing pre-close Get, close Set and post-close
Get with attempted/completed flags, API return code, valid readback and steady
start/completion times. A successful post-close read yields confirmed_off or
still_on; missing/failed/invalid readback yields unknown. No API call was added.

Exclusive frame classification follows the existing Status-before-Error handling,
then RTR, then ordinary data; these use the existing received input population,
including later-rejected API output. Additional observations are last successful
Read, a bounded last-error code/time consistency check, maximum completed drain
wall time and maximum sampled approximate queue depth. A drain-fatal path publishes
its duration before notifying diagnostic shutdown. The queue value is not an
exact or control-flow high-water mark.

New diagnostics cases use a real QProcess helper holding the production lock;
the parent verifies active protection, kills the child, then exercises actual
worker recovery and a fresh inspector's repeated-recovery skip. Compatibility,
matching-identity directory symlinks and Windows Junctions are tested separately.
The custom test main dispatches only this helper mode; normal QtTest behavior and
Windows native-DLL/ReceiveEvent cases are retained. macOS does not execute the
Windows Junction branch. Fake tests do not validate native capture/Trace files,
network filesystems, power-loss durability or real-vehicle behavior.


### Reader P0 / asynchronous Stop (2026-11-11)

Runtime `event()` updates a bounded latest observation in `PcanHealth::State`;
only the pre-acquisition session line uses the Reader's `events.txt` file.
The existing Diagnostics thread samples latest events and last failure into
`health.jsonl` / final `session.json`. Intermediate events are not a journal.
Status/Error raw text is not saved; `raw_health_text_not_saved` counts that
omission and diagnostic evidence is marked incomplete. Display payloads,
classification and capture failure remain independent of diagnostic I/O.
Read OVERRUN/QOVERRUN counters count occurrences, not lost frames.

`requestCaptureStop()` returns acceptance only. Snapshot `stopRequest`,
`stopCompleted`, `stopInFlight`, release/diagnostic/naming flags and operation age
report progress. The legacy synchronous `stopCapture()` is not the GUI entry.
A blocked SDK call stays on its original Worker; no forced release/extra reader
or API concurrency is introduced. The existing 250ms GUI timer reports timeouts
without claiming completion. Failed cleanup permits an explicit serial retry.

Focused cases: `asyncStopSlowDiagnostics`, `asyncStopBlocksOwnershipActions`,
`fatalReleaseBeforeDiagnostics`, updated `journalWriteFailures`, and the P1
`captureAsyncStopBlockedSdk(Read/Uninitialize)` cases. A real Qt GUI heartbeat,
close refusal, ownership retention, duplicate/new-session rejection and ordered
completion are tested with Fake API blocking. Native TRC files / hardware P2
remain NOT EXECUTED and end-to-end completeness remains UNKNOWN.
