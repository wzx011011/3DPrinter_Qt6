"""Measure custom panel geometry using a procedural vehicle loft."""

from pathlib import Path
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts/cad/vehicle_fit"))

from details import Assembly
from measurements import Measurements, X
from panel_parts import Chart, build_panel_parts
from run import build, validate
from surface import M, Surface


HEAD = [(0.81, 0.57), (0.87, 0.76), (0.95, 0.72), (0.92, 0.49), (0.86, 0.45)]
TAIL = [(0.14, 0.72), (0.73, 0.75), (0.79, 0.87), (0.30, 0.85), (0.14, 0.82)]
BAND = [(0, 0.72), *TAIL[1:-1], (0, 0.82)]
VENT = [(0.34, 0.31), (0.49, 0.31), (0.49, 0.42), (0.40, 0.42), (0.40, 0.62), (0.34, 0.62)]


def spec(kind, face, points, depth=0.65):
    return dict(kind=kind, face=face, depth=depth, points=[dict(u=u, v=v) for u, v in points])


def vehicle():
    return Surface(Measurements(
        upper=np.interp(X, [0, 8, 32, 43, 54, 61, 79, 95, 109, 120],
                        [21, 23, 25, 35, 38, 37, 26, 23, 21, 16]),
        lower=np.full_like(X, 4.0),
        axles=np.array([24., 95.]),
        tyres=np.array([9.5, 9.5]),
        rims=np.array([7., 7.]),
        spokes=5,
        width=28.,
        mirrors=30.,
        crown=17.,
        belt=23.,
        pillar=53.,
        lamps=(19., 19., 2., 0., 12.),
        tail=21.,
        vents=False,
        split_spokes=False,
        paint="486380",
        end_sections=np.full((2, 5), 27.0),
        perspective=0.0,
        landmarks={},
    ))


class PanelPartsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.surface = vehicle()
        cls.body = cls.surface.body()

    def probe(self, face, uv, offset):
        chart = Chart(self.surface, face)
        center = chart.map(np.array([uv]) * chart.scale)[0] + offset * chart.out
        return M.cube((0.035, 0.035, 0.035), True).translate(center)

    def assert_occupancy(self, shape, face, uv, offset, present):
        probe = self.probe(face, uv, offset)
        fraction = (shape ^ probe).volume() / probe.volume()
        self.assertAlmostEqual(fraction, float(present), delta=0.025)

    def test_full_assembly_and_continuous_lamp(self):
        surface = vehicle()
        surface.parts_spec = [
            spec("headlamp", "hood", HEAD[::-1]),
            spec("taillamp", "rear", BAND),
            spec("side_vent", "flank", VENT),
        ]
        parts = Assembly(surface).build()
        meshes = {name: shape for name, _, shape in parts}
        self.assertEqual(len(meshes["Light rings"].decompose()), 2)
        self.assertEqual(len(meshes["Tail lamps"].decompose()), 1)
        self.assertEqual(len(meshes["Tail lamp light guides"].decompose()), 1)
        self.assert_occupancy(meshes["Tail lamps"], "rear", (0, .78), .04, True)
        self.assert_occupancy(meshes["Light rings"], "hood", (.89, .62), .04, True)
        self.assert_occupancy(meshes["Light rings"], "hood", (.89, -.62), .04, True)
        self.assert_occupancy(meshes["Light rings"], "hood", (.82, .74), .04, False)
        self.assertTrue({"Intake 0", "Intake 1"} <= meshes.keys())
        self.assertFalse({"Headlights 0", "Rear fascia", "Tail returns", "Rear reflectors"} & meshes.keys())
        result = validate(build(parts)[0])
        self.assertEqual(result["bodies"], 1)
        self.assertAlmostEqual(result["extents"][0], 120, places=6)

    def test_separate_tail_items_and_front_face_lamps(self):
        lower = [(u, v - .28) for u, v in TAIL]
        _, parts, _ = build_panel_parts(self.surface, self.body, [
            spec("taillamp", "rear", TAIL),
            spec("taillamp", "rear", lower[::-1]),
            spec("headlamp", "front", TAIL),
        ])
        meshes = {name: shape for name, _, shape in parts}
        self.assertEqual(len(meshes["Tail lamps"].decompose()), 4)
        self.assert_occupancy(meshes["Tail lamps"], "rear", (0, .78), .04, False)
        self.assert_occupancy(meshes["Light rings"], "front", (.36, .79), .04, True)

    def test_concave_recess_preserves_notch_and_has_a_deep_floor(self):
        body, parts, _ = build_panel_parts(self.surface, self.body, [
            spec("side_vent", "flank", VENT, .70),
        ])
        self.assertEqual(len(body.decompose()), 1)
        self.assertEqual(body.genus(), self.body.genus())
        self.assertGreater(self.body.volume() - body.volume(), 20)
        self.assert_occupancy(self.body, "flank", (.37, .50), -.30, True)
        self.assert_occupancy(body, "flank", (.37, .50), -.30, False)
        self.assert_occupancy(body, "flank", (.37, .50), -.79, True)
        self.assert_occupancy(body, "flank", (.44, .50), -.30, True)
        name, material, floor = parts[0]
        self.assertEqual((name, material), ("Side vents", "seal"))
        self.assert_occupancy(floor, "flank", (.37, .50), -.63, True)
        self.assert_occupancy(floor, "flank", (.37, .50), -.30, False)
        self.assertEqual(len((body + floor).decompose()), 1)

    def test_other_recess_faces(self):
        _, parts, _ = build_panel_parts(self.surface, self.body, [
            spec("hood_vent", "hood", HEAD),
            spec("rear_vent", "rear", TAIL),
            spec("trim", "front", TAIL),
        ])
        self.assertEqual({name for name, _, _ in parts}, {"Hood vents", "Rear vents", "Panel trim"})

    def test_depth_endpoints(self):
        for depth in (0.25, 1.8):
            with self.subTest(depth=depth):
                body, parts, _ = build_panel_parts(self.surface, self.body, [
                    spec("side_vent", "flank", VENT, depth),
                ])
                self.assert_occupancy(body, "flank", (.37, .50), -depth + .05, False)
                self.assert_occupancy(body, "flank", (.37, .50), -depth - .05, True)
                self.assert_occupancy(parts[0][2], "flank", (.37, .50), -depth + .05, True)

    def test_unsafe_outlines_raise(self):
        cases = [
            ("overlaps", [spec("headlamp", "hood", HEAD), spec("hood_vent", "hood", HEAD)]),
            ("centreline", [spec("taillamp", "rear", [(0, .6), (.6, .65), (.6, .75)])]),
            ("outline", [spec("headlamp", "hood", [(0.85, .4), (.96, .7), (.96, .4), (.85, .7)])]),
            ("wheel opening", [spec("side_vent", "flank", [(.17, .16), (.24, .18), (.23, .36), (.18, .36)])]),
            ("chart edge", [spec("trim", "front", [(0.3, 0), (.5, 0), (.4, .3)])]),
        ]
        for reason, specs in cases:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                build_panel_parts(self.surface, self.body, specs)

    def test_legacy_assembly_without_specs(self):
        meshes = {name: shape for name, _, shape in Assembly(vehicle()).build()}
        self.assertIn("Headlights 0", meshes)
        self.assertIn("Rear fascia", meshes)
        self.assertEqual(len(meshes["Tail lamps"].decompose()), 1)
        self.assertAlmostEqual(meshes["Panels"].volume(), self.body.volume(), places=7)


if __name__ == "__main__":
    unittest.main()
