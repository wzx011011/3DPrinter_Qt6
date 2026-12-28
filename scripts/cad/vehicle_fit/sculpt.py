"""Bounded local surface edits and measurement of visible part boundaries."""

import json
from pathlib import Path

import numpy as np
from scipy import ndimage
from scipy.interpolate import PchipInterpolator

from contours import PPM, silhouettes
from landmarks import PART_NAMES

SCHEMA = json.loads(Path(__file__).with_name("sculpt.json").read_text())


class Rejected(Exception):
    """The proposal cannot be applied safely to this build."""


def validate(value, spec):
    # Only the closed subset used in sculpt.json. Do not coerce strings/bools.
    kind = spec["type"]
    if kind == "object":
        if type(value) is not dict or value.keys() != spec["properties"].keys():
            raise Rejected
        for key, child in spec["properties"].items():
            validate(value[key], child)
    elif kind == "array":
        if type(value) is not list or not spec.get("minItems", 0) <= len(value) <= spec["maxItems"]:
            raise Rejected
        for entry in value:
            validate(entry, spec["items"])
    elif kind == "number":
        if type(value) not in (int, float) or not spec["minimum"] <= value <= spec["maximum"]:
            raise Rejected
    elif kind != "string" or type(value) is not str or value not in spec["enum"]:
        raise Rejected


class Program:
    def __init__(self, data, gain=1.0, profile_gains=None, alignment=None):
        # Previously saved deltas have no explicit panel or section arrays.
        if isinstance(data, dict) and data.keys() == {"features", "patches", "profiles"}:
            data = dict(data, parts=[], sections=[])
        validate(data, SCHEMA)
        self.gain = gain
        self.alignment = alignment or {}
        self.profile_gains = profile_gains or {}
        self.features = frozenset(data["features"])
        if len(self.features) != len(data["features"]):
            raise Rejected
        self.parts = data["parts"]
        if self.parts:
            from panel_parts import FACES, signed_area, simple_polygon

            for part in self.parts:
                coords = np.array([[p["u"], p["v"]] for p in part["points"]])
                if (part["face"] not in FACES[part["kind"]] or not simple_polygon(coords)
                        or abs(signed_area(coords)) < 1e-5):
                    raise Rejected
        self.sections = {}
        stations = data["sections"]
        if stations:
            xs = np.array([row["x"] for row in stations])
            if len(xs) < 2 or np.diff(xs).min() < 5:
                raise Rejected
            for name in ("width", "ridge", "roof"):
                offsets = [row[name] for row in stations]
                if any(offsets):
                    self.sections[name] = PchipInterpolator(xs, offsets)
        self.patches = [p for p in data["patches"] if p["depth"]]
        self.curves = {}
        for row in data["profiles"]:
            part = row["part"]
            t, lower, upper = np.array([[k["t"], k["lower"], k["upper"]] for k in row["knots"]]).T
            if (
                part in self.curves
                or t[0] != 0
                or t[-1] != 1
                or np.min(np.diff(t)) < 0.04 - 1e-9
                or min(upper - lower) < 0.08 - 1e-9
            ):
                raise Rejected
            self.curves[part] = PchipInterpolator(t, np.column_stack((lower, upper)))

    def __bool__(self):
        return bool(self.patches or self.curves or self.features or self.parts or self.sections)

    def section(self, name, x):
        curve = self.sections.get(name)
        if curve is None:
            return 0.0
        return self.gain * curve(np.clip(x, curve.x[0], curve.x[-1]))

    def offset(self, region, x, u):
        value = 0.0
        for p in self.patches:
            if p["surface"] == region:
                value = value + p["depth"] * np.exp(
                    -np.square((x - p["x"]) / p["span_x"]) - np.square((u - p["u"]) / p["span_u"])
                )
        return self.gain * np.clip(value, -1.35, 1.35)

    def weight(self, name):
        return self.profile_gains.get(name, self.gain)

    def interval(self, name, t):
        lower, upper = np.moveaxis(self.curves[name](np.clip(t, 0, 1)), -1, 0)
        # Enforce separation between knots too, even with opposing curvatures.
        return lower, np.maximum(upper, lower + 0.08)


class Evidence:
    """Test expected pieces even if the current model did not construct them."""

    def __init__(self, views, landmarks=None):
        if landmarks is None and len(views) == 4:
            from measurements import measure
            landmarks = measure(views).landmarks
        self.targets = {}
        for kind, cue in (landmarks or {}).items():
            mask = cue["mask"]
            regions = (mask | mask[:, ::-1]) if cue["index"] in (0, 2) else mask
            self.targets[PART_NAMES[kind]] = (cue["index"], regions & ~ndimage.binary_erosion(regions))
        self.maps = []
        for view in views:
            gray = np.asarray(view.image.convert("L"), dtype=float)
            strength = ndimage.gaussian_gradient_magnitude(gray, 1.2)
            inside = ndimage.binary_erosion(view.mask, iterations=3)
            if not inside.any():
                raise Rejected
            edges = inside & (strength >= max(4, np.quantile(strength[inside], 0.80)))
            self.maps.append(np.minimum(ndimage.distance_transform_edt(~edges), 12.0))

    def align_intakes(self, parts, deform, params, curves):
        # Fit the horizontal and vertical extents of each opening directly
        # against the registered front photo, using both halves together.
        # Keep the centreline fixed and limit changes in aspect and position.
        field = self.maps[0]
        residuals = {}
        for index, name in enumerate(("center_intake", "side_intake")):
            if name not in curves:
                continue
            mesh = parts["Intake " + str(index)][1]
            mask = silhouettes(deform(mesh.vertices, params), mesh.faces)[0]
            rows, cols = np.where(mask & ~ndimage.binary_erosion(mask))
            lateral = cols + 0.5 - mask.shape[1] / 2
            w, h = np.ptp(abs(lateral)), np.ptp(rows)
            if min(w, h) < PPM:
                continue
            u = (abs(lateral) - abs(lateral).min()) / w
            v = (rows.max() - rows) / h
            offsets = np.zeros(4)
            span = int(round(PPM * 1.75))
            steps = np.arange(-span, span + 1)
            start = field[rows, cols].mean()
            for axis, extent, weights in ((2, h, v), (0, w, u)):
                a, b = np.meshgrid(steps if index or axis else [0], steps)
                valid = abs(a - b) <= extent * 0.20
                a, b = a[valid], b[valid]
                delta = np.rint(a[:, None] + (b - a)[:, None] * weights).astype(int)
                if axis == 2:
                    y, x = rows - delta, cols
                else:
                    y = rows - np.rint(offsets[2] + (offsets[3] - offsets[2]) * v).astype(int)
                    x = cols + delta * np.sign(lateral).astype(int)
                error = field[y.clip(0, field.shape[0] - 1), x.clip(0, field.shape[1] - 1)].mean(axis=1)
                # Prefer small displacements in weakly textured areas.
                pick = np.argmin(error + 0.0025 * (a * a + b * b))
                offsets[axis : axis + 2] = (a[pick], b[pick])
            if error[pick] < start - 0.1:
                residuals[name] = (offsets / PPM).tolist()
        return residuals

    def distances(self, parts, deform, params):
        errors = {}
        expected = {"Door glass": (1, 3), "Quarter glass": (1, 3), "Intake 0": (0,),
                    "Intake 1": (0,), "Light rings": (0,), "Tail lamps": (2,)}
        for key, directions in (("Side vents", (1, 3)), ("Rear vents", (2,)), ("Hood vents", (0,))):
            if key in self.targets or key in parts:
                expected[key] = directions
        for name, indices in expected.items():
            key = "Headlights 0" if name == "Light rings" and name not in parts else name
            if key not in parts:
                errors[name] = 12.0
                continue
            mesh = parts[key][1]
            masks = silhouettes(deform(mesh.vertices, params), mesh.faces)
            samples = []
            for i in indices:
                edge = masks[i] & ~ndimage.binary_erosion(masks[i])
                if not edge.any():
                    raise ValueError("empty feature")
                error = self.maps[i][edge].mean()
                if name in self.targets:
                    # A tiny panel sitting on one highlight must not score
                    # better than a full outline covering the whole feature.
                    index, target = self.targets[name]
                    if i != index:
                        target = target[:, ::-1]
                    missing = np.minimum(ndimage.distance_transform_edt(~edge)[target], 12)
                    error = (error + missing.mean()) * 0.5
                samples.append(error)
            errors[name] = float(np.mean(samples))
        return errors
