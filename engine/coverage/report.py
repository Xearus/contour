import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import shlex
import subprocess


METRICS = ("line", "function", "branch")


def subsystem(filename):
    if filename.startswith("engine/slicer/"):
        return "adapter"
    if filename.startswith("src/libslic3r/"):
        name = filename.removeprefix("src/libslic3r/")
        for group, prefixes in (
            ("gcode", ("GCode", "Extruder", "Cooling")),
            ("configuration", ("Config", "PrintConfig", "PlaceholderParser")),
            ("layers-and-pipeline", ("Print", "Layer", "TriangleMeshSlicer", "Slicing")),
            ("extrusion-and-fill", ("Fill/", "Arachne/", "Perimeter", "Extrusion", "Flow")),
            ("supports-and-adhesion", ("Support", "TreeSupport", "Brim", "Bridge", "Raft")),
            ("models-and-meshes", ("Model", "TriangleMesh", "Mesh", "Format/", "SLA/IndexedMesh")),
            ("geometry", ("Geometry", "Point", "Polygon", "Polyline", "Line.", "Clipper",
                          "clipper", "BoundingBox", "AABB", "CutSurface", "IntersectionPoints",
                          "Triangulation", "EdgeGrid")),
        ):
            if name.startswith(prefixes):
                return "core/" + group
        return "core/other"
    if filename == "src/slic3r/Utils/ColorSpaceConvert.cpp":
        return "core/shared-color-math"
    return "bundled/" + filename.split("/")[1]


def measured_source(filename):
    return filename.startswith("src/") or filename in (
        "engine/slicer/api.cpp", "engine/slicer/main.cpp", "engine/slicer/nanosvg.cpp")


def compilation_inventory(commands, root, reported_files):
    inventory = {}
    for command in commands:
        source = Path(command["file"])
        if not source.is_absolute():
            source = Path(command["directory"]) / source
        try:
            relative = source.resolve().relative_to(root).as_posix()
        except ValueError:
            continue
        if not measured_source(relative):
            continue
        arguments = command.get("arguments") or shlex.split(command["command"])
        if "--coverage" not in arguments or "-fprofile-update=atomic" not in arguments:
            raise ValueError("Uninstrumented or non-atomic production translation unit: " + relative)
        inventory[relative] = {
            "file": relative,
            "subsystem": subsystem(relative),
            "has_reported_lines": relative in reported_files,
        }
    if not any(item.startswith("src/libslic3r/") for item in inventory):
        raise ValueError("No slicing core found; this is not a full-core coverage build.")
    return sorted(inventory.values(), key=lambda item: item["file"])


def summarize(files):
    groups = defaultdict(lambda: {metric + suffix: 0
                                 for metric in METRICS for suffix in ("_covered", "_total")})
    for item in files:
        group = groups[subsystem(item["filename"])]
        for key in group:
            group[key] += item[key]
    return dict(sorted(groups.items()))


def reachable_core_metrics(files, exclusions):
    by_file = {item["filename"]: item for item in files}
    excluded_files = []
    for item in exclusions:
        filename = item["file"]
        if filename not in by_file:
            raise ValueError("Reachability classification does not match the report: " + filename)
        excluded_files.append(filename)
    if len(set(excluded_files)) != len(excluded_files):
        raise ValueError("Reachability classifications contain duplicate files")

    excluded = set(excluded_files)
    totals = {metric + suffix: 0
              for metric in METRICS for suffix in ("_covered", "_total")}
    for filename, item in by_file.items():
        if not filename.startswith("src/libslic3r/") and filename != "src/slic3r/Utils/ColorSpaceConvert.cpp":
            continue
        if filename in excluded:
            continue
        for key in totals:
            totals[key] += item[key]
    return totals


def ratio(metrics, kind):
    covered, total = metrics[kind + "_covered"], metrics[kind + "_total"]
    return f"{covered}/{total} ({100 * covered / total:.2f}%)" if total else "n/a"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    arguments = parser.parse_args()
    root = arguments.root.resolve()
    build = arguments.build.resolve()
    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    compilation_inventory(commands, root, set())
    summary_path = output / "gcovr-summary.json"
    subprocess.run([
        "gcovr", "--root", str(root), str(build), "-j", "2",
        "--filter", re.escape(str(root / "src")) + "/",
        "--filter", re.escape(str(root / "engine/slicer")) +
        "/((api|main|nanosvg)\\.cpp$|include/)",
        "--json-summary", str(summary_path),
        "--json", str(output / "coverage.json"),
        "--html-details", str(output / "index.html"),
    ], check=True, cwd=root)
    summary = json.loads(summary_path.read_text(encoding="utf-8"))
    files = summary["files"]
    inventory = compilation_inventory(
        commands,
        root, {item["filename"] for item in files})
    groups = summarize(files)
    upstream = json.loads((root / "engine/upstream.json").read_text(encoding="utf-8"))
    regressions = upstream["known_quality_regressions"]
    reachability = json.loads(
        (root / "engine/coverage/reachability.json").read_text(encoding="utf-8"))
    reachable = reachable_core_metrics(files, reachability["exclusions"])
    result = {
        "scope": "compiled headless FFF core, adapter and bundled sources; not all upstream features",
        "system_libraries_instrumented": False,
        "conditional_or_uninstantiated_code_measured": False,
        "known_quality_regressions": regressions,
        "known_runtime_regressions": upstream.get("known_runtime_regressions", []),
        "unintegrated_test_candidates": upstream.get("unintegrated_test_candidates", []),
        "gcovr_version": subprocess.check_output(["gcovr", "--version"], text=True).splitlines()[0],
        "subsystems": groups,
        "reachable_core_scope": reachability["scope"],
        "reachable_core": reachable,
        "reachable_core_exclusions": reachability["exclusions"],
        "translation_units": inventory,
        "unexecuted_files": [
            item["filename"] for item in files
            if item["line_total"] and item["line_covered"] == 0],
        "translation_units_without_reported_lines": [
            item["file"] for item in inventory if not item["has_reported_lines"]],
    }
    (output / "scope.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    lines = [
        "# Compiled FFF coverage baseline", "",
        "Coverage is execution evidence, not proof of correct slicing.", "",
        "| Subsystem | Lines | Functions | Branches |",
        "|---|---:|---:|---:|",
    ]
    for name, metrics in groups.items():
        lines.append("| " + name + " | " +
                     " | ".join(ratio(metrics, metric) for metric in METRICS) + " |")
    for name, select in (("Core total", lambda key: key.startswith("core/")),
                         ("Adapter total", lambda key: key == "adapter"),
                         ("Bundled total", lambda key: key.startswith("bundled/"))):
        totals = {metric + suffix: sum(values[metric + suffix]
                                      for key, values in groups.items() if select(key))
                  for metric in METRICS for suffix in ("_covered", "_total")}
        lines.append("| **" + name + "** | " +
                     " | ".join(ratio(totals, metric) for metric in METRICS) + " |")
    lines.append("| **Reachable FFF core (evidenced)** | " +
                 " | ".join(ratio(reachable, metric) for metric in METRICS) + " |")
    lines += [
        "", f"Audited {len(inventory)} distinct production translation units for instrumentation.",
        f"Entirely unexecuted reported files: {len(result['unexecuted_files'])}.",
        f"Translation units with no reported executable lines: "
        f"{len(result['translation_units_without_reported_lines'])}; see scope.json.",
        "", "Excluded from the denominator: tests, checker, system libraries, generated build",
        "files, disabled source files, preprocessor-disabled code and uninstantiated templates.",
        "Compiled but unexercised import/CAD and other features remain in the core report.",
        "Reachable FFF core subtracts only exact files documented in "
        "engine/coverage/reachability.json.",
        "Inline/header function counts are gcovr counts, not a count of API features.",
        f"{len(regressions)} inherited quality-test failure(s) remain explicitly tracked,",
        "not validated behavior; see upstream-known-regression.xml and scope.json.",
        f"{len(result['known_runtime_regressions'])} runtime failure(s) remain exact-characterized; "
        "see the known-regression artifacts and scope.json.",
        "Unintegrated inherited test candidates and their unresolved findings are listed in scope.json.",
        "No coverage threshold is imposed on this first baseline.",
    ]
    rendered = "\n".join(lines) + "\n"
    (output / "summary.md").write_text(rendered, encoding="utf-8")
    print(rendered)


if __name__ == "__main__":
    main()
