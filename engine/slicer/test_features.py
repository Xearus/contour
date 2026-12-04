"""Synthetic feature regressions; pass contour-slice or --library libcontour_engine.so."""

import ctypes
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from collections import namedtuple


USE_LIBRARY = sys.argv[1] == "--library"
if USE_LIBRARY:
    sys.argv.pop(1)
SLICER = Path(sys.argv.pop(1)).resolve()
if USE_LIBRARY:
    NATIVE_SLICE = ctypes.CDLL(str(SLICER)).contour_slice_stl
    NATIVE_SLICE.argtypes = [
        ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p,
        ctypes.POINTER(ctypes.c_char), ctypes.c_size_t,
    ]
    NATIVE_SLICE.restype = ctypes.c_int


Move = namedtuple("Move", "role start end extrusion")


def write_boxes(path, boxes):
    triangles = [
        (0, 2, 1), (0, 3, 2), (4, 5, 6), (4, 6, 7),
        (0, 1, 5), (0, 5, 4), (1, 2, 6), (1, 6, 5),
        (2, 3, 7), (2, 7, 6), (3, 0, 4), (3, 4, 7),
    ]
    lines = ["solid feature_fixture"]
    for x0, y0, z0, x1, y1, z1 in boxes:
        vertices = [
            (x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
            (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1),
        ]
        for triangle in triangles:
            lines += ["facet normal 0 0 0", "outer loop"]
            lines += ["vertex {} {} {}".format(*vertices[i]) for i in triangle]
            lines += ["endloop", "endfacet"]
    path.write_text("\n".join(lines + ["endsolid feature_fixture", ""]), encoding="ascii")


class FeatureTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="contour-features-")
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name).resolve()
        self.model = self.directory / "input.stl"
        write_boxes(self.model, [(20, 20, 0, 36, 30, 4)])
        self.runs = 0

    def slice(self, config):
        self.runs += 1
        profile = self.directory / "profile.ini"
        output = self.directory / f"output-{self.runs}.gcode"
        settings = {
            "layer_height": "0.2", "initial_layer_print_height": "0.2",
            "brim_type": "no_brim", "skirt_loops": "0",
        }
        for line in config.splitlines():
            key, value = line.split("=", 1)
            settings[key.strip()] = value.strip()
        profile.write_text("".join(f"{key} = {value}\n" for key, value in settings.items()),
                           encoding="ascii")
        if USE_LIBRARY:
            diagnostic = ctypes.create_string_buffer(4096)
            status = NATIVE_SLICE(
                os.fsencode(self.model), os.fsencode(output), os.fsencode(profile),
                diagnostic, len(diagnostic))
            self.assertEqual(status, 0, diagnostic.value.decode(errors="replace"))
            self.assertEqual(diagnostic.value, b"")
        else:
            environment = os.environ.copy()
            environment.pop("DISPLAY", None)
            environment.pop("WAYLAND_DISPLAY", None)
            result = subprocess.run(
                [str(SLICER), str(self.model), str(output), str(profile)],
                capture_output=True, text=True, env=environment,
                timeout=float(os.environ.get("CONTOUR_FEATURE_SLICE_TIMEOUT", "60")))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return self.deposition(output.read_text(encoding="utf-8"))

    def deposition(self, gcode):
        position = dict.fromkeys("XYZE", 0.0)
        relative_e = False
        role = ""
        moves = []
        for raw in gcode.splitlines():
            if raw.startswith("; FEATURE: "):
                role = raw.removeprefix("; FEATURE: ")
            command = raw.partition(";")[0].split()
            if not command:
                continue
            if command[0] in ("M82", "M83"):
                relative_e = command[0] == "M83"
            if command[0] not in ("G0", "G1", "G92"):
                continue
            values = {token[0]: float(token[1:]) for token in command[1:]}
            self.assertTrue(all(math.isfinite(value) for value in values.values()), raw)
            if command[0] == "G92":
                position.update({key: value for key, value in values.items() if key in position})
                continue
            destination = {**position, **{key: value for key, value in values.items()
                                         if key in position}}
            extrusion = (values.get("E", 0) if relative_e
                         else destination["E"] - position["E"])
            if relative_e:
                destination["E"] = position["E"] + extrusion
            if extrusion > 0 and math.hypot(
                    destination["X"] - position["X"],
                    destination["Y"] - position["Y"]) > 0:
                start = tuple(position[axis] for axis in "XYZ")
                end = tuple(destination[axis] for axis in "XYZ")
                for point in (start, end):
                    self.assertTrue(0 <= point[0] <= 200, raw)
                    self.assertTrue(0 <= point[1] <= 200, raw)
                    self.assertTrue(0 < point[2] <= 4.00001, raw)
                moves.append(Move(role, start, end, extrusion))
            position = destination
        self.assertTrue(moves, "No physical extrusion was emitted")
        self.assertAlmostEqual(max(move.end[2] for move in moves), 4, places=4)
        return moves

    def test_normal_support_deposits_beneath_overhang(self):
        # Two closed shells meet at Z=3: a narrow stem and a wide overhanging cap.
        write_boxes(self.model, [
            (26, 20, 0, 30, 30, 3), (20, 20, 3, 36, 30, 4),
        ])
        unsupported = self.slice("enable_support = 0\n")
        supported = self.slice(
            "enable_support = 1\nsupport_type = normal(auto)\n"
            "support_on_build_plate_only = 1\nsupport_top_z_distance = 0.2\n")
        self.assertFalse(any(move.role.startswith("Support") for move in unsupported))
        support = [move for move in supported if move.role.startswith("Support")]
        self.assertTrue(support)
        self.assertLessEqual(min(move.end[2] for move in support), 0.2)
        self.assertGreater(max(move.end[2] for move in support), 2)
        self.assertLessEqual(max(move.end[2] for move in support), 2.8 + 1e-5)
        for side in (lambda x: x < 25.5, lambda x: x > 30.5):
            self.assertFalse(any(
                side((move.start[0] + move.end[0]) / 2)
                and move.end[2] < 2.8 for move in unsupported))
            self.assertTrue(any(
                side((move.start[0] + move.end[0]) / 2)
                and move.end[2] < 2.8 for move in support))
        self.assertGreater(sum(move.extrusion for move in supported),
                           sum(move.extrusion for move in unsupported))

    def test_outer_brim_expands_only_first_layer_footprint(self):
        plain = self.slice("")
        brimmed = self.slice("brim_type = outer_only\nbrim_width = 3\n")
        self.assertFalse(any(move.role == "Brim" for move in plain))
        brim = [move for move in brimmed if move.role == "Brim"]
        self.assertTrue(brim)
        self.assertTrue(all(abs(move.end[2] - 0.2) < 1e-5 for move in brim))
        points = [point for move in brim for point in (move.start, move.end)]
        for axis, lower, upper in ((0, 20, 36), (1, 20, 30)):
            self.assertTrue(all(
                lower <= point[axis] <= upper
                for move in plain for point in (move.start, move.end)))
            self.assertLess(min(point[axis] for point in points), lower - 2)
            self.assertGreater(max(point[axis] for point in points), upper + 2)
        plain_upper = [move for move in plain if move.end[2] > 0.2]
        brimmed_upper = [move for move in brimmed if move.end[2] > 0.2]
        self.assertEqual({move.end[2] for move in plain_upper},
                         {move.end[2] for move in brimmed_upper})
        for axis in (0, 1):
            plain_coordinates = [point[axis] for move in plain_upper
                                 for point in (move.start, move.end)]
            brimmed_coordinates = [point[axis] for move in brimmed_upper
                                   for point in (move.start, move.end)]
            self.assertEqual(min(plain_coordinates), min(brimmed_coordinates))
            self.assertEqual(max(plain_coordinates), max(brimmed_coordinates))
        self.assertGreater(sum(move.extrusion for move in brimmed),
                           sum(move.extrusion for move in plain))

    def check_infill(self, pattern):
        profile = (
            f"sparse_infill_pattern = {pattern}\ntop_shell_layers = 0\n"
            "bottom_shell_layers = 0\n")
        hollow = self.slice(profile + "sparse_infill_density = 0%\n")
        self.assertFalse(any(move.role == "Sparse infill" for move in hollow))

        def crosses_core(move):
            return (22 < (move.start[0] + move.end[0]) / 2 < 34
                    and 22 < (move.start[1] + move.end[1]) / 2 < 28)

        self.assertFalse(any(crosses_core(move) for move in hollow))
        filled = self.slice(profile + "sparse_infill_density = 25%\n")
        infill = [move for move in filled if move.role == "Sparse infill"]
        self.assertTrue(infill)
        self.assertTrue(any(crosses_core(move) for move in infill))
        self.assertEqual({round(move.end[2], 4) for move in infill},
                         {round(layer * 0.2, 4) for layer in range(1, 21)})
        for move in infill:
            for x, y, _ in (move.start, move.end):
                self.assertTrue(20 < x < 36)
                self.assertTrue(20 < y < 30)
        self.assertGreater(sum(move.extrusion for move in filled),
                           sum(move.extrusion for move in hollow))
        return infill

    def test_rectilinear_infill_contains_long_diagonal_deposition(self):
        infill = self.check_infill("zig-zag")
        diagonals = [move for move in infill
                     if math.dist(move.start, move.end) > 3
                     and abs(abs(move.end[0] - move.start[0])
                             - abs(move.end[1] - move.start[1])) < 0.01]
        self.assertGreater(len(diagonals), 20)
        self.assertTrue(any((move.end[0] - move.start[0])
                            * (move.end[1] - move.start[1]) > 0 for move in diagonals))
        self.assertTrue(any((move.end[0] - move.start[0])
                            * (move.end[1] - move.start[1]) < 0 for move in diagonals))

    def test_gyroid_infill_has_curved_paths_not_only_straight_hatching(self):
        infill = self.check_infill("gyroid")
        directions = {
            int((math.degrees(math.atan2(move.end[1] - move.start[1],
                                        move.end[0] - move.start[0])) % 180) / 15)
            for move in infill if math.dist(move.start, move.end) > 0.2
        }
        self.assertGreaterEqual(len(directions), 8)

    def test_spiral_vase_rises_continuously_instead_of_planar_layers(self):
        profile = (
            "wall_loops = 1\nsparse_infill_density = 0%\n"
            "top_shell_layers = 0\nbottom_shell_layers = 2\n")
        planar = self.slice(profile + "spiral_mode = 0\n")
        spiral = self.slice(profile + "spiral_mode = 1\n")
        upper_planar = [move for move in planar if move.start[2] > 1]
        upper_spiral = [move for move in spiral if move.start[2] > 1]
        self.assertTrue(upper_planar)
        self.assertTrue(upper_spiral)
        self.assertTrue(all(move.end[2] == move.start[2] for move in upper_planar))
        for move in upper_spiral:
            if move.start[2] < 4:
                self.assertGreater(move.end[2], move.start[2])
            else:
                # The final rim is finished at model height, without another rise.
                self.assertEqual(move.end[2], 4)
            self.assertLessEqual(move.end[2] - move.start[2], 0.2)
            self.assertEqual(move.role, "Outer wall")
        self.assertGreater(len({move.end[2] for move in upper_spiral}), 40)
        for previous, current in zip(upper_spiral, upper_spiral[1:]):
            self.assertEqual(previous.end, current.start)


if __name__ == "__main__":
    unittest.main()
