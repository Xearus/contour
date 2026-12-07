import argparse
from pathlib import Path
import signal
import subprocess
import sys
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("reports", type=Path)
    arguments = parser.parse_args()
    arguments.reports.mkdir(parents=True, exist_ok=True)

    crash = subprocess.run(
        [str(arguments.executable), "Fill: Pattern Path Length", "-r", "compact"],
        capture_output=True, text=True, timeout=60)
    if crash.returncode != -signal.SIGSEGV:
        print(crash.stdout + crash.stderr, file=sys.stderr)
        print("Fill pattern-path crash changed; re-triage.", file=sys.stderr)
        return 1
    print("Recorded exact Pattern Path Length SIGSEGV.")

    mismatch = subprocess.run(
        [str(arguments.executable),
         "Fill: conformal orthogonal uses offset loops on odd layers",
         "-r", "junit"],
        capture_output=True, text=True, timeout=60)
    report = arguments.reports / "conformal-orthogonal.xml"
    report.write_text(mismatch.stdout, encoding="utf-8")
    try:
        root = ET.fromstring(mismatch.stdout)
        failures = root.findall(".//failure")
        expected = (
            mismatch.returncode == 1
            and len(failures) == 1
            and failures[0].get("message") == "closed >= 1"
            and "test_fill.cpp:1283" in (failures[0].text or "")
            and not root.findall(".//error"))
    except ET.ParseError:
        expected = False
    if not expected:
        print(mismatch.stdout + mismatch.stderr, file=sys.stderr)
        print("Conformal orthogonal mismatch changed; re-triage.", file=sys.stderr)
        return 1
    print("Recorded exact conformal orthogonal closed-loop mismatch.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
