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
cmake --build <p1-build> --target bluev8_p1_protocol bluev8_p1_network bluev8_p1_ui --parallel 2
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
