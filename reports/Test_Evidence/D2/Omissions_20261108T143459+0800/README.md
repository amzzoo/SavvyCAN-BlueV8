# D2 two omissions evidence

This batch covers incomplete-restoration configuration protection and total-microsecond timestamps at PCAN receive/TRC 1.1 only. See `results.json`, `review-summary.md` and `tester/README.md`.

The committed tester subset preserves all three original Qt text/XML results, frozen inputs, real command/exit records, build diagnostics and aggregate mapping. V1/V2 test-fixture failures are retained; only the four affected rows were rerun after their precise corrections. Source/production hashes are recorded.

Tool-installation and path-correction diagnostics, duplicate frozen diffs and the complete tool/build runtime remain local in the main workspace. `commands.jsonl` and `raw-hashes.json` also refer to those local originals; a clone does not include the complete local runtime. No binaries, package archives, SDK files or vehicle data are part of this batch.

Windows run [42456523515](https://github.com/amzzoo/SavvyCAN-BlueV8/actions/runs/42456523515) succeeded for source `4e1b6bf864ef313f8eccef08deaf6e6b92de82d9`: complete application build, actual Qt Fake96/D1 11 PASS, both zero FAIL/SKIP. `windows/` preserves the necessary original logs/XML/summaries and input/exit metadata. The full downloaded artifact ZIP matches the GitHub SHA-256 digest; full archive, remaining originals and complete decoded job log remain local in this batch runtime. This new run is fully recorded; it does not process the older pending artifact. See `windows/verification.json`.
