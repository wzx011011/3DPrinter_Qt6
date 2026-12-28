"""Exercise the local fitter without distributing a reference photograph."""

from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image
import trimesh

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts/cad/vehicle_fit"))
import contours
import fitting
import run
import measurements
import review
from sculpt import Evidence, Program
from details import Assembly
from reconstruction import Refinement
from surface import Surface


def run_window(path, *, from_views, max_test=False):
    dest = path / "out"
    env = dict(
        os.environ,
        QT_QPA_PLATFORM="offscreen",
        OWZX_MV_FIT="1",
        OWZX_MV_MAX="offline" if max_test else "",
        OWZX_MV_FROM_VIEWS="1" if from_views else "0",
        OWZX_MV_VIEWS=str(path),
        OWZX_MV_EXPORT=str(dest),
        OWZX_VEHICLE_PYTHON=sys.executable,
        OWZX_MV_FRAMES="",
        OWZX_UI_NATIVE_METAL="0",
    )
    subprocess.run([os.environ["OWZX_FIT_QT_TEST"], "multiViewWorkflow"], check=True, env=env, timeout=180)
    return dest


def generic_elevations(folder, rear, front, peak):
    """Draw test silhouettes and rim edges without any model code or captured photos."""
    x = (np.arange(1024) - 512) / 8 + 60.0
    y = (674 - np.arange(1024))[:, None] / 8
    for i in range(4):
        u = 120 - x if i == 1 else x
        rgb = np.zeros((1024, 1024, 4), dtype="uint8")
        color = (102 + 8 * i, 125, 160, 255)
        if i in (1, 3):
            roof = np.interp(
                u, [0, 7, 32, 47, 61, 82, 106, 120], [18, 24, peak - 2, peak, peak, 26, 23, 15]
            )
            mask = (u >= 0) & (u <= 120) & (y >= 4) & (y <= roof)
            rgb[mask] = color
            rgb[mask & (y >= 25) & (y <= roof - 1.8)] = (17, 35, 51, 255)
            for position in (rear, front):
                d = np.hypot(u - position, y - 9.5)
                rgb[d < 9.57] = (23, 25, 27, 255)
                rgb[abs(d - 7.0) < 0.33] = (205, 209, 217, 255)
        else:
            z = np.interp(abs(u - 60), [0, 15, 21, 25], [peak, peak - 1.75, 24, 21])
            rgb[(abs(u - 60) < 25) & (y < z) & ((y >= 4) | ((abs(u - 60) > 18) & (y >= 0)))] = color
            if i == 2:
                rgb[(abs(u - 60) < 21) & (abs(y - 19.0) < 0.5)] = (225, 16, 31, 255)
        Image.fromarray(rgb).save(folder / f"view{i:02}_azim{i * 90:03}.png")


class BuildFromViews(unittest.TestCase):
    def test_photographic_shadow_roll_and_dark_wheels(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            generic_elevations(path, 22., 98., 38.)
            for name in ("view01_azim090.png", "view03_azim270.png"):
                rgb = np.array(Image.open(path / name))
                rgb[rgb[:, :, 0] == 205] = (37, 38, 40, 255)
                # Simulate a connected translucent strip between both tyres.
                rgb[672:677, 197:830] = (0, 0, 0, 241)
                rgb[673:676, 201:826] = (0, 0, 0, 255)
                Image.fromarray(rgb).save(path / name)
            views = contours.register(path)
            measured = measurements.measure(views)
            np.testing.assert_allclose(measured.axles, [22., 98.], atol=0.4)
            self.assertFalse(views[3].mask[contours.GROUND - 1, 512])
            tilted = views[3].mask.copy()
            tilted[:, :512] = np.roll(tilted[:, :512], -13, axis=0)
            with self.assertRaises(contours.InvalidViews):
                measurements.contact_patches(tilted)
            np.testing.assert_allclose(measurements.contact_patches(tilted, photograph=True),
                                       [22., 98.], atol=0.4)
            # Fully opaque black tyres have no translucent fringe.
            opaque = Image.fromarray(np.zeros((128, 128, 4), dtype=np.uint8))
            opaque.putalpha(255)
            mask = np.zeros((128, 128), dtype=bool)
            mask[124:, 15:90] = True
            np.testing.assert_array_equal(contours._without_ground_shadow(opaque, mask, 128, 128), mask)

    def test_mirror_overhang_is_not_a_body_scale_change(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            generic_elevations(path, 22., 98., 38.)
            photo = path / "view00_azim000.png"
            rgb = np.array(Image.open(photo))
            rgb[491:506, 283:741] = (84, 85, 86, 255)
            Image.fromarray(rgb).save(photo)
            views = contours.register(path)
            self.assertEqual(len(views), 4)
            rgb[441:606, 283:741] = (84, 85, 86, 255)
            Image.fromarray(rgb).save(photo)
            with self.assertRaises(contours.InvalidViews):
                contours.register(path)

    def test_stl_rounding_preserves_closed_body(self):
        box = trimesh.creation.box(extents=(120, 34, 28))
        self.assertIs(run.stl_candidate(box), box)
        i, j, k = box.faces[0]
        midpoint = box.vertices[[i, j]].mean(0)
        point = midpoint + (box.vertices[k] - midpoint) * 1e-9
        box.vertices = np.vstack([box.vertices, point])
        box.faces = np.vstack([box.faces[1:], [i, j, 8], [j, k, 8], [k, i, 8]])
        self.assertGreater(box.area_faces.min(), 0)
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "mesh.stl"
            box.export(path)
            self.assertEqual(trimesh.load(path).area_faces.min(), 0)
            run.stl_candidate(box).export(path)
            checked = trimesh.load(path)
            run.validate(checked)
            self.assertEqual(checked.euler_number, box.euler_number)
            self.assertAlmostEqual(checked.volume, box.volume)
            np.testing.assert_allclose(checked.bounds, box.bounds)

    def test_broad_proportions_and_measured_openings(self):
        for peak in (32., 50.):
            with self.subTest(peak=peak), tempfile.TemporaryDirectory() as root:
                path = Path(root)
                generic_elevations(path, 24., 96., peak)
                for i in (1, 2, 3):
                    image = next(path.glob(f"view0{i}*.png"))
                    rgba = np.array(Image.open(image))
                    x = (np.arange(1024) - 512) / 8 + 60
                    z = (674 - np.arange(1024))[:, None] / 8
                    if i == 2:
                        # Two lamps, no bridge or red pixels on the centre line.
                        rgba[(abs(z - 19) < 1) & (abs(x - 60) < 22)] = (110, 125, 160, 255)
                        height = 0.55 * peak
                        rgba[(abs(z - height) < 1) & (abs(x - 60) > 13) &
                             (abs(x - 60) < 19)] = (220, 22, 18, 255)
                    else:
                        u = 120 - x if i == 1 else x
                        rgba[(u > 38) & (u < 44) & (z > peak * .37) &
                             (z < peak * .47)] = (5, 8, 10, 255)
                    Image.fromarray(rgba).save(image)
                views = contours.register(path)
                m = measurements.measure(views)
                self.assertEqual(m.perspective, 0)
                self.assertIn("taillamp", m.landmarks)
                self.assertIn("side_vent", m.landmarks)
                program = Program(dict(patches=[], profiles=[], features=["flush_front", "concealed_exhaust"]))
                s = Surface(m, program=program)
                solid, parts = run.build(Assembly(s).build())
                self.assertNotIn("Tips", parts)
                self.assertNotIn("Tailpipes", parts)
                self.assertIn("Side vents", parts)
                self.assertEqual(parts["Tail lamps"][1].body_count, 2)
                for trim in ("Door base", "Rocker trim"):
                    left, right = parts[trim][1].bounds[:, 0]
                    self.assertGreater(left, m.axles[0] + m.tyres[0])
                    self.assertLess(right, m.axles[1] - m.tyres[1])
                    self.assertGreater(right - left, 8)
                self.assertTrue(solid.is_volume)
                self.assertEqual(solid.body_count, 1)
                self.assertAlmostEqual(solid.extents[0], 120, places=4)
                self.assertAlmostEqual(solid.extents[2], peak, delta=1.0)

    def test_axles_and_roof_from_images(self):
        # Same procedural method for both sets. Nothing supplies a make, model
        # or dimensions to the worker apart from the PNGs and common 120 mm scale.
        for rear, front, peak in [(22.0, 98.0, 38.0), (28.0, 92.0, 35.0)]:
            with self.subTest(peak=peak), tempfile.TemporaryDirectory() as root:
                path = Path(root)
                generic_elevations(path, rear, front, peak)
                views = contours.register(path)
                m = measurements.measure(views)
                np.testing.assert_allclose(m.axles, [rear, front], atol=0.4)
                surface = Surface(m)
                solid, _ = run.build(Assembly(surface).build())
                refiner = Refinement(surface)
                # Width/height correction must not squeeze the wheel or arch.
                offsets = {k: np.full_like(v, 0.65) for k, v in refiner.stations.items()}
                for x, r in zip(m.axles, m.tyres):
                    lip = np.array([[x, 18., 2*r + 0.56], [x + r, 18., r], [x, 18., 0.]])
                    np.testing.assert_allclose(refiner.deform(lip, offsets)[:, 1:], lip[:, 1:])
                floor = np.array([[60., m.width * 0.65, 4.], [60., m.width, 4.]])
                warped = refiner.deform(floor, offsets)
                self.assertEqual(warped[0, 1], floor[0, 1])
                self.assertGreater(warped[1, 1], floor[1, 1])
                initial, best, report = refiner.fit(views, solid, lambda _: None)
                self.assertIsNone(report["template"])
                self.assertGreater(best.iou.mean(), initial.iou.mean())
                self.assertTrue((best.iou - initial.iou >= -0.001).all())
                self.assertGreater(best.iou.min(), 0.92)
                self.assertTrue(report["rounds"][report["chosen"]]["accepted"])
                self.assertAlmostEqual(best.iou.mean(), report["rounds"][report["chosen"]]["mean"])
                accepted = [r["mean"] for r in report["rounds"] if r["accepted"]]
                self.assertTrue(np.all(np.diff(accepted) > 0))
                self.assertAlmostEqual(best.iou.mean(), max(accepted))
                # Exercise the rejection branch on both bodies deliberately.
                # A good fit can improve monotonically for all five steps.
                class AdverseStep(Refinement):
                    def residual(self, target, masks):
                        gaps = super().residual(target, masks)
                        return {k: -v for k, v in gaps.items()}

                bad_start, retained, rejected = AdverseStep(surface).fit(views, solid, lambda _: None)
                self.assertTrue(any(not r["accepted"] for r in rejected["rounds"][1:]))
                self.assertFalse(rejected["rounds"][1]["accepted"])
                self.assertGreaterEqual(retained.iou.mean(), bad_start.iou.mean())
                self.assertTrue(rejected["rounds"][rejected["chosen"]]["accepted"])
                fitted = refiner.deform(solid.vertices, best.params)
                self.assertAlmostEqual(np.ptp(fitted[:, 2]), peak, delta=0.5)
                np.testing.assert_allclose(
                    measurements.contact_patches(best.masks[3]), [rear, front], atol=0.55
                )
                if "OWZX_FIT_QT_TEST" in os.environ:
                    dest = run_window(path, from_views=True)
                    actual = json.loads((dest / "fit.json").read_text())
                    self.assertIsNone(actual["template"])
                    adopted = trimesh.load(dest / "adopted.stl")
                    self.assertTrue(adopted.is_volume)
                    self.assertEqual(adopted.body_count, 1)
                    self.assertAlmostEqual(adopted.extents[2], peak, delta=0.5)
                    masks = contours.silhouettes(adopted.vertices, adopted.faces)
                    np.testing.assert_allclose(
                        measurements.contact_patches(masks[3]), [rear, front], atol=0.55
                    )
                    np.testing.assert_allclose(
                        contours.scores([v.mask for v in views], masks), actual["verified_iou"], atol=0.0001
                    )

    def test_control_limits_and_projection_guard(self):
        controls = json.loads(Path(review.__file__).with_name("controls.json").read_text())
        delta = dict.fromkeys(controls, 0.0)
        with self.assertRaises(review.Rejected):
            review.check_controls(delta)
        delta["pillar_shift"] = 2.0
        review.check_controls(delta)
        for invalid in (True, float("nan"), 12, "-1", None):
            with self.assertRaises(review.Rejected):
                review.check_controls(dict(delta, pillar_shift=invalid))
        with self.assertRaises(review.Rejected):
            review.check_controls(dict(delta, script="ignored"))
        self.assertFalse(review.comparable([0.95] * 4, [0.98, 0.95, 0.94, 0.95]))
        self.assertFalse(review.comparable([0.95] * 4, [0.945] * 4))
        self.assertTrue(review.comparable([0.95] * 4, [0.95, 0.95, 0.949, 0.95]))

    def test_program_rejects_malformed_geometry(self):
        knots = [dict(t=t, lower=0.12, upper=0.9) for t in [0, 0.5, 1]]
        profile = dict(part="side_glass", knots=knots)
        patch = dict(surface="crown", x=98, u=0.73, span_x=10, span_u=0.16, depth=0.5)
        plan = dict(profiles=[profile], features=["sill_blade"], patches=[patch])
        Program(plan)
        vertices = [dict(u=u, v=v) for u, v in [(0.3, 0.2), (0.4, 0.2), (0.4, 0.7), (0.35, 0.64)]]
        vent = dict(kind="side_vent", face="flank", depth=1.0, points=vertices)
        station = dict(x=28, width=0.3, ridge=0, roof=-0.7)
        custom = dict(plan, parts=[vent], sections=[station, dict(station, x=76, roof=0.5)])
        program = Program(custom)
        self.assertAlmostEqual(program.section("roof", 52), -0.1)
        self.assertAlmostEqual(program.section("width", 12), 0.3)
        for bad in [
            dict(custom, parts=[dict(vent, face="hood")]),
            dict(custom, parts=[dict(vent, points=vertices[:2])]),
            dict(custom, parts=[dict(vent, points=[vertices[i] for i in (0, 2, 1, 3)])]),
            dict(custom, parts=[dict(vent, depth=True)]),
            dict(custom, parts=[dict(vent, points=[dict(u=1.1, v=0.5)] + vertices)]),
            dict(custom, parts=[dict(vent, path="arbitrary")]),
            dict(custom, sections=[station]),
            dict(custom, sections=[station, dict(station, x=29)]),
            dict(custom, sections=[station, dict(station, roof=float("nan"))]),
            None,
            {},
            dict(plan, command="run"),
            dict(plan, features=["sill_blade"] * 2),
            dict(plan, features=["script"]),
            dict(plan, profiles=[profile] * 2),
            dict(plan, patches=[patch] * 9),
            dict(plan, patches=[dict(patch, span_x=False)]),
            dict(plan, patches=[dict(patch, depth=float("nan"))]),
            dict(plan, patches=[dict(patch, span_u=0)]),
            dict(plan, patches=[dict(patch, x=121)]),
            dict(plan, patches=[dict(patch, surface="unknown")]),
        ]:
            with self.subTest(bad=bad), self.assertRaises(review.Rejected):
                Program(bad)
        for i, bad in [
            (0, dict(t=0.01)),
            (2, dict(t=0.98)),
            (1, dict(t=0.99)),
            (1, dict(upper=0.18)),
            (1, dict(lower=0.91)),
            (1, dict(script="run")),
        ]:
            samples = knots.copy()
            samples[i] = dict(knots[i], **bad)
            with self.subTest(bad=bad), self.assertRaises(review.Rejected):
                Program(dict(plan, profiles=[dict(profile, knots=samples)]))

    def test_intake_alignment_follows_known_photo_displacement(self):
        # The projection of a real part is shifted down 1 mm in a test photo.
        # Keep the silhouette fixed so only an internal edge can drive the fit.
        opening = trimesh.creation.box((1, 14, 6)).apply_translation((119, 0, 10))
        parts = {"Intake 0": (None, opening)}
        mask = contours.silhouettes(opening.vertices - [0, 0, 1], opening.faces)[0]
        picture = Image.fromarray(np.where(mask, 20, 170).astype("uint8"))
        view = contours.Elevation(picture, np.ones_like(mask), contours.PPM)
        evidence = Evidence([view])
        shift = evidence.align_intakes(parts, lambda v, p: v, None, {"center_intake"})
        left, right, bottom, top = shift["center_intake"]
        self.assertEqual(left, 0)
        self.assertLessEqual(abs(right), 0.25)
        self.assertAlmostEqual(bottom, -1, delta=0.375)
        self.assertAlmostEqual(top, -1, delta=0.375)

    def test_missing_and_degraded_evidence_cannot_win(self):
        # Fixed silhouette and background, a missing air intake should still
        # be charged even though the candidate has no such mesh to project.
        vent = trimesh.creation.box((9, 2, 5)).apply_translation((46, 17, 14))
        masks = contours.silhouettes(vent.vertices, vent.faces)
        views = [contours.Elevation(Image.fromarray(np.where(mask, 24, 196).astype("uint8")),
                                    np.ones_like(mask), contours.PPM) for mask in masks]
        ev = Evidence(views, {"side_vent": dict(index=3, mask=masks[3])})
        missing = ev.distances({}, lambda v, p: v, None)
        exact = ev.distances({"Side vents": (None, vent)}, lambda v, p: v, None)
        self.assertEqual(missing["Side vents"], 12)
        self.assertLess(exact["Side vents"], 0.1)
        self.assertIn("Side vents", review.regressions(exact, missing))
        self.assertIn("Tail lamps", review.regressions({"Tail lamps": 5.1}, {"Tail lamps": 7.53}))
        self.assertIn("Tail lamps", review.regressions({"Tail lamps": 5.1}, {}))

    def test_geometry_without_scalar_changes(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            generic_elevations(path, 28.0, 92.0, 35.0)
            views = contours.register(path)
            m = measurements.measure(views)
            knots = [
                dict(t=0, lower=0.06, upper=0.45),
                dict(t=0.41, lower=0, upper=1),
                dict(t=1, lower=0.22, upper=0.62),
            ]
            program = Program(
                dict(
                    profiles=[
                        dict(part=name, knots=knots)
                        for name in ("side_glass", "center_intake", "side_intake", "tail_band")
                    ],
                    patches=[
                        dict(surface="crown", x=70, u=0.41, depth=0.6, span_x=12, span_u=0.18),
                        dict(surface="flank", x=46, u=0.5, depth=-0.45, span_x=7, span_u=0.17),
                    ],
                    features=["sill_blade", "tail_returns", "diffuser_vanes", "intake_blades"],
                )
            )
            baseline = Surface(m)
            revised = Surface(m, program=program)
            self.assertAlmostEqual(revised.height(70, 0.41) - baseline.height(70, 0.41), 0.6)
            self.assertAlmostEqual(revised.relief(46, 0.5) - baseline.relief(46, 0.5), -0.45)
            a, b = program.interval("side_glass", np.linspace(0, 1, 301))
            self.assertTrue(np.all((0 <= a) & (a + 0.08 <= b) & (b <= 1)))
            original = {k: obj.volume() for k, _, obj in Assembly(baseline).build()}
            solid, parts = run.build(Assembly(revised).build())
            self.assertTrue(solid.is_volume)
            self.assertEqual(solid.body_count, 1)
            self.assertAlmostEqual(solid.extents[0], 120, places=4)
            # A level light guide must not dip at the rear shoulder.
            self.assertLess(parts["Tail returns"][1].extents[2], 0.36)
            for name in ["Tail returns", "Intake blades", "Sill blades", "Diffuser vanes"]:
                self.assertNotIn(name, original)
                self.assertTrue(parts[name][1].is_volume)
            for name in ["Door glass", "Intake 0", "Intake 1", "Tail lamps"]:
                self.assertGreater(abs(parts[name][1].volume - original[name]), 0.01)

    @unittest.skipUnless("OWZX_FIT_QT_TEST" in os.environ, "needs the Qt window executable")
    def test_max_uses_edited_geometry(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            generic_elevations(path, 22.0, 98.0, 38.0)
            dest = run_window(path, from_views=True, max_test=True)
            local = dest / "local"
            report = json.loads((dest / "fit.json").read_text())
            prior = json.loads((local / "fit.json").read_text())
            self.assertNotIn("review", prior)
            change = report["review"]
            self.assertEqual(change["baseline_iou"], prior["verified_iou"])
            self.assertEqual(
                change["baseline_glb"], json.loads((local / "asset.json").read_text())["run"]["sha256"]
            )
            self.assertTrue(review.comparable(prior["verified_iou"], report["verified_iou"]))
            before = trimesh.load(next(local.glob("*.glb")), process=False)
            after = trimesh.load(next(dest.glob("*.glb")), process=False)

            self.assertIn("Sill blades", after.geometry)
            self.assertNotIn("Sill blades", before.geometry)
            self.assertIn("Side vents", after.geometry)
            self.assertNotIn("Side vents", before.geometry)
            self.assertEqual(change["geometry"]["parts"][0]["face"], "flank")
            self.assertEqual(len(change["geometry"]["sections"]), 2)
            self.assertEqual(change["baseline_edges"], prior["observations"]["edges_px"])
            self.assertEqual(change["geometry"]["profiles"][0]["part"], "side_intake")
            self.assertIn(len(change["trials"]), (3, 4, 5))
            chosen = min((t for t in change["trials"] if t["eligible"]), key=lambda t: t["mean_px"])
            self.assertEqual(change["trials"][change["selected_trial"]], chosen)
            self.assertEqual(change["factor"], chosen["factor"])
            self.assertFalse(review.regressions(change["baseline_edges"], chosen["edges_px"]))
            views = contours.register(path)
            actual = Evidence(views).distances(
                {k: (None, obj) for k, obj in after.geometry.items()},
                lambda v, p: v[:, [0, 2, 1]] * [1000, -1000, 1000] + [60, 0, 0],
                None,
            )
            self.assertAlmostEqual(np.mean(list(actual.values())), chosen["mean_px"], delta=0.02)

            def edge(scene):
                return scene.geometry["Door glass"].bounds[0, 0] * 1000

            self.assertAlmostEqual(edge(after) - edge(before), change["applied"]["pillar_shift"], delta=0.4)
            self.assertGreater(edge(after), edge(before) + 0.4)
            adopted = trimesh.load(dest / "adopted.stl")
            self.assertTrue(adopted.is_volume)
            self.assertEqual(adopted.body_count, 1)
            self.assertNotEqual((dest / "adopted.stl").read_bytes(), next(local.glob("*.stl")).read_bytes())

    def test_reversed_photos_and_ambiguous_wheels(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root)
            generic_elevations(path, 22.0, 98.0, 38.0)
            views = contours.register(path)
            views[1], views[3] = views[3], views[1]
            with self.assertRaises(contours.InvalidViews):
                measurements.measure(views)
            with self.assertRaises(contours.InvalidViews):
                measurements.wheel(np.zeros((contours.HEIGHT, 1024)), 28.0)


class VehicleFit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.body, parts = run.build()
        cls.glass = parts["Glazing"][1]

    def make_reference(self, folder, motion):
        # Independent edit of the input elevations. No optimizer control
        # points or glass highlights are passed to the worker.
        v = self.body.vertices.copy()
        v[:, 2] += motion * np.clip((v[:, 2] - 23) / 13, 0, 1)
        for i, mask in enumerate(contours.silhouettes(v, self.body.faces)):
            photo = Image.new("RGBA", (1024, 1024))
            fg = Image.new("RGBA", (mask.shape[1], mask.shape[0]), (64 + i * 10, 75, 86, 255))
            photo.paste(fg, ((1024 - mask.shape[1]) // 2, 318), Image.fromarray(mask))
            photo.save(folder / f"view{i:02}_azim{i * 90:03}.png")

    def test_direction_and_background(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            self.make_reference(folder, 0)
            views = contours.register(folder)
            views[1], views[3] = views[3], views[1]
            with self.assertRaises(contours.InvalidViews):
                fitting.fit(views, self.body, self.glass, lambda _: None)
            Image.new("RGBA", (1024, 1024), "white").save(folder / "view00_azim000.png")
            with self.assertRaises(contours.InvalidViews):
                contours.register(folder)

    def test_no_tradeoff_for_one_bad_view(self):
        def candidate(iou):
            return fitting.Candidate({}, (), np.array(iou), {"window": np.zeros(6)})

        seed = candidate([0.93] * 4)
        self.assertFalse(fitting.improve(seed, seed))
        self.assertFalse(fitting.improve(seed, candidate([0.95, 0.97, 0.90, 0.96])))
        self.assertTrue(fitting.improve(seed, candidate([0.95, 0.97, 0.94, 0.96])))

    def test_reference_drives_geometry(self):
        for delta in (-1.3, 1.3):
            with self.subTest(delta=delta), tempfile.TemporaryDirectory() as root:
                path = Path(root)
                self.make_reference(path, delta)
                views = contours.register(path)
                self.assertEqual(len(contours.glass_top(views)[0]), 0)
                _, best, record = fitting.fit(views, self.body, self.glass, lambda _: None)
                self.assertGreater(record["chosen"], 0)
                self.assertGreater(best.iou.min(), 0.98)
                self.assertGreater(np.sign(delta) * best.params["roof"][7], 0.9)
                if "OWZX_FIT_QT_TEST" in os.environ:
                    dest = run_window(path, from_views=False)
                    report = json.loads((dest / "fit.json").read_text())
                    adopted = trimesh.load(dest / "adopted.stl")
                    self.assertTrue(adopted.is_volume)
                    self.assertAlmostEqual(adopted.extents[0], 120, places=2)
                    self.assertGreater(np.sign(delta) * (adopted.extents[2] - self.body.extents[2]), 0.85)
                    measured = contours.scores(
                        [v.mask for v in views], contours.silhouettes(adopted.vertices, adopted.faces)
                    )
                    np.testing.assert_allclose(measured, report["verified_iou"], atol=0.0001)


if __name__ == "__main__":
    unittest.main(verbosity=2)
