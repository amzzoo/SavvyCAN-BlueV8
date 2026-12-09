#!/usr/bin/env python3
"""Fail when tools/ci/run_d2_windows.ps1 requires a Qt Test function that no longer exists.

run_d2_windows.ps1 lists the test cases each test program must PASS ('name' or 'name(row)').
When a test is removed or renamed and the list is not, the D2 Windows CI fails only after the
whole build and test run, at "QtTest evidence validation failed" (CI 48197324547: the vehicle-mode
tests removed in a1f0043 were still required). This check takes seconds.

A required case is a quoted camelCase name in the script; it must be a test function
(`void name()`) in some file under unit_tests/. Data rows are not checked (many are built at run
time); a missing row still fails in the CI evidence step.

Usage: python3 tools/ci/check_required_cases.py
"""
import glob
import re
import sys

SCRIPT = 'tools/ci/run_d2_windows.ps1'


def main():
    with open(SCRIPT, encoding='utf-8') as f:
        script = f.read()
    functions = set()
    for path in glob.glob('unit_tests/**/*.cpp', recursive=True):
        with open(path, encoding='utf-8', errors='replace') as f:
            functions |= set(re.findall(r'void\s+(\w+)\s*\(\s*\)', f.read()))
    required = re.findall(r"'([a-z][a-z0-9]*[A-Z][A-Za-z0-9]*)(?:\([^)']*\))?'", script)
    missing = sorted({name for name in required if name not in functions})
    for name in missing:
        print(f'{SCRIPT}: requires {name}, which is not a test function under unit_tests/; '
              'remove it from the list or restore the test')
    return 1 if missing else 0


if __name__ == '__main__':
    sys.exit(main())
