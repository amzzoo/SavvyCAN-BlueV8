# D2 two omissions: independent review

Baseline: `3a80c08422be4c5f5da272d66b74b843bf45edbc`.
Target: `codex/d2-windows-validation-20261107`, existing D2 worktree.
Reviewer: native `reviewer` role (project Sol/xhigh configuration), read-only.

No blocking production defect was found. A test-construction defect identified
during validation is documented in the targeted follow-up below.

- Configuration: array-length rejection and null restoration both set the lifetime
  save protection; the save entry rejects list writes. Normal restoration,
  non-null initialization failure and optional-field defaults retain their behavior.
- Warning: nonblocking `open()`, parent ownership and `WA_DeleteOnClose` are
  consistent; accepting the warning does not clear the protection.
- Timestamps: PCAN receive and TRC 1.1 now provide total microseconds to existing
  downstream `microSeconds()` consumers. Public model, conversion formulas,
  other devices and other format branches are unchanged.
- Tests check original settings after actual destruction, without prior cleanup,
  and assert total microseconds directly across seconds and PCAN overflow.
- Reviewer ran only static `git --no-optional-locks diff --check`: exit 0.

Source references: `connectionwindow.cpp:732,740,755,771`,
`pcanbasicconnection.cpp:228`, `framefileio.cpp:1547`,
`tst_pcan.cpp:288,354,397,664,673,854,872`.
This review did not execute a build/test. Real Qt warning visibility, dismissal,
window reopen and destructor behavior are delegated to the batch's targeted tests.

## Targeted follow-up after the first real Qt run

Clang warnings and the real run exposed a P2 test-construction defect in nine
new single-scalar `QVariantList({integer})` expressions
(`tst_pcan.cpp:405,406,440-446`). Qt 6.8.3's `QList(qsizetype)` overload
was selected, producing a list size rather than a one-element value list.
The reviewer independently confirmed the overloads against the installed
`qlist.h:281,294` and the retained compiler output.

All nine expressions now explicitly contain `QVariant(value)` elements,
excluding the size overload. This changes only the new test setup/expected values;
all four production-file hashes remain unchanged. The initial four failures are
retained, and only the four affected compatibility rows are rerun after rebuild.
The original production review found no blocking issue; it is not a claim that
the initial test file had no defects.

The V2 run then reached a separate new-test expectation error in the same four
rows: a zero data-rate request retains the existing CANBus default of 2,000,000,
rather than setting the rate to zero. The supervisor directly verified
`canconnection.cpp:47-48` and `canbus.cpp:12`, checked the other expected fields
against the constructor, and corrected only that expectation with its source
rationale. V1 and V2 output remains unchanged. V3 rebuilds and reruns only these
four affected rows; production hashes are unchanged throughout.
