import argparse
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET


SPECS = (
    ("3mf-hull", 0, "Scenario: 2D convex hull of sinking object",
     "res", "test_3mf.cpp:132"),
    ("voronoi-in", 1, "Voronoi offset",
     "offsetted_polygons_in.size() == ot.num_inner", "test_voronoi.cpp:1390"),
    ("voronoi-out", 1, "Voronoi offset with edge collapse",
     "offsetted_polygons_out.size() == ot.num_outer", "test_voronoi.cpp:1771"),
)


def matches_failure(returncode, report, spec):
    _, _, case, expression, source = spec
    root = ET.fromstring(report)
    failures = root.findall(".//failure")
    cases = root.findall(".//testcase")
    return (
        returncode == 1
        and not root.findall(".//error")
        and len(failures) == 1
        and any(case in (item.get("name") or "") for item in cases)
        and failures[0].get("message") == expression
        and source in (failures[0].text or "")
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("format_tests", type=Path)
    parser.add_argument("voronoi_tests", type=Path)
    parser.add_argument("reports", type=Path)
    arguments = parser.parse_args()
    executables = (arguments.format_tests, arguments.voronoi_tests)
    arguments.reports.mkdir(parents=True, exist_ok=True)
    for spec in SPECS:
        executable = executables[spec[1]]
        result = subprocess.run(
            [str(executable), spec[2], "-r", "junit"],
            capture_output=True, text=True, timeout=60)
        report = arguments.reports / (spec[0] + ".xml")
        report.write_text(result.stdout, encoding="utf-8")
        try:
            expected = matches_failure(result.returncode, result.stdout, spec)
        except ET.ParseError:
            expected = False
        if not expected:
            print(result.stdout + result.stderr, file=sys.stderr)
            print("Triaged geometry mismatch changed: " + spec[0], file=sys.stderr)
            return 1
        print("Recorded exact inherited mismatch: " + spec[0])
    return 0


if __name__ == "__main__":
    sys.exit(main())
