"""Refine a photograph-derived surface by reprojecting the complete mesh."""

import numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.ndimage import gaussian_filter1d

from contours import Candidate, InvalidViews, improve, scores, silhouettes
from measurements import LENGTH, X, Z, contact_patches, end_width, profile
from surface import transition


class Refinement:
    def __init__(self, surface):
        self.m = m = surface.m
        self.panels = surface.parts_spec
        self.front_aligned = bool(surface.alignment)
        self.stations = dict(
            upper=np.linspace(1, LENGTH - 1, 24),
            lower=np.linspace(1, LENGTH - 1, 19),
            width=np.linspace(surface.base + 1.0, surface.top(surface.peak) - 2, 9),
            axles=m.axles,
        )
        self.height = surface.top(surface.peak)

    def deform(self, vertices, p):
        x, y, z = vertices.T
        rear, front = self.m.axles
        cut = (rear + front) / 2

        def at(name, coords):
            a = self.stations[name]
            return PchipInterpolator(a, p[name])(np.clip(coords, a[0], a[-1]))

        move = p["axles"][0] * transition(x, 0, rear * 0.51) * transition(x, cut + 1, rear + 11) + p[
            "axles"
        ][1] * transition(x, cut, front - 11) * transition(x, LENGTH, (LENGTH + front) / 2)
        # Keep each tyre, hub and the lip of its wheel opening rigid in YZ.
        # The arch cutter extends 0.56 mm beyond the tyre. A further 1 mm
        # margin protects its inner wall from folding under a width edit.
        clear = np.ones_like(x)
        for c, r in zip(self.m.axles, self.m.tyres):
            clear *= transition(np.hypot(x - c, z - r), r + 1.6, r + 5.5)
        lower = at("lower", x)
        if self.front_aligned:
            # At the swept nose, side-view underside samples describe the
            # corner rather than the centre of the grille. Keep the offsets
            # inferred from the front unless the whole-car IoU rejects them.
            lower *= transition(x, LENGTH, front + self.m.tyres[1])
        dz = (
            at("upper", x) * transition(z, self.height * 0.27, self.height * 0.7)
            + lower * transition(z, self.height * 0.4, 4.0)
        ) * clear
        # Only the exterior skin contributes to the width silhouette. A
        # width warp at the blind ends of the wheel cutouts can fold the
        # long floor triangles into the tyres even with a fixed tread.
        side = transition(np.abs(y) / self.m.width, 0.70, 0.92)
        return np.column_stack([x + move, y + at("width", z) * clear * side * y / self.m.width, z + dz])

    def residual(self, target, masks):
        high, low = profile(masks)
        gaps = {}
        for key, residual in [("upper", self.m.upper - high), ("lower", self.m.lower - low)]:
            valid = np.isfinite(residual)
            if key == "lower":
                for pos, r in zip(self.m.axles, self.m.tyres):
                    valid &= abs(X - pos) > r + 1.5
            error = []
            for station in self.stations[key]:
                band = residual[valid & (abs(X - station) < 1.58)]
                error.append(np.median(band) if len(band) else 0.0)
            gaps[key] = np.array(error)
        widths = np.mean([end_width(target[i]) - end_width(masks[i]) for i in (0, 2)], axis=0)
        gaps["width"] = np.array([np.median(widths[abs(Z - z) < 1.05]) for z in self.stations["width"]])
        gaps["axles"] = self.m.axles - contact_patches(masks[3])
        return gaps

    def fit(self, views, solid, progress):
        target = tuple(v.mask for v in views)

        def evaluate(params):
            masks = silhouettes(self.deform(solid.vertices, params), solid.faces)
            return Candidate(params, masks, scores(target, masks), self.residual(target, masks))

        best = initial = evaluate({k: np.zeros_like(v) for k, v in self.stations.items()})
        if initial.iou.min() < 0.80:
            raise InvalidViews
        gain, chosen = 0.76, 0
        history = [dict(best.record(), accepted=True)]
        # Bounds are per control, in mm. Reduce the trust region on rejection.
        bounds = dict(upper=1.8, lower=1.85, width=1.36, axles=1.25)
        for i in range(1, 6):
            progress(i)
            p = {}
            for key, limit in bounds.items():
                delta = np.clip(best.gaps[key], -limit, limit)
                if key != "axles":
                    delta = gaussian_filter1d(delta, 1.05, mode="nearest")
                p[key] = np.clip(best.params[key] + gain * delta, -limit, limit)
            trial = evaluate(p)
            accept = improve(best, trial) and (trial.iou - initial.iou).min() >= -0.001
            history.append(dict(trial.record(), accepted=bool(accept)))
            if accept:
                best, chosen = trial, i
            else:
                gain *= 0.42
            if gain < 0.1:
                break
        report = dict(
            rounds=history,
            chosen=chosen,
            template=None,
            method="measured-sections",
            observations=self.m.record(),
            stations_mm={k: v.tolist() for k, v in self.stations.items()},
        )
        report["observations"]["constructed_parts"] = self.panels
        return initial, best, report
