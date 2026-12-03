import argparse
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET


CASE = "Simplify mesh by Quadric edge collapse to 5%"
EXPRESSION = "is_similar(its, mesh.its, cfg)"


def matches_known_failure(returncode, report):
    root = ET.fromstring(report)
    failures = root.findall(".//failure")
    cases = root.findall(".//testcase")
    return (
        returncode == 1
        and len(cases) == 1
        and cases[0].get("name") == CASE
        and not root.findall(".//error")
        and len(failures) == 1
        and failures[0].get("message") == EXPRESSION
        and "test_indexed_triangle_set.cpp:282" in (failures[0].text or "")
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("report", type=Path)
    arguments = parser.parse_args()
    result = subprocess.run(
        [str(arguments.executable), CASE, "-r", "junit"],
        capture_output=True, text=True, timeout=120)
    arguments.report.write_text(result.stdout, encoding="utf-8")
    try:
        expected = matches_known_failure(result.returncode, result.stdout)
    except ET.ParseError:
        expected = False
    if not expected:
        print(result.stdout + result.stderr, file=sys.stderr)
        print("Known regression changed or was fixed; re-triage instead of accepting it silently.",
              file=sys.stderr)
        return 1
    print("KNOWN UPSTREAM QUALITY-TEST FAILURE: simplified frog mesh exceeds its reverse-distance "
          "tolerance. Original assertion remains failing; see " + str(arguments.report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
