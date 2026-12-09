# P1 targeted regressions

These tests compile the production application sources with real Qt. They cover
the six P1 fixes: ISO-TP short input, DBC STRING bounds, CANserver UDP batches,
MQTT short input, playback sequence lifetime, and sender record ownership.

Use the existing Qt (6.7 or newer) and CMake installation:

```sh
cmake -S . -B <p1-build> -DCMAKE_PREFIX_PATH=<existing-qt> \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DUSE_LIBUSB=OFF \
  -DBLUEV8_NATIVE_PCAN=OFF -DBLUEV8_P1_TESTS=ON \
  -DBLUEV8_P1_SANITIZERS=ON
cmake --build <p1-build> --target bluev8_p1_protocol bluev8_p1_network bluev8_p1_ui bluev8_p1_logging --parallel 2
QT_QPA_PLATFORM=offscreen ctest --test-dir <p1-build> -R '^bluev8_p1_' --output-on-failure
```

ASan/UBSan requires Clang or GCC. Disable `BLUEV8_P1_SANITIZERS` for an MSVC build.
No backend is started against hardware or an MQTT broker; UDP uses loopback and
ephemeral ports. Network tests retire the idle backend worker before invoking
the real receive slots, so they test parsing and batch preservation, not backend
startup or hardware thread lifecycle. UI tests use software-only sending.

The opt-in static core takes its source/dependency lists from the application;
it does not duplicate production methods or replace Qt with substitutes. The
normal application target and its default build options remain available.

## Ownership and compatibility

Playback sequences now live at stable shared addresses. The worker holds shared
ownership, and GUI edits synchronously pause/stop before rebinding or releasing
a sequence. Keeping pointers into the movable QList was unsafe; reserving extra
capacity would only delay invalidation. Final shutdown joins before GUI-owned
state is destroyed. Repeated show reuses the existing timer.

Sender records cross the GUI/worker boundary as value snapshots. Field updates
run in the worker, preserving timer-owned counts and unrelated runtime state;
writing back an entire stale snapshot could rewind counts. This replaces the
internal writable-pointer API and updates all application callers. Both changes
retain the existing scheduling and sending routes. Codex participated in these
fixes and regression tests; existing upstream attribution is preserved.

## Validation

Baseline: `abed8a3`; branch: `codex/p1-fixes-20261109`.
Real Qt 6.8.3 / macOS x86_64 / AppleClang 14 / ASan+UBSan:
protocol 28 PASS, network 5 PASS, UI 8 PASS, all 0 FAIL/0 SKIP in their final
respective runs. These total 41 Qt rows including lifecycle/data rows, with
35 functional/data rows. Protocol/network are from V1 and UI from the focused
V2 rerun; this is not a claim that the original combined run passed.

The extra active-playback fixture first failed because the default "All" bus
selection has zero hardware buses. It now explicitly uses "From File" to reach
the software bus, retaining its assertions. Configuration and compile failures
and the first test failure are preserved with the final results at
[results.json](../../reports/Test_Evidence/P1/20261109/results.json).
Independent source review found no new production blocker. Windows, hardware
and TSan were not run; this is not full GUI or backend startup acceptance.

## Subsequent priority fixes: floating values and ISO-TP streams

Text and graph consumers now share floating-point extraction, using the DBC
signal's Intel/Motorola order, actual byte bounds and memcpy bit conversion.
Both single and double precision retain factor/bias processing. Invalid ranges
return false without replacing the caller's output.

ISO-TP reassembly keys include the original CAN ID, bus, standard/extended
format, Rx/Tx direction and optional address byte. CF sequence starts at 1 and
wraps from 15 to 0. Duplicate/skipped sequence discards only that stream,
requiring a fresh FF; corrupt prefixes are not emitted as complete messages.
Ordinary partial emission on replacement and the legacy output ID encoding
remain unchanged. Addressing-mode changes discard pending reassembly state.

The protocol target adds known floating bit patterns, range failures, CF errors,
wraparound and concurrent stream identities. Results for this later batch are
kept separately at [priority results](../../reports/Test_Evidence/P2/20261109-priority/results.json).

Later-batch validation: incremental real-Qt ASan/UBSan build passed; protocol
target 51 PASS, 0 FAIL, 0 SKIP (23 new + 26 retained functional/data rows,
plus 2 lifecycle rows). Windows and hardware were not exercised.

## Continuous logging failure and sustained-input regressions

The `bluev8_p1_logging` target uses the production MainWindow, manager, SPSC queue,
model, CSV serializer and QFile, with isolated settings and synthetic input only.
Run it through the existing P1 CMake/CTest entry (or `-R '^bluev8_p1_logging$'`).
The test closes discovery sockets and never starts a hardware backend.

Continuous CSV logging now checks header/row write lengths, startup/periodic/final
flush and close errors. The first error is retained; further row writes are
refused until a new file is opened. The GUI stops logging, resets both menu actions,
and retains an incomplete/error label with a nonblocking warning. Failed files
are preserved and receive no automatic finishing notes. Accepted frame counts
are scoped to the new file; they are not a durability guarantee. Normal unfiltered
stop still offers finishing notes; filtered logging keeps its existing behavior.
A final flush failure rejects that window-close attempt so the warning can be read;
the user can subsequently close. No independent writer or disk retry loop is added.

Short/zero/negative writes are injected at the same private byte-write helper used
by the header and CSV rows. Buffered flush failure uses an actual QFile with a
revoked duplicated descriptor. These are software failure-path tests, not a
physical disk removal or power-loss test. The sustained-input case supplies
100,000 sequenced frames at nominal 10,000/s, includes a controlled 120 ms GUI
stall, and checks ordering, zero source queue drops, exact output line count,
GUI timer progress and the configured retained-frame bound. Its 15 s deadline and
1 s heartbeat limit are regression guards, not vehicle performance specifications.
This short offscreen run does not establish hour-long memory stability, interactive
GUI acceptance, native SDK Trace integrity, hardware behavior or Windows results.

The first run also reproduced an oversized receive batch bypassing the display
limit, an uninitialized DBC-color flag, and a MainWindow destructor event-filter
use-after-free. The receive-batch path now checks the configured limit per frame
with the existing 5% eviction policy, rather than following QVector's expanded
capacity; input batches and continuous CSV logging keep all accepted records.
The flag is initialized, and filters are removed before the Ui helper is freed.
This bounds retained receive-frame counts in the exercised mode, not total RSS,
file-import memory or the separate overwrite-mode hash. Raw first-run failures
remain alongside corrected-run results.

2026-11-10 result: real Qt/ASan+UBSan logging target 15 PASS, existing UI target
8 PASS, both 0 FAIL/0 SKIP, no sanitizer diagnostics in the corrected run.
100,000 frames were ordered and written as 100,001 CSV lines (header included),
source queue drops 0, retained receive frames 20,000, measured elapsed 10,016 ms,
maximum GUI heartbeat gap 261 ms including the controlled stall, final flush 7 ms.
These are one short software run, not hardware throughput or durability results.
Evidence and original failures: [results.json](../../reports/Test_Evidence/P2/20261110-logging/results.json).

## 2026-11-10 follow-up: header/batch failures and key transitions

This independent batch uses `logging_io.cpp` to compile the unchanged production
serializer source with `BLUEV8_LOGGING_TEST_IO`. Only that test translation unit
has deterministic header/row/flush operation faults. Positive short writes leave
the prefix in a real QFile. The application continues to compile framefileio.cpp
directly without the fault macro; regenerated CMake rules were checked. No public
header or serialized format was changed. Existing real-QFile buffered-flush tests
are also retained; the injected operation results do not claim a physical disk fault.

Focused command (same existing build/environment, no 100,000-frame repeat):

```sh
QT_QPA_PLATFORM=offscreen <p1-build>/bluev8_p1_logging \
  headerFailures nthRowFailure emptyAndSingleBatch displayCapacityBoundaries \
  repeatedStopIsIdempotent menuStartStopAndModeSwitch cancelLogCreation \
  flushFailureStopsGui finalFlushFailureRejectsClose successfulRoundTripAndNewSessionCounts
```

The cases check failed Header writes/flush, first/third-row negative/short results,
exact preserved complete rows plus partial prefix, rejection of later writes,
unchanged failed-batch counts, first-error retention, successful new-file restart,
empty/single input and 19,999/20,000/20,001/40,001 receive-frame boundaries.
Actual non-native file dialogs and menu handlers cover three Start/Stop sessions,
ordinary/filtered switching and cancellation while idle, switching or after failure.
Settings and files remain isolated. Normal and failed Stop are idempotent: prior
success/failure is returned without extra I/O or another error dialog.

First run: 18 PASS/5 FAIL/0 SKIP. All five failures exposed repeated Stop treating
an already closed file as a fresh failure/repeating the warning. After the three-line
production guard, the same cases passed: 23 PASS/0 FAIL/0 SKIP (21 functional/data
rows plus init/cleanup), 2,172 ms, no ASan/UBSan diagnostics. Raw failures remain.
Results and risk-to-acceptance mapping:
[follow-up evidence](../../reports/Test_Evidence/P2/20261110-logging-followup/results.json).
The earlier short-load evidence is reused. PCAN isolation/integration, long-run
RSS/CPU behavior and a portable file-level incomplete marker remain separate work.

## Main-window PCAN capture controls and scenarios

New/restored PCAN configurations wait for the main-window Start Capture button;
other backend startup behavior is unchanged. The button controls the existing
PCAN reader/Trace lifecycle, retains displayed frames on Stop and starts a fresh
session next time. Unknown release or unfinished file naming offers Retry Stop,
never a new Start. Reset remains an explicit restart and preserves the scenario.
The former capture-pause button is labelled Pause Display / Resume Display.

Vehicle State (issue #4 7552123787, formerly the capture scenario) has four multi-select dropdowns
(Door, Key, Bus, Engine / Power); checked options are written into an editable box, empty at start,
in group and option order, followed by any words typed there. The box's final text (not empty; any
length and all options together since issue #16) is the scenario: it locks during capture, names the
folder, ZIP and R2 object (`<time>_<Vehicle State>_jsv<version>_<send|listen>_S<nn>_<seconds>s`, only
the Vehicle State shortened where Windows' name and path limits need it), and is retained whole in
`session.json` as `capture_scenario` and `vehicle_state`.
It does not change CAN settings or filter the recording. The save-folder link opens the session.

The [SDK fixes the Trace basename](https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/23dd49ef-09fc-4048-935a-cf6345656ebc.htm).
After confirmed Trace OFF and device release, completed channel files gain a
`timestamp_scenario_` prefix; volume numbers and contents remain intact. Windows
filename characters are replaced with underscores while metadata keeps the text.
No overwrite is allowed. Naming failure preserves original files, reports the
failure and blocks Start until Retry Stop succeeds. Active/unverified files are
not renamed. An empty Fake session does not prove native Trace file generation.

`bluev8_p1_isolation` covers real button clicks, blank/default/custom scenarios,
locked editing, fresh sessions, display-only pause, initialization/Trace-enable
failures, release retry and filename collision/retry. Naming uses explicit
filesystem fixtures, not fabricated claims of native SDK Trace output. Existing
CSV isolation cases are retained. See CaptureControl/20261110 evidence.

Windows confirmation on source `d255534`: run42817094855 succeeded. Complete
application and D2 128 / D1 11 / protocol51 / network5 / UI8 / logging23 / isolation11
Qt rows PASS (237 total including lifecycle/data rows), 0 FAIL/SKIP. All five new
control/scenario/failure rows and native DLL/event/queue required rows passed.
Native device/SDK Trace file generation and closure remain separate acceptance.

## D2/P1 integration and CSV/PCAN isolation

Enable `BLUEV8_PCAN_ISOLATION_TESTS=ON` alongside P1 tests and set
`PCAN_BASIC_INCLUDE_DIR` to the existing official SDK Include directory. Build
`bluev8_p1_isolation`; CTest runs only `csvFailureKeepsPcanCapture` for this target.
The shared `unit_tests/d2/fake_pcan_api.h` is the existing D2 SDK boundary fake,
not a second Reader implementation. Header, ordinary/filtered row and flush
failures are injected only into CSV, while events/Trace storage remains healthy.

New frames must reach MainWindow after the CSV fault, with the PCAN session still
CONNECTED, one Initialize, no Uninitialize, no extra Trace Set, Trace ON and no
capture failure/error. The existing events journal must retain UNKNOWN and no
stop/failure; it does not gain a CSV error event. Restarting CSV must not restart
PCAN. Explicit PCAN Stop must then disable Trace and release exactly once.
These observations validate software control/isolation, not native Trace files.

On macOS the isolation executable adds production Reader/Diagnostics plus the
existing scalar shim beside the unchanged non-native application test core;
the Mac application's PCAN factory remains disabled. Windows uses the native
Reader already linked in the core with Fake API injection. P1 CTest writes
per-target Qt txt/XML. Logging CTest selects the affected fault/state cases and
reuses the recorded 100,000-frame result. Integrated Windows CI runs the complete
application plus D2/D1/P1/isolation on the same source commit, preserving actual
Qt results and the existing native DLL/event/queue required cases.

Windows integration first run compiled all targets and passed D2/D1 plus P1
protocol/network/UI, then the intentionally closed descriptor fixture caused CRT
fail-fast (0xc0000409) in periodic flush testing. The fixture now duplicates a
valid read-only descriptor, opens the QFile wrapper for buffered writing with
AutoCloseHandle, and lets the OS reject the actual flush. This preserves the
write-accepted/flush-failed contract while keeping CRT parameter validation enabled.
Mac logging/isolation retest passed with the same assertions. The original failed
Qt output, empty XML and CTest log are retained; Windows confirmation is pending.

Windows retest on source119b9cd succeeded: complete application, D2 128/D1 11,
P1 protocol51/network5/UI8/logging23/isolation6 Qt PASS, all 0FAIL/0SKIP;
native DLL/event/queue and all four isolation data rows uniquely PASS. Job286s,
cache241 hits/6 misses/0errors. Initial failed cold run and raw fixture failure
are preserved. Native SDK capture/Trace file writes and vehicle behavior remain
untested. Full results: reports/Test_Evidence/Integration/20261110/results.json.

## CSV-disabled PCAN/UI check (2026-11-10)

The current capture requirement uses official Trace as the primary record; CSV
logging is optional and excluded from this check. Run the existing opt-in executable
with `sustainedPcanUiWithoutCsv` and a fresh `BLUEV8_SOAK_ROOT`. It drives the same
10,000 frames/s, 8-byte paced Fake source for 180 seconds, with the unchanged
4,000-slot application queue and 20,000-frame display limit. CSV must stay closed.

Acceptance covers 1,800,000 API frames, ordered/bounded display, displayed frames
plus explicitly counted display drops equalling API frames, Fake Trace ON before
Stop, no capture error and bounded clean release. Display drops are reported
separately; a control-flow PASS does not assert a lossless display or native Trace
persistence. Existing `receiveAndBackpressure` and `displaySuspendKeepsReceiver`
evidence is reused instead of rerunning those cases. No SDK/device/Trace files are
simulated as actual writes. The earlier CSV soak and its failure remain unchanged.

Outcome: PASS, 180 seconds / 1,800,000 API and UI frames, zero display drops or
sequence gaps, 20,000 retained frames, heartbeat peak 211 ms, Stop/release 56 ms.
CSV stayed closed; no CSV or native TRC file was created. Qt 3 PASS (one case plus
init/cleanup), 0 FAIL/SKIP, no ASan/UBSan diagnostics. Fake Trace was ON before
Stop and confirmed OFF afterward. This single run does not establish the cause
of the earlier CSV failure or long-term/native Trace stability.
Evidence: `reports/Test_Evidence/Soak/20261110-ui-only/results.json`.

## CSV-disabled 10-minute software validation

Use the same opt-in `bluev8_p1_soak sustainedPcanUiWithoutCsv` entry with
`BLUEV8_SOAK_SECONDS=600`, a fresh `BLUEV8_SOAK_ROOT`, and
`QTEST_FUNCTION_TIMEOUT=720000`. The existing 180-second default remains available.
The load is 10,000 scheduled Fake frames/s, 8-byte sequence payloads, for exactly
6,000,000 frames. This is a software stress rate, not measured bus utilization at
the configured 500 kbit/s. CSV stays closed; production code, queue size and UI
history limit are unchanged.

At minute 5 the real UI button pauses display; after 30 seconds it resumes.
Reader progress and Fake Trace ON are checked during this interval. At the end,
seal the input, wait for all scheduled frames to be read and accounted for as UI
delivery or separately counted display drops, then Stop/release within 5 seconds.
UI sequence gaps must equal display drops, with no duplicate/out-of-order frames
or unexplained tail. Display loss is reported independently of Trace integrity.

`ui-only-metrics.jsonl` records minute samples of RSS/CPU, sampled queue depth and
peak, simulated source backlog peak, UI retention, drops and heartbeat latency.
Reuse the earlier Mac diagnostic bounds: heartbeat <2 seconds, <=20,000 retained
frames; after 3 minutes, no RSS above baseline+128 MiB for 3 consecutive samples
and fitted RSS growth <=2 MiB/minute. These observations do not prove leak freedom.
An external process deadline must preserve logs and stop a hung software test.

The existing Fake only models Trace API state: **this run creates no native
`.trc` and cannot answer whether official Trace reliably persists the load**.
It does not add a test writer or treat synthetic files as SDK evidence. Capture
completeness stays UNKNOWN, including after a software PASS.

Reuse short fault evidence rather than rerun unchanged cases: D2
`sessionDirectoryFailure`, `startFailures:trace_location/trace_enable/trace_verify`,
`watchdogTraceFailure`, `releaseFaults:trace_disable/trace_readback`, and
`journalWriteFailures`; P1 `captureControlFailures:filename-conflict` preserves
both original and conflicting filesystem fixtures and shows retry Stop.
The current software baseline is covered by
`reports/Test_Evidence/CaptureControl/20261110/results.json` (Windows Run
42817094855, Fake 128 PASS, isolation 11 PASS). Directory failure and injected
API errors do not exercise the SDK's actual file-create/write failure. Fixture
preservation is not evidence of native partial-Trace preservation; that remains
unverified. No crash-limit test, rate ladder or repeat CI is part of this batch.

2026-11-10 outcome: software PASS, 600.010 seconds / 6,000,000 reads, zero Read
errors; 5,696,652 delivered plus 303,348 display drops, exactly accounted for.
The sampled pause interval accounts for 297,494 drops, leaving 5,854 outside it.
Drain 52 ms, Stop/release 51 ms, heartbeat peak 623 ms; final RSS 483.8 MiB,
post-warmup slope -2.23 MiB/min. Qt 3 PASS (one case plus lifecycle), 0 FAIL/SKIP.
Fake Trace was observed ON 13 times and confirmed OFF at closure. No CSV/TRC was
created; completeness remains UNKNOWN. Results and original failure/logs:
`reports/Test_Evidence/Soak/20261110-10min-software/results.json`.

## CSV-disabled display-overflow diagnosis (2026-11-11)

The 60-second diagnostic mode uses `BLUEV8_SOAK_SECONDS=60` and
`BLUEV8_SOAK_DIAGNOSE=1` with the same opt-in executable, rate, queue and CSV OFF.
It records bounded GUI event/callback wall versus thread CPU times, receiver
batch gaps, and process VM counters in `ui-probe.json`; metrics are sampled each
second. Logging is buffered until cleanup. There is no external profiler during
the valid diagnostic runs. The extra observation can still affect scheduling.

The first run reproduced 120 display drops at session 11.539 seconds. A GUI
update occupied 11.127--11.540 seconds, including a 378 ms viewport paint, while
the Reader continued batches at 11.293 and 11.536 seconds. Model append peaked
at 58 ms and the GUI update slot at 13 ms. The GUI-owned display queue can fill
while painting prevents its 20 ms consumer timer from running. This Mac/Fake
path has no Windows receive event; its nominal 250 ms polling batches amplify
burst pressure. It does not establish a Windows event-wakeup failure or Trace loss.

A follow-up identified the viewport as `canFramesView` and observed no pageins
in its measured paints, but did not reproduce drops. The >300 ms off-CPU portion
of the original event is not fully attributed. An attempted native stack sample
disrupted timing and caused a separate test failure; that evidence is retained
and excluded from application latency conclusions.

The localized production change reduces per-byte temporary strings in the
frame table's hex/ASCII rendering. Fixed 20,000-iteration formatting cost was
269.9 ms before versus 42.4 ms after in this single Mac ASan comparison. That is
not an 84% whole-UI improvement claim. Seven formatting fixture rows cover high
bytes, wrapping, decimal, empty/RTR/error and 64-byte frames. After-change UI
16 PASS, logging 32 PASS, and the 60-second software case 3 PASS; 600,000 reads
and UI deliveries, 0 display drops, heartbeat peak 188 ms, Stop/release 60 ms.
The pre-change zero-drop follow-up means this does not prove all display loss
is fixed. Reader/Trace/queue/rate/retention are unchanged; actual TRC persistence
remains UNKNOWN. Original outputs, failures and comparison:
`reports/Test_Evidence/Soak/20261110-ui-diagnosis/results.json`.

Windows source `a5ccb3b`, Run 42880450940 / Job 130055003143: SUCCESS, complete
application build and Qt 245 PASS / 0 FAIL/SKIP (including lifecycle/data rows).
All seven formatting fixtures and the fixed-work measurement uniquely PASS.
Only the 10,182-byte compact summary was downloaded and SHA256-verified; the
complete success artifact was not downloaded. This is Windows software/API
fixture evidence, not native device capture or Trace-file persistence.

## Opt-in macOS 20-minute steady-load soak

`BLUEV8_PCAN_SOAK_TESTS=ON` adds only `bluev8_p1_soak` on macOS; it is OFF by
default and is not registered in ordinary CTest/Windows CI. It reuses the existing
P1 core, production PCAN Reader/Diagnostics and official header plus existing
scalar shim. No production or existing test source/threshold is changed.

The executable requires `BLUEV8_SOAK_SECONDS=1200`, `BLUEV8_SOAK_ROOT` for local
raw files, and `BLUEV8_SOAK_METRICS` for a new JSONL file. Use the existing Qt/SDK
build and `QTEST_FUNCTION_TIMEOUT=1500000`; the independent runner also limits
the process group to 25 minutes. An idle-sleep assertion is scoped to that process.
Synthetic SDK reads are paced at 10,000/s for 20 minutes with 8-byte little-endian
sequence payloads. The default 4,000 queue slots and configured 20,000-frame GUI
history are used. The source represents idealized scheduled backlog, not an
actual finite native-driver buffer. Fake Trace confirms API control only.

A first-row CSV preflight validates the independent streaming checker early.
At completion every CSV row is streamed and checked for field layout, timestamp,
sequence and total count (12,000,000), without loading the entire file into RAM.
Stop/CSV flush must complete within 5 seconds; a separate 5-second phase watchdog
also covers final restart/stop. The same owner must Start again, log 32 fresh
frames, and release exactly once per session. Earlier fault-injection evidence is
reused; no error-combination or rate ladder is added to this run.

Each minute records actual interval, current RSS (Mach task info), CPU (getrusage,
100% means one core), generated/received/CSV-accepted frames, display drops,
approximately sampled queue peak, simulated source backlog peak, heartbeat peak,
retained GUI frames and current CSV size. Zero drops/order errors, retained frames
<=20,000, heartbeat peak<2s and CSV<=1.5GiB are the batch criteria. After a 3-minute
warmup, reject RSS growth exceeding baseline+128MiB for 3 consecutive minute
samples, or a post-warmup fitted slope above 2MiB/min. These diagnostic thresholds
apply to this Mac/ASan configuration, not vehicle throughput or leak-free proof.

Raw CSV and complete Qt output remain in the local ignored runtime directory;
only the small configuration, metrics, summaries and actual result are committed.
Failure/interruption preserves raw files; the test does not repeat until it passes.
Product and all existing Windows compilation inputs remain unchanged, so the
existing integrated Windows evidence is reused for this Mac-only test addition.

2026-11-10 outcome: FAIL before the 20-minute target. At capture mono104,838ms,
994 display drops were observed; the process finished safely after109.96s. Raw
CSV contains1,047,335 contiguous valid rows; API read_ok1,050,318 and Read errors0.
The remaining difference includes the unconsumed shutdown tail and is not another
measured runtime-drop count. RSS warmup was not reached, so no long-term memory
or20-minute stability PASS is claimed. No lower-rate or larger-queue rerun was made.
Evidence: reports/Test_Evidence/Soak/20261110-20min/results.json. The producer's
idealized scheduling versus actual worker/GUI transient backlog remains to diagnose.
