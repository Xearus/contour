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
Motion = namedtuple("Motion", "role start end extrusion feed")


class GCodeResult(list):
    def __init__(self, moves, motions):
        super().__init__(moves)
        self.motions = motions

    @property
    def travels(self):
        return [motion for motion in self.motions
                if math.dist(motion.start, motion.end) > 1e-7
                and motion.extrusion == 0]

    @property
    def retractions(self):
        return [motion for motion in self.motions if motion.extrusion < 0]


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


def write_prism(path, polygon, triangles, height=4):
    lines = ["solid feature_fixture"]

    def facet(a, b, c):
        lines.extend(["facet normal 0 0 0", "outer loop"])
        lines.extend("vertex {} {} {}".format(*point) for point in (a, b, c))
        lines.extend(["endloop", "endfacet"])

    bottom = [(x, y, 0) for x, y in polygon]
    top = [(x, y, height) for x, y in polygon]
    for triangle in triangles:
        facet(*(bottom[index] for index in triangle))
        facet(*(top[index] for index in reversed(triangle)))
    for index in range(len(polygon)):
        following = (index + 1) % len(polygon)
        facet(bottom[index], top[index], top[following])
        facet(bottom[index], top[following], bottom[following])
    path.write_text(
        "\n".join(lines + ["endsolid feature_fixture", ""]), encoding="ascii")


def write_ring(path, outer, hole, height=4, islands=()):
    x0, y0, x1, y1 = outer
    hx0, hy0, hx1, hy1 = hole
    outer_xy = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    hole_xy = [(hx0, hy0), (hx1, hy0), (hx1, hy1), (hx0, hy1)]
    lines = ["solid feature_fixture"]

    def facet(a, b, c):
        lines.extend(["facet normal 0 0 0", "outer loop"])
        lines.extend("vertex {} {} {}".format(*point) for point in (a, b, c))
        lines.extend(["endloop", "endfacet"])

    bottom_outer = [(x, y, 0) for x, y in outer_xy]
    top_outer = [(x, y, height) for x, y in outer_xy]
    bottom_hole = [(x, y, 0) for x, y in hole_xy]
    top_hole = [(x, y, height) for x, y in hole_xy]
    for index in range(4):
        following = (index + 1) % 4
        facet(bottom_outer[index], bottom_outer[following], bottom_hole[following])
        facet(bottom_outer[index], bottom_hole[following], bottom_hole[index])
        facet(top_outer[index], top_hole[index], top_hole[following])
        facet(top_outer[index], top_hole[following], top_outer[following])
        facet(bottom_outer[index], top_outer[index], top_outer[following])
        facet(bottom_outer[index], top_outer[following], bottom_outer[following])
        facet(bottom_hole[index], bottom_hole[following], top_hole[following])
        facet(bottom_hole[index], top_hole[following], top_hole[index])

    # Add complete, disjoint shells for islands inside nested voids.
    if islands:
        box_lines = []
        island_path = path.with_name(path.stem + "-islands.stl")
        write_boxes(island_path, [(x0, y0, 0, x1, y1, height)
                                   for x0, y0, x1, y1 in islands])
        box_lines = island_path.read_text(encoding="ascii").splitlines()[1:-1]
        island_path.unlink()
        lines.extend(box_lines)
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
        feed = 0.0
        role = ""
        moves = []
        motions = []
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
            feed = values.get("F", feed)
            destination = {**position, **{key: value for key, value in values.items()
                                         if key in position}}
            extrusion = (values.get("E", 0) if relative_e
                         else destination["E"] - position["E"])
            if relative_e:
                destination["E"] = position["E"] + extrusion
            start = tuple(position[axis] for axis in "XYZ")
            end = tuple(destination[axis] for axis in "XYZ")
            motion = Motion(role, start, end, extrusion, feed)
            if start != end or extrusion != 0:
                motions.append(motion)
            if extrusion > 0 and math.dist(start, end) > 0:
                for point in (start, end):
                    self.assertTrue(0 <= point[0] <= 200, raw)
                    self.assertTrue(0 <= point[1] <= 200, raw)
                    self.assertTrue(0 < point[2] <= 4.00001, raw)
                moves.append(Move(role, start, end, extrusion))
            position = destination
        self.assertTrue(moves, "No physical extrusion was emitted")
        self.assertAlmostEqual(max(move.end[2] for move in moves), 4, places=4)
        return GCodeResult(moves, motions)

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

    def test_support_interface_adds_dense_deposition_under_overhang(self):
        write_boxes(self.model, [
            (26, 20, 0, 30, 30, 3), (20, 20, 3, 36, 30, 4),
        ])
        common = (
            "enable_support = 1\nsupport_type = normal(auto)\n"
            "support_on_build_plate_only = 1\nsupport_top_z_distance = 0.2\n"
            "support_interface_pattern = auto\n")
        disabled = self.slice(common + "support_interface_top_layers = 0\n")
        enabled = self.slice(common + "support_interface_top_layers = 2\n")
        self.assertFalse(any(move.role == "Support interface" for move in disabled))
        interface = [move for move in enabled if move.role == "Support interface"]
        self.assertTrue(interface)
        self.assertTrue(all(2 < move.end[2] <= 2.80001 for move in interface))
        self.assertTrue(all(move.extrusion > 0 for move in interface))
        for side in (lambda x: 20 <= x < 25.5, lambda x: 30.5 < x <= 36):
            self.assertTrue(any(
                side((move.start[0] + move.end[0]) / 2)
                and 20 <= (move.start[1] + move.end[1]) / 2 <= 30
                for move in interface))
        self.assertGreater(sum(move.extrusion for move in enabled),
                           sum(move.extrusion for move in disabled))

    def test_tree_support_deposits_beneath_overhang_only_when_enabled(self):
        write_boxes(self.model, [
            (26, 20, 0, 30, 30, 3), (20, 20, 3, 36, 30, 4),
        ])
        unsupported = self.slice("enable_support = 0\n")
        supported = self.slice(
            "enable_support = 1\nsupport_type = tree(auto)\n"
            "support_style = tree_organic\nsupport_on_build_plate_only = 1\n"
            "support_top_z_distance = 0.2\n")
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
        self.assertTrue(any(
            math.hypot(move.end[0] - move.start[0],
                       move.end[1] - move.start[1]) > 0.5 for move in support))

    def test_inner_brim_is_inside_through_hole_on_first_layer_only(self):
        write_ring(self.model, (20, 20, 40, 40), (26, 26, 34, 34))
        plain = self.slice("")
        brimmed = self.slice("brim_type = inner_only\nbrim_width = 2\n")
        self.assertFalse(any(move.role == "Brim" for move in plain))
        brim = [move for move in brimmed if move.role == "Brim"]
        self.assertTrue(brim)
        self.assertTrue(all(abs(move.end[2] - 0.2) < 1e-5 for move in brim))
        for move in brim:
            for x, y, _ in (move.start, move.end):
                self.assertTrue(26 <= x <= 34)
                self.assertTrue(26 <= y <= 34)
        self.assertTrue(any(
            (move.start[0] + move.end[0]) / 2 < 28
            for move in brim))
        self.assertTrue(any(
            (move.start[0] + move.end[0]) / 2 > 32
            for move in brim))
        upper_plain = [move for move in plain if move.end[2] > 0.2]
        upper_brimmed = [move for move in brimmed if move.end[2] > 0.2]
        self.assertEqual({round(move.end[2], 4) for move in upper_plain},
                         {round(move.end[2], 4) for move in upper_brimmed})
        for moves in (upper_plain, upper_brimmed):
            for axis in (0, 1):
                values = [point[axis] for move in moves
                          for point in (move.start, move.end)]
                self.assertAlmostEqual(min(values), 20, delta=1)
                self.assertAlmostEqual(max(values), 40, delta=1)
            for move in moves:
                for x, y, _ in (move.start, move.end):
                    self.assertFalse(26 < x < 34 and 26 < y < 34)
        self.assertGreater(sum(move.extrusion for move in brimmed),
                           sum(move.extrusion for move in plain))

    def test_two_skirt_loops_expand_footprint_for_requested_layers(self):
        plain = self.slice("skirt_loops = 0\nskirt_height = 2\n")
        skirted = self.slice(
            "skirt_loops = 2\nskirt_height = 2\nskirt_distance = 2\n")
        self.assertFalse(any(move.role == "Skirt" for move in plain))
        skirt = [move for move in skirted if move.role == "Skirt"]
        self.assertTrue(skirt)
        self.assertEqual({round(move.end[2], 4) for move in skirt}, {0.2, 0.4})
        points = [point for move in skirt for point in (move.start, move.end)]
        self.assertLess(min(point[0] for point in points), 18)
        self.assertGreater(max(point[0] for point in points), 38)
        self.assertLess(min(point[1] for point in points), 18)
        self.assertGreater(max(point[1] for point in points), 32)
        for move in skirt:
            self.assertTrue(
                all(not (20 <= point[0] <= 36 and 20 <= point[1] <= 30)
                    for point in (move.start, move.end)))
        self.assertGreater(sum(move.extrusion for move in skirted),
                           sum(move.extrusion for move in plain))

    def test_disconnected_islands_keep_independent_deposition_and_gap(self):
        write_boxes(self.model, [
            (20, 20, 0, 28, 30, 4), (34, 20, 0, 42, 30, 4),
        ])
        moves = self.slice("")
        for layer in (0.2, 2.0, 4.0):
            layer_moves = [move for move in moves
                           if abs(move.end[2] - layer) < 1e-5]
            self.assertTrue(any(move.start[0] < 28 and move.end[0] < 28
                                for move in layer_moves))
            self.assertTrue(any(move.start[0] > 34 and move.end[0] > 34
                                for move in layer_moves))
        for move in moves:
            self.assertFalse(
                min(move.start[0], move.end[0]) < 28
                and max(move.start[0], move.end[0]) > 34,
                "A deposited segment crossed the island gap")
            for x, _, _ in (move.start, move.end):
                self.assertFalse(28 < x < 34, "Deposition entered the island gap")

    def test_ring_and_nested_island_preserve_every_void_and_shell(self):
        write_ring(
            self.model, (18, 18, 42, 42), (24, 24, 36, 36),
            islands=((28, 28, 32, 32),))
        moves = self.slice(
            "wall_loops = 2\nsparse_infill_density = 0%\n"
            "top_shell_layers = 0\nbottom_shell_layers = 0\n")
        upper = [move for move in moves if move.end[2] > 0.2]
        self.assertTrue(upper)
        for move in upper:
            midpoint = ((move.start[0] + move.end[0]) / 2,
                        (move.start[1] + move.end[1]) / 2)
            in_outer = 18 <= midpoint[0] <= 42 and 18 <= midpoint[1] <= 42
            in_hole = 24 < midpoint[0] < 36 and 24 < midpoint[1] < 36
            in_island = 28 <= midpoint[0] <= 32 and 28 <= midpoint[1] <= 32
            self.assertTrue(in_outer and (not in_hole or in_island))
            distance = math.dist(move.start, move.end)
            for step in range(math.ceil(distance * 10) + 1):
                fraction = step / max(1, math.ceil(distance * 10))
                x = move.start[0] + fraction * (move.end[0] - move.start[0])
                y = move.start[1] + fraction * (move.end[1] - move.start[1])
                in_hole = 24 < x < 36 and 24 < y < 36
                in_island = 28 <= x <= 32 and 28 <= y <= 32
                self.assertFalse(in_hole and not in_island)
        self.assertTrue(any(
            18 <= (move.start[0] + move.end[0]) / 2 <= 24
            or 36 <= (move.start[0] + move.end[0]) / 2 <= 42
            for move in upper))
        self.assertTrue(any(
            28 <= (move.start[0] + move.end[0]) / 2 <= 32
            and 28 <= (move.start[1] + move.end[1]) / 2 <= 32
            for move in upper))
        for layer in {move.end[2] for move in upper}:
            layer_moves = [move for move in upper if move.end[2] == layer]
            self.assertFalse(any(
                min(move.start[0], move.end[0]) < 24
                and max(move.start[0], move.end[0]) > 28
                and 24 < (move.start[1] + move.end[1]) / 2 < 36
                for move in layer_moves))

    def test_ironing_adds_positive_final_height_paths_only_when_enabled(self):
        plain = self.slice("ironing_type = no ironing\n")
        ironed = self.slice(
            "ironing_type = topmost\nironing_flow = 10%\n"
            "ironing_spacing = 0.15\nironing_inset = 0.5\n")
        self.assertFalse(any(move.role == "Ironing" for move in plain))
        ironing = [move for move in ironed if move.role == "Ironing"]
        self.assertTrue(ironing)
        self.assertTrue(all(move.extrusion > 0 for move in ironing))
        self.assertTrue(all(abs(move.end[2] - 4) < 1e-5 for move in ironing))
        self.assertTrue(all(
            20.4 <= point[0] <= 35.6 and 20.4 <= point[1] <= 29.6
            for move in ironing for point in (move.start, move.end)))
        self.assertGreater(len({round(move.start[1], 3) for move in ironing}), 5)
        self.assertGreater(sum(move.extrusion for move in ironed),
                           sum(move.extrusion for move in plain))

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

    def test_bridge_deposit_spans_deck_gap_at_first_unsupported_layer(self):
        write_boxes(self.model, [
            (20, 20, 0, 23, 30, 3), (31, 20, 0, 34, 30, 3),
            (20, 20, 3, 34, 30, 4),
        ])
        moves = self.slice("enable_support = 0\n")
        bridge = [move for move in moves if move.role == "Bridge"]
        spanning = [
            move for move in bridge
            if min(move.start[0], move.end[0]) < 23.5
            and max(move.start[0], move.end[0]) > 30.5
        ]
        self.assertTrue(spanning)
        self.assertTrue(all(abs(move.end[2] - 3.2) < 1e-5 for move in spanning))
        self.assertTrue(all(
            20 <= point[1] <= 30
            for move in spanning for point in (move.start, move.end)))
        self.assertTrue(all(math.dist(move.start, move.end) > 6
                            for move in spanning))
        self.assertTrue(all(move.extrusion > 0 for move in spanning))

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

    def test_support_interface_patterns_change_deposited_geometry(self):
        write_boxes(self.model, [
            (26, 20, 0, 30, 30, 3), (20, 20, 3, 36, 30, 4),
        ])
        common = (
            "enable_support = 1\nsupport_type = normal(auto)\n"
            "support_on_build_plate_only = 1\nsupport_top_z_distance = 0.2\n"
            "support_interface_top_layers = 2\n")
        disabled = self.slice(
            "enable_support = 1\nsupport_type = normal(auto)\n"
            "support_on_build_plate_only = 1\nsupport_top_z_distance = 0.2\n"
            "support_interface_top_layers = 0\n")
        rectilinear = self.slice(
            common + "support_interface_pattern = rectilinear\n")
        concentric = self.slice(
            common + "support_interface_pattern = concentric\n")

        def interfaces(moves):
            return [move for move in moves if move.role == "Support interface"]

        self.assertFalse(interfaces(disabled))
        rectilinear_interface = interfaces(rectilinear)
        concentric_interface = interfaces(concentric)
        self.assertTrue(rectilinear_interface)
        self.assertTrue(concentric_interface)
        for selected in (rectilinear_interface, concentric_interface):
            self.assertTrue(all(2 < move.end[2] <= 2.80001 for move in selected))
            self.assertTrue(any(
                (move.start[0] + move.end[0]) / 2 < 25.5
                for move in selected))
            self.assertTrue(any(
                (move.start[0] + move.end[0]) / 2 > 30.5
                for move in selected))

        def long_path_lengths(moves):
            return {
                round(math.dist(move.start, move.end), 1)
                for move in moves
                if math.dist(move.start, move.end) > 1
            }

        # Rectilinear interfaces repeat one span across each footprint. The
        # concentric offsets yield a ladder of progressively sized spans.
        rectilinear_lengths = long_path_lengths(rectilinear_interface)
        concentric_lengths = long_path_lengths(concentric_interface)
        self.assertLessEqual(len(rectilinear_lengths), 3)
        self.assertGreaterEqual(len(concentric_lengths), 6)
        self.assertGreater(len(concentric_lengths), len(rectilinear_lengths))

    def test_support_base_patterns_change_actual_footprint_paths(self):
        write_boxes(self.model, [
            (26, 20, 0, 30, 30, 3), (20, 20, 3, 36, 30, 4),
        ])
        common = (
            "enable_support = 1\nsupport_type = normal(auto)\n"
            "support_on_build_plate_only = 1\nsupport_top_z_distance = 0.2\n"
            "support_interface_top_layers = 0\n"
            "support_base_pattern_spacing = 1\n")
        disabled = self.slice("enable_support = 0\n")
        rectilinear = self.slice(
            common + "support_base_pattern = rectilinear\n")
        honeycomb = self.slice(
            common + "support_base_pattern = honeycomb\n")

        def support_base(moves):
            return [move for move in moves
                    if move.role == "Support" and move.end[2] <= 2.60001]

        self.assertFalse(any(move.role.startswith("Support") for move in disabled))
        rectilinear_base = support_base(rectilinear)
        honeycomb_base = support_base(honeycomb)
        self.assertTrue(rectilinear_base)
        self.assertTrue(honeycomb_base)
        for selected in (rectilinear_base, honeycomb_base):
            for side in (lambda x: x < 25.5, lambda x: x > 30.5):
                self.assertTrue(any(
                    side((move.start[0] + move.end[0]) / 2)
                    and 20 <= (move.start[1] + move.end[1]) / 2 <= 30
                    for move in selected))
            self.assertTrue(any(move.extrusion > 0 for move in selected))

        rectilinear_diagonals = [
            move for move in rectilinear_base
            if math.dist(move.start, move.end) > 0.5
            and abs(move.end[0] - move.start[0]) > 0.1
            and abs(move.end[1] - move.start[1]) > 0.1
        ]
        honeycomb_diagonals = [
            move for move in honeycomb_base
            if math.dist(move.start, move.end) > 0.3
            and abs(move.end[0] - move.start[0]) > 0.1
            and abs(move.end[1] - move.start[1]) > 0.1
        ]
        self.assertFalse(rectilinear_diagonals)
        self.assertGreater(len(honeycomb_diagonals), 10)
        angles = {
            round(min(angle, 180 - angle), 1)
            for move in honeycomb_diagonals
            for angle in (
                math.degrees(math.atan2(
                    abs(move.end[1] - move.start[1]),
                    abs(move.end[0] - move.start[0]))),
            )
        }
        self.assertTrue(any(45 < angle < 75 for angle in angles))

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

    def test_concentric_infill_adds_nested_axis_aligned_positive_paths(self):
        infill = self.check_infill("concentric")
        long_paths = [move for move in infill
                      if math.dist(move.start, move.end) > 0.5]
        self.assertTrue(long_paths)
        for move in long_paths:
            dx = abs(move.end[0] - move.start[0])
            dy = abs(move.end[1] - move.start[1])
            self.assertLessEqual(min(dx, dy), 1e-5)
        self.assertTrue(any(move.end[0] - move.start[0] != 0
                            for move in long_paths))
        self.assertTrue(any(move.end[1] - move.start[1] != 0
                            for move in long_paths))

    def test_triangular_infill_adds_three_diagonal_families(self):
        infill = self.check_infill("triangles")
        diagonal_angles = [
            math.degrees(math.atan2(move.end[1] - move.start[1],
                                    move.end[0] - move.start[0])) % 180
            for move in infill if math.dist(move.start, move.end) > 0.5
        ]
        for expected in (45, 105, 165):
            self.assertTrue(any(abs(angle - expected) < 0.1
                                for angle in diagonal_angles))
            self.assertGreater(sum(abs(angle - expected) < 0.1
                                  for angle in diagonal_angles), 20)

    def test_grid_and_cubic_infill_add_distinct_positive_path_geometry(self):
        grid = self.check_infill("grid")
        cubic = self.check_infill("cubic")

        grid_long = [move for move in grid
                     if math.dist(move.start, move.end) > 0.5]
        cubic_long = [move for move in cubic
                      if math.dist(move.start, move.end) > 0.5]
        self.assertTrue(grid_long)
        self.assertTrue(cubic_long)

        def angles(moves):
            return [
                math.degrees(math.atan2(
                    move.end[1] - move.start[1],
                    move.end[0] - move.start[0])) % 180
                for move in moves
            ]

        grid_angles = angles(grid_long)
        cubic_angles = angles(cubic_long)
        for expected in (45, 135):
            self.assertGreater(
                sum(abs(angle - expected) < 0.1 for angle in grid_angles), 20)
        for expected in (45, 105, 165):
            self.assertGreater(
                sum(abs(angle - expected) < 0.1 for angle in cubic_angles), 20)
        self.assertLess(
            sum(abs(angle - 105) < 0.1 for angle in grid_angles), 5)
        self.assertLess(
            sum(abs(angle - 135) < 0.1 for angle in cubic_angles), 5)

    def test_gyroid_infill_has_curved_paths_not_only_straight_hatching(self):
        infill = self.check_infill("gyroid")
        directions = {
            int((math.degrees(math.atan2(move.end[1] - move.start[1],
                                        move.end[0] - move.start[0])) % 180) / 15)
            for move in infill if math.dist(move.start, move.end) > 0.2
        }
        self.assertGreaterEqual(len(directions), 8)

    def test_adaptive_cubic_infill_deposits_cubic_geometry_only_when_enabled(self):
        infill = self.check_infill("adaptivecubic")
        long_paths = [
            move for move in infill if math.dist(move.start, move.end) > 0.5
        ]
        self.assertTrue(all(move.extrusion > 0 for move in long_paths))
        angles = [
            math.degrees(math.atan2(
                move.end[1] - move.start[1],
                move.end[0] - move.start[0])) % 180
            for move in long_paths
        ]
        for expected in (0, 60, 90, 120):
            count = sum(abs(angle - expected) < 0.1 for angle in angles)
            self.assertGreater(count, 20, f"Missing adaptive cubic family {expected}")
        for layer in (0.2, 1.0, 2.0, 3.0, 4.0):
            layer_angles = {
                round(math.degrees(math.atan2(
                    move.end[1] - move.start[1],
                    move.end[0] - move.start[0])) % 180)
                for move in infill
                if abs(move.end[2] - layer) < 1e-5
                and math.dist(move.start, move.end) > 0.5
            }
            self.assertTrue({0, 60, 90, 120}.issubset(layer_angles))

    def test_lightning_infill_grows_support_trunks_and_branches_from_zero(self):
        infill = self.check_infill("lightning")
        lower = [move for move in infill if move.end[2] <= 1.00001]
        upper = [move for move in infill if move.end[2] >= 3.20001]
        self.assertTrue(all(move.extrusion > 0 for move in infill))

        # Lightning must deposit connected load-bearing trunks and then fork
        # them into upper branches, rather than merely assigning a role.
        trunks = [move for move in lower
                  if math.dist(move.start, move.end) > 4]
        self.assertTrue(trunks)
        upper_branching = []
        for candidate in {
                (round(point[0], 6), round(point[1], 6))
                for move in upper for point in (move.start, move.end)}:
            incident = [
                move for move in upper
                if min(math.dist(candidate, move.start[:2]),
                       math.dist(candidate, move.end[:2])) <= 0.25
            ]
            incident_directions = {
                int((math.degrees(math.atan2(
                    move.end[1] - move.start[1],
                    move.end[0] - move.start[0])) % 180) / 20)
                for move in incident
            }
            if len(incident) >= 3 and len(incident_directions) >= 3:
                upper_branching.append(candidate)
        self.assertGreater(len(upper_branching), 5)
        self.assertGreater(sum(math.dist(move.start, move.end) for move in upper),
                           2 * sum(math.dist(move.start, move.end) for move in lower))
        self.assertGreater(max(point[1] for move in upper
                               for point in (move.start, move.end)),
                           max(point[1] for move in lower
                               for point in (move.start, move.end)) + 2)

    def test_honeycomb_infill_deposits_hexagon_edges_only_when_enabled(self):
        infill = self.check_infill("honeycomb")
        long_paths = [
            move for move in infill if math.dist(move.start, move.end) > 0.5
        ]
        self.assertTrue(all(move.extrusion > 0 for move in long_paths))
        angles = [
            math.degrees(math.atan2(
                move.end[1] - move.start[1],
                move.end[0] - move.start[0])) % 180
            for move in long_paths
        ]
        for expected in (15, 75, 135):
            self.assertGreater(
                sum(abs(angle - expected) < 0.2 for angle in angles), 100)

    def test_shell_layers_add_first_and_last_horizontal_deposition(self):
        common = (
            "sparse_infill_density = 0%\n"
            "bottom_shell_thickness = 0\ntop_shell_thickness = 0\n")
        hollow = self.slice(
            common + "bottom_shell_layers = 0\ntop_shell_layers = 0\n")
        shelled = self.slice(
            common + "bottom_shell_layers = 2\ntop_shell_layers = 2\n")
        for height in (0.2, 4.0):
            hollow_core = [
                move for move in hollow if abs(move.end[2] - height) < 1e-5
                and 22 < (move.start[0] + move.end[0]) / 2 < 34
                and 22 < (move.start[1] + move.end[1]) / 2 < 28
            ]
            shelled_core = [
                move for move in shelled if abs(move.end[2] - height) < 1e-5
                and 22 < (move.start[0] + move.end[0]) / 2 < 34
                and 22 < (move.start[1] + move.end[1]) / 2 < 28
            ]
            self.assertFalse(hollow_core)
            self.assertTrue(shelled_core)
            self.assertTrue(all(move.extrusion > 0 for move in shelled_core))
        self.assertGreater(sum(move.extrusion for move in shelled),
                           sum(move.extrusion for move in hollow))

    def test_positive_elephant_foot_compensation_only_shrinks_first_layer(self):
        plain = self.slice("elefant_foot_compensation = 0\n")
        compensated = self.slice("elefant_foot_compensation = 0.3\n")
        for moves, expected_x, expected_y in (
                (plain, (20.2, 35.8), (20.2, 29.8)),
                (compensated, (20.5, 35.5), (20.5, 29.5))):
            points = [
                point for move in moves if abs(move.end[2] - 0.2) < 1e-5
                for point in (move.start, move.end)
            ]
            self.assertAlmostEqual(min(point[0] for point in points),
                                   expected_x[0], places=4)
            self.assertAlmostEqual(max(point[0] for point in points),
                                   expected_x[1], places=4)
            self.assertAlmostEqual(min(point[1] for point in points),
                                   expected_y[0], places=4)
            self.assertAlmostEqual(max(point[1] for point in points),
                                   expected_y[1], places=4)
        for moves in (plain, compensated):
            upper = [
                point for move in moves if move.end[2] > 0.2
                for point in (move.start, move.end)
            ]
            self.assertAlmostEqual(min(point[0] for point in upper), 20.2,
                                   places=4)
            self.assertAlmostEqual(max(point[0] for point in upper), 35.8,
                                   places=4)
            self.assertAlmostEqual(min(point[1] for point in upper), 20.2,
                                   places=4)
            self.assertAlmostEqual(max(point[1] for point in upper), 29.8,
                                   places=4)
        self.assertLess(sum(move.extrusion for move in compensated),
                        sum(move.extrusion for move in plain))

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

    def test_seam_positions_control_outer_wall_start_and_positive_travel(self):
        write_prism(
            self.model,
            [(20, 20), (36, 20), (36, 26), (28, 26), (28, 32), (20, 32)],
            [(0, 1, 2), (0, 2, 3), (0, 3, 4), (0, 4, 5)])
        common = (
            "wall_loops = 1\nsparse_infill_density = 0%\n"
            "top_shell_layers = 0\nbottom_shell_layers = 0\n")
        nearest = self.slice(common + "seam_position = nearest\n")
        back = self.slice(common + "seam_position = back\n")
        aligned = self.slice(common + "seam_position = aligned\n")

        def outer_at(moves, layer):
            return [move for move in moves
                    if move.role == "Outer wall"
                    and abs(move.end[2] - layer) < 1e-5]

        for layer in (0.4, 1.0, 2.0, 4.0):
            nearest_outer = outer_at(nearest, layer)
            back_outer = outer_at(back, layer)
            aligned_outer = outer_at(aligned, layer)
            self.assertTrue(nearest_outer and back_outer and aligned_outer)
            self.assertTrue(
                27.7 <= nearest_outer[0].start[0] <= 28.0
                and 25.7 <= nearest_outer[0].start[1] <= 26.1)
            self.assertAlmostEqual(back_outer[0].start[0], 27.8, places=4)
            self.assertAlmostEqual(back_outer[0].start[1], 31.8, places=4)
            self.assertAlmostEqual(aligned_outer[0].start[0], 27.86, places=4)
            self.assertAlmostEqual(aligned_outer[0].start[1], 25.845, places=4)
            for selected in (nearest_outer, back_outer, aligned_outer):
                self.assertTrue(all(move.extrusion > 0 for move in selected))

        signatures = []
        for moves in (nearest, back, aligned):
            positive = [motion for motion in moves.motions
                        if motion.extrusion > 0
                        and math.dist(motion.start, motion.end) > 0]
            self.assertTrue(positive)
            self.assertTrue(all(motion.feed > 0 for motion in positive))
            self.assertTrue(all(math.dist(motion.start, motion.end) > 0
                                for motion in positive))
            self.assertTrue(moves.travels)
            self.assertTrue(all(motion.feed > 0 and motion.extrusion == 0
                                for motion in moves.travels))
            signatures.append({
                (round(motion.start[0], 3), round(motion.start[1], 3),
                 round(motion.end[0], 3), round(motion.end[1], 3),
                 round(motion.extrusion, 6))
                for motion in positive
            })
        self.assertNotEqual(signatures[0], signatures[1])
        self.assertNotEqual(signatures[0], signatures[2])
        self.assertNotEqual(signatures[1], signatures[2])

    def test_crossing_avoidance_detours_between_two_retracted_islands(self):
        write_boxes(self.model, [
            (20, 20, 0, 30, 28, 4), (36, 20, 0, 46, 28, 4),
        ])
        common = (
            "wall_loops = 2\nsparse_infill_density = 15%\n"
            "retraction_minimum_travel = 2\n"
            "travel_speed = 120\n")
        disabled = self.slice(
            common + "retraction_length = 1\nreduce_crossing_wall = 0\n"
            "max_travel_detour_distance = 1000\n")
        avoided = self.slice(
            common + "retraction_length = 1\nreduce_crossing_wall = 1\n"
            "max_travel_detour_distance = 1000\n")
        unretracted = self.slice(
            common + "retraction_length = 0\nreduce_crossing_wall = 1\n"
            "max_travel_detour_distance = 1000\n")

        def first_layer_routes(moves):
            return [
                motion for motion in moves.travels
                if abs(motion.end[2] - 0.4) < 1e-5
                and math.dist(motion.start, motion.end) > 1
            ]

        disabled_routes = first_layer_routes(disabled)
        avoided_routes = first_layer_routes(avoided)
        unretracted_routes = first_layer_routes(unretracted)
        self.assertTrue(any(
            motion.start[0] > 44 and motion.end[0] < 30
            and math.dist(motion.start, motion.end) > 12
            for motion in disabled_routes))
        self.assertTrue(any(
            36 <= motion.end[0] <= 37
            and motion.start[0] > 40 and motion.end[1] > 27
            for motion in avoided_routes))
        self.assertGreater(len(avoided.travels), len(disabled.travels))
        self.assertEqual(
            {(round(m.start[0], 3), round(m.start[1], 3),
              round(m.end[0], 3), round(m.end[1], 3))
             for m in avoided_routes},
            {(round(m.start[0], 3), round(m.start[1], 3),
              round(m.end[0], 3), round(m.end[1], 3))
             for m in unretracted_routes})

        for moves in (disabled, avoided):
            self.assertTrue(moves.retractions)
            self.assertTrue(all(motion.extrusion == -1
                                for motion in moves.retractions))
            self.assertTrue(all(motion.feed == 1800
                                for motion in moves.retractions))
            self.assertTrue(all(motion.extrusion == 0 and motion.feed == 7200
                                for motion in moves.travels))
            self.assertTrue(all(move.extrusion > 0 for move in moves))
        self.assertFalse(unretracted.retractions)
        self.assertTrue(all(motion.extrusion == 0 and motion.feed == 7200
                            for motion in unretracted.travels))
        self.assertTrue(all(move.extrusion > 0 for move in unretracted))
        self.assertAlmostEqual(
            sum(move.extrusion for move in disabled),
            sum(move.extrusion for move in avoided), delta=0.05)
        self.assertAlmostEqual(
            sum(move.extrusion for move in disabled),
            sum(move.extrusion for move in unretracted), delta=0.05)

    def test_short_layers_are_fed_slowly_only_with_cooling_control(self):
        write_boxes(self.model, [(24, 23, 0, 28, 27, 4)])
        common = (
            "wall_loops = 1\nsparse_infill_density = 0%\n"
            "top_shell_layers = 0\nbottom_shell_layers = 0\n"
            "outer_wall_speed = 60\ninner_wall_speed = 80\n"
            "slow_down_min_speed = 10\n")
        disabled = self.slice(
            common + "slow_down_for_layer_cooling = 0\n"
            "slow_down_layer_time = 20\n")
        cooled = self.slice(
            common + "slow_down_for_layer_cooling = 1\n"
            "slow_down_layer_time = 20\n")
        below_threshold = self.slice(
            common + "slow_down_for_layer_cooling = 1\n"
            "slow_down_layer_time = 0\n")

        def outer_upper(moves):
            return [
                motion for motion in moves.motions
                if motion.role == "Outer wall"
                and motion.extrusion > 0
                and motion.end[2] >= 0.4
            ]

        disabled_outer = outer_upper(disabled)
        cooled_outer = outer_upper(cooled)
        below_outer = outer_upper(below_threshold)
        for selected in (disabled_outer, cooled_outer, below_outer):
            self.assertTrue(selected)
            self.assertTrue(all(
                24.2 <= point[0] <= 27.8 and 23.2 <= point[1] <= 26.8
                for motion in selected for point in (motion.start, motion.end)))
            self.assertTrue(all(motion.extrusion > 0 for motion in selected))
        self.assertTrue(all(motion.feed >= 1680 for motion in disabled_outer))
        self.assertTrue(all(motion.feed == 600 for motion in cooled_outer))
        self.assertTrue(all(motion.feed >= 1680 for motion in below_outer))
        self.assertLess(max(motion.feed for motion in cooled_outer),
                        min(motion.feed for motion in disabled_outer))
        self.assertEqual(
            [(m.role, m.start, m.end) for m in disabled_outer],
            [(m.role, m.start, m.end) for m in below_outer])
        self.assertAlmostEqual(
            sum(motion.extrusion for motion in disabled_outer),
            sum(motion.extrusion for motion in cooled_outer), places=6)


if __name__ == "__main__":
    unittest.main()
