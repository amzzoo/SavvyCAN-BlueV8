# D2 omissions targeted verification

Final selected scope: **25 functional rows PASS** from **21 first-run PASS rows + 4 V3 PASS rows**. This is combined coverage, not a single 27-PASS run.

- V1: configure/build exit0; test exit4; Qt23PASS/4FAIL/0SKIP including lifecycle. New QVariantList single-scalar constructor fixture errors retained in `targeted-qt.txt/xml` and `first-results.json`.
- V2: incremental build exit0; four affected rows test exit4; Qt2PASS/4FAIL/0SKIP. Existing CANBus default data-rate expectation error retained in `rerun-qt.txt/xml` and `rerun-results.json`.
- V3: incremental build exit0; only four affected rows test exit0; Qt6PASS/0FAIL/0SKIP, including two lifecycle rows. Raw `rerun-v3-qt.txt/xml` and `rerun-v3-results.json`.

Production and direct dependency hashes remain unchanged across all three inputs. Supervisor corrected only new test constructors and the exact existing data-rate default expectation. No skipped cases, relaxed thresholds or production changes were used to get a passing result.

`results.json` maps every covered functional row to its raw XML/input. `inputs*.json` freeze source hashes; `commands.jsonl` records exact argv/cwd/environment/time/exit code and stdout/stderr paths. `build-flags.make.txt` and `build-link.txt.txt` retain actual sanitizer compile/link flags.

Real Qt6.8.3/FakeApi on macOS12.7.6 x86_64, AppleClang14, CMake4.4.4, ASan+UBSan. No sanitizer error observed in this selected scope. This is not Windows/native SDK/device/Trace disk validation or full application/regression verification. D0/D1/SPSC were not run.

Temporary tool restoration used pinned CMake4.4.4/aqt3.3.0 from PyPI and Qt6.8.3 required archives from the official Qt repository with hash checks retained. Two preparation failures and their exact local path corrections are retained separately; they were not product test failures. Binaries, SDK, package archives and full runtime remain local and are not distribution artifacts.
