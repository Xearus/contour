import importlib.util
from pathlib import Path
import unittest


ENGINE = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


coverage = load("coverage_report", ENGINE / "coverage/report.py")
regression = load("known_regression", ENGINE / "tests/check_upstream_regression.py")
triage = load("triaged_mismatches", ENGINE / "tests/check_triaged_mismatches.py")
fixtures = load("reference_import", ENGINE / "fixtures/import_reference.py")


class CoverageTests(unittest.TestCase):
    def test_zero_hit_files_remain_in_subsystem_denominators(self):
        files = []
        for name, hits in (("src/libslic3r/Polygon.cpp", 3),
                           ("src/libslic3r/Geometry/Unused.cpp", 0),
                           ("src/clipper/clipper.cpp", 2)):
            item = {"filename": name}
            for metric in coverage.METRICS:
                item.update({metric + "_covered": hits, metric + "_total": 10})
            files.append(item)
        groups = coverage.summarize(files)
        self.assertEqual(groups["core/geometry"]["line_total"], 20)
        self.assertEqual(groups["core/geometry"]["line_covered"], 3)
        self.assertEqual(groups["bundled/clipper"]["line_total"], 10)

    def test_inventory_rejects_partial_instrumentation(self):
        command = {"file": str(ENGINE.parent / "src/libslic3r/Print.cpp"),
                   "command": "c++ --coverage -c Print.cpp"}
        with self.assertRaisesRegex(ValueError, "non-atomic"):
            coverage.compilation_inventory([command], ENGINE.parent, set())
        command["command"] += " -fprofile-update=atomic"
        result = coverage.compilation_inventory([command], ENGINE.parent, set())
        self.assertFalse(result[0]["has_reported_lines"])

    def test_component_only_build_cannot_claim_full_core(self):
        with self.assertRaisesRegex(ValueError, "No slicing core"):
            coverage.compilation_inventory([], ENGINE.parent, set())

    def test_reachable_core_excludes_only_exact_evidenced_files(self):
        files = []
        for name, hits in (("src/libslic3r/Print.cpp", 8),
                           ("src/libslic3r/Arrange.cpp", 0),
                           ("src/clipper/clipper.cpp", 7)):
            item = {"filename": name}
            for metric in coverage.METRICS:
                item.update({metric + "_covered": hits, metric + "_total": 10})
            files.append(item)
        result = coverage.reachable_core_metrics(files, [
            {"file": "src/libslic3r/Arrange.cpp"}])
        self.assertEqual(result["line_total"], 10)
        self.assertEqual(result["line_covered"], 8)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            coverage.reachable_core_metrics(files, [
                {"file": "src/libslic3r/Arrange.cpp"},
                {"file": "src/libslic3r/Arrange.cpp"}])
        with self.assertRaisesRegex(ValueError, "does not match"):
            coverage.reachable_core_metrics(files, [
                {"file": "src/libslic3r/Missing.cpp"}])


class KnownRegressionTests(unittest.TestCase):
    def report(self, extra=""):
        return (
            '<testsuites><testsuite><testcase name="' + regression.CASE + '">'
            '<failure message="' + regression.EXPRESSION + '">'
            'test_indexed_triangle_set.cpp:282</failure>' + extra +
            '</testcase></testsuite></testsuites>')

    def test_only_the_exact_known_assertion_is_accepted(self):
        self.assertTrue(regression.matches_known_failure(1, self.report()))
        self.assertFalse(regression.matches_known_failure(0, self.report()))
        self.assertFalse(regression.matches_known_failure(
            1, self.report('<failure message="new failure"/>')))
        self.assertFalse(regression.matches_known_failure(
            1, self.report().replace(regression.EXPRESSION, "different assertion")))
        self.assertFalse(regression.matches_known_failure(
            1, "<testsuites><testsuite><testcase/></testsuite></testsuites>"))

    def test_triaged_mismatch_requires_exact_source_and_expression(self):
        spec = triage.SPECS[0]
        report = (
            '<testsuites><testsuite><testcase name="' + spec[2] + '">'
            '<failure message="' + spec[3] + '">'
            + spec[4] + '</failure></testcase></testsuite></testsuites>')
        self.assertTrue(triage.matches_failure(1, report, spec))
        self.assertFalse(triage.matches_failure(
            1, report.replace(spec[4], "different.cpp:1"), spec))


class FixtureTests(unittest.TestCase):
    def test_import_rejects_path_escape_and_corrupt_artifacts(self):
        for name in ("../escape", "/absolute", "folder/../../escape", "C:\\escape"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                fixtures.safe_relative(name)
        import hashlib
        expected = {"path": "model.stl", "size_bytes": 5,
                    "sha256": hashlib.sha256(b"model").hexdigest()}
        fixtures.verify_bytes(b"model", expected)
        with self.assertRaises(ValueError):
            fixtures.verify_bytes(b"other", expected)


if __name__ == "__main__":
    unittest.main()
