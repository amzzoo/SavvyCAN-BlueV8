#!/usr/bin/env python3
"""Report actual QtTest JUnit cases, rejecting missing/failed/skipped required cases.

QtTest writes files explicitly: Windows console/debug output is not evidence of
which cases ran. CTest's one-test-per-executable JUnit is a different artifact.
"""
import argparse
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


def summarize(path):
    root = ET.parse(path).getroot()
    cases = []
    for element in root.iter("testcase"):
        name = element.get("name")
        if not name:
            raise ValueError("QtTest testcase is missing its actual name")
        failed = element.find("failure") is not None or element.find("error") is not None
        skipped = element.find("skipped") is not None
        if failed and skipped:
            raise ValueError("Conflicting failure/skip results for " + name)
        status = "FAIL" if failed else "SKIP" if skipped else "PASS"
        cases.append({"name": name, "class": element.get("classname", ""), "status": status})
    if not cases:
        raise ValueError("QtTest XML contains no testcase records; refusing inferred success")
    return {"source": path.name, "scope": "actual QtTest JUnit testcase records, including lifecycle/data rows",
            "counts": {status: sum(case["status"] == status for case in cases) for status in ("PASS", "FAIL", "SKIP")},
            "cases": cases}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("xml", type=Path)
    parser.add_argument("--json-output", type=Path, required=True)
    parser.add_argument("--required-pass", action="append", default=[])
    parser.add_argument("--quiet", action="store_true", help="Print counts and non-PASS cases only; retain every case in JSON")
    args = parser.parse_args()
    try:
        result = summarize(args.xml)
        args.json_output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        for case in result["cases"]:
            if not args.quiet or case["status"] != "PASS":
                print(f"QtTest {case['status']}: {case['class']}::{case['name']}")
        print("QtTest actual counts: " + json.dumps(result["counts"], sort_keys=True))
        for name in args.required_pass:
            matching = [case for case in result["cases"] if case["name"] == name]
            if len(matching) != 1 or matching[0]["status"] != "PASS":
                raise ValueError("Required QtTest case did not uniquely PASS: " + name)
        if result["counts"]["FAIL"]:
            raise ValueError("QtTest XML contains actual failures")
    except (OSError, ValueError, ET.ParseError) as error:
        print("QtTest evidence validation failed: " + str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
