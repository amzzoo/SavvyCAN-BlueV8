# D2 PCAN lifetime evidence

Scope: callback source lifetime, worker/continuation teardown, and UNKNOWN Remove/Reset ownership only. See `results.json`, `review-summary.md`, and `tester/summary.json`.

The selected local Qt/Fake evidence preserves V1 actual GUI-retry failures, V2 corrected retry results and V3 stronger continuation proof, plus all raw inputs/commands/TXT/XML. This is combined functional coverage, not a single all-PASS run. Windows-only cases are NOT RUN on macOS. No hardware or native capture acceptance is claimed.

The existing Qt/CMake/SDK and build directory were reused. Full local runtime and unneeded intermediate derived summaries stay local. Public deletion contract and remaining UNKNOWN ownership limits are documented in the existing decision log.
