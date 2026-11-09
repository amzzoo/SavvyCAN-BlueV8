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
