#!/usr/bin/env python3
"""Gate ctest on a tracked known-failure baseline.

usage: check_unit_test_baseline.py <build-dir> <baseline-file>

Reads ctest's <build-dir>/Testing/Temporary/LastTestsFailed.log ("<n>:<name>"
per failed test; absent when everything passed) and compares it with a baseline
file (one ctest name per line, '#' comments). Exit 1 ONLY for a failing suite
that is not in the baseline (a regression). Baseline entries that now pass are
printed as ::warning:: so the list can only shrink. Wire it as the step AFTER
`ctest ... || echo '::notice::checking against baseline'`.
"""
import pathlib
import sys


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <build-dir> <baseline-file>", file=sys.stderr)
        return 2
    build_dir = pathlib.Path(sys.argv[1])
    baseline_file = pathlib.Path(sys.argv[2])

    known = set()
    for line in baseline_file.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            known.add(line)

    failed_log = build_dir / "Testing" / "Temporary" / "LastTestsFailed.log"
    failed = set()
    if failed_log.exists():
        for line in failed_log.read_text().splitlines():
            line = line.strip()
            if line and ":" in line:
                failed.add(line.split(":", 1)[1])

    regressions = sorted(failed - known)
    fixed = sorted(known - failed)
    expected = sorted(failed & known)

    print(f"ctest failures: {len(failed)}  baseline entries: {len(known)}")
    print(f"  still failing as expected: {len(expected)}")
    if fixed:
        print(f"::warning::{len(fixed)} baseline suite(s) now PASS - remove them from "
              f"{baseline_file}: {', '.join(fixed)}")
    if regressions:
        for name in regressions:
            print(f"::error::unit-test regression: {name} fails and is not in the baseline")
        return 1
    print("no unit-test regressions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
