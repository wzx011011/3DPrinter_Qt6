"""Continuous station loft from registered silhouettes. All distances are mm.

A station has two observed bounds. Interpolate the hidden transverse shape
with bilateral symmetry, rounded corners and curvature around the axles.
There are no stored model sections or input mesh files.
"""

import numpy as np
import manifold3d as md
from scipy.interpolate import CubicSpline
from scipy.ndimage import gaussian_filter1d

from contours import InvalidViews, PPM
from measurements import LENGTH, X
from landmarks import photo_parts

M = md.Manifold
grid = np.linspace


def transition(v, a, b):
    q = np.clip((v - a) / (b - a), 0.0, 1.0)
    return q * q * (3 - 2 * q)


def gauss(x, width):
    return np.exp(-np.square(x / width))


def xyz(*coordinates):
    return np.stack(np.broadcast_arrays(*coordinates), axis=-1)


def union(parts):
    return M.batch_boolean(list(parts), md.OpType.Add)


def closed(points):
    """Six faces of a structured lattice, with shared boundary vertices."""
    idx = np.arange(np.prod(points.shape[:3])).reshape(points.shape[:3])
    faces = []
    for axis in range(3):
        a = np.transpose(idx, np.roll([0, 1, 2], -axis))
        for f in (a[0], a[-1][::-1]):
            quads = np.column_stack([v.ravel() for v in (f[:-1, :-1], f[1:, :-1], f[1:, 1:], f[:-1, 1:])])
            faces.extend([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]])
    selected, remap = np.unique(np.concatenate(faces).ravel(), return_inverse=True)
    v = points.reshape(-1, 3)[selected]
    f = remap.reshape(-1, 3)
    a, b, c = np.moveaxis(v[f], 1, 0)
    if (a * np.cross(b, c)).sum() < 0:
        f = f[:, ::-1]
    h = M(md.Mesh64(np.ascontiguousarray(v, dtype="d"), np.ascontiguousarray(f, dtype="uint64")))
    if h.status() != md.Error.NoError or not h.volume() > 0:
        raise InvalidViews
    return h


def emboss(surface, normal, outer=0.15, inner=0.36):
    d = np.asarray(normal)
    return closed(np.stack([surface - inner * d, surface + outer * d]))


def disc(x, y, z, radius, length, n=80):
    return M.cylinder(length, radius, radius, n, True).rotate((90, 0, 0)).translate((x, y, z))


def bead(points, r):
    balls = [M.sphere(r, 10).translate(p) for p in points]
    return union(M.batch_hull([a, b]) for a, b in zip(balls, balls[1:]))


def filtered(samples, valid, sigma):
    # Fill only blind spans (e.g. the bottom edge behind the wheels).
    good = np.flatnonzero(valid & np.isfinite(samples))
    if len(good) < 32:
        raise InvalidViews
    smoothed = gaussian_filter1d(np.interp(X, X[good], samples[good]), sigma * PPM, mode="nearest")
    return CubicSpline(X[::4], smoothed[::4])


class Surface:
    def tweak(self, name):
        return self.edits[name] if self.edits else 0.0

    def has_profile(self, name):
        return bool(self.program and name in self.program.curves)

    def __init__(self, m, edits=None, program=None, *, omit=()):
        self.program = program
        self.features = program.features if program else ()
        self.alignment = program.alignment if program else {}
        self.lip = min([0.0] + [r[2] for r in self.alignment.values()])
        self.edits = edits
        if edits:
            # Keep the original blind spans masked when moving a wheel.
            from dataclasses import replace

            m = replace(m, axles=m.axles + np.array([-0.5, 0.5]) * edits["wheelbase_delta"])
        self.m = m
        rear, nose = m.axles
        # Locate a plateau from its whole span. A roof rail, spare wheel or
        # off-centre aerial is a poor single-point estimate of the cabin peak.
        roof = gaussian_filter1d(np.nan_to_num(m.upper), 2 * PPM)
        crest = X[roof > roof.max() - 0.75]
        self.peak = np.median(crest)
        # At a rounded bumper the most extreme side pixel can be halfway
        # up the fascia. Fit the deck back from the cap, not that pixel.
        self.top = filtered(m.upper, (X > 2.8) & (X < LENGTH - 2.8), 1.1)
        visible = (X > 1.35) & (X < LENGTH - 1.35)
        for x, r in zip(m.axles, m.tyres):
            visible &= abs(X - x) > r * 1.14 + abs(self.tweak("wheelbase_delta")) * 0.5
        lower = m.lower.copy()
        for i, floor in enumerate(m.bumper_floors):
            distance = LENGTH - X if i == 0 else X
            if 0.6 < floor < m.belt * 0.6:
                # Blend to the visible underbody inside the wheel opening.
                cap = floor + 0.7 + 0.065 * np.maximum(distance, 0)
                lower -= np.maximum(0, lower - cap) * transition(distance, 11., 4.)
        self.underside = filtered(lower, visible, 1.7)
        # Measure wheel/hood clearances from the side. Recover depth by
        # reducing foreshortening between the end and side elevations.
        self.half = m.width * np.clip(self.top(self.peak) / np.nanmax(m.upper), 0.92, 1.0) * 0.956
        self.tumble = np.clip(m.crown / self.half, 0.48, 0.75)
        # Front and rear sections can have very different taper. Use the
        # observed upper widths, never a manufacturer or body-style switch.
        ends = m.end_sections
        self.rail = np.clip((ends[:, 4] - m.crown) / self.half, -0.06, 0.06)
        self.squareness = np.clip((ends[:, 3] / m.width - 0.70) / 0.20, 0.0, 1.0)
        self.taper = np.clip((ends[:, 0] - m.width) / m.width, -0.055, 0.045)
        self.roofline = m.belt - 0.8
        self.base = self.low((rear + nose) / 2)
        clearance = self.top(m.axles) - 2 * m.tyres
        if np.min(clearance) < 1 or np.max(self.low(grid(0, LENGTH, 120))) > self.roofline * 0.75:
            raise InvalidViews
        # Locate cabin intersections on either side of the roof summit.
        self.rise = self.top(self.peak) - self.roofline
        if self.rise < 5 or not rear < self.peak < nose:
            raise InvalidViews
        self.rear_deck, self.cowl = self.span(0.075)
        self.rear_glass, self.screen = self.span(0.84)

        self.lens = None
        overrides = getattr(program, "parts", ())
        replaced = {row["kind"] for row in overrides}
        self.parts_spec = [p for p in photo_parts(self) if p["kind"] not in replaced
                           and p["kind"] not in omit] + list(overrides)
        y, z, radius, strength, _ = m.lamps
        if not any(p["kind"] == "headlamp" for p in self.parts_spec) and strength > 12 and y + radius < self.half:
            xs = grid(nose, LENGTH - 1.0, 300)
            u = np.clip(y / self.width(xs), 0.55, 0.806)
            x = xs[np.argmin(abs(self.height(xs, u) - z))]
            x = np.clip(x, nose + radius, LENGTH - 2.35 * radius)
            t = np.clip(y / self.width(x), 0.54, 0.788)
            center = self.point(x, t)
            radius *= 1 + self.tweak("lamp_size")
            rx = radius * 1.21
            ry = min(0.96 * radius, (0.961 - t) * self.width(x))
            self.lens = center, np.array([rx, ry, radius * 0.92])

    def low(self, x):
        # Carry a lower lip into the body rather than leaving a detached trim.
        if not self.lip:
            return self.underside(x)
        # The plan view sweeps the corner behind the front centreline. Blend
        # from inside the wheel cutout to avoid a kink at the side of the lip.
        start = self.m.axles[1] + self.m.tyres[1] - 0.5
        return self.underside(x) + self.lip * transition(x, start, LENGTH)

    def span(self, level):
        active = X[(self.top(X) > self.roofline + self.rise * level) & (X >= 0) & (X <= LENGTH)]
        return max(2.0, active.min()), min(LENGTH - 2.0, active.max())

    def width(self, x):
        rear, nose = self.m.axles
        half = self.half
        # Haunches grow over the tyres and narrow between the axles.
        section = self.section(x, self.taper)
        if self.program:
            section += self.program.section("width", x) / half
        # Broad, upright sections have straighter flanks. Do not impose the
        # same sports-car waist and rounded fenders on every cross section.
        bow = 1 - 0.83 * self.section(x, self.squareness)
        haunch = (0.067 * gauss(x - rear, half * 0.82) + 0.045 * gauss(x - nose, half * 0.73)
                  - 0.055 * gauss(x, half * 0.45) - 0.064 * gauss(LENGTH - x, half * 0.45))
        return (self.tweak("rear_flare") * gauss(x - rear, half * 0.70)
                + half * (0.995 + section + bow * (haunch - 0.058)))

    @staticmethod
    def section(x, values):
        return values[1] + (values[0] - values[1]) * transition(x, 0, LENGTH)

    def plan(self, x, t):
        rear, front = self.m.axles
        corner = (0.285 * self.half + self.tweak("rear_round")) * np.maximum(0, 1 - x / rear) ** 2.4 - (
            0.332 * self.half + self.tweak("nose_round")
        ) * np.maximum(0, (x - front) / (LENGTH - front)) ** 2.4
        return x + corner * (1 - 0.63 * self.section(x, self.squareness)) * np.abs(t) ** 3.25

    def height(self, x, t):
        """Upper cross-section. The cabin and both decks meet continuously."""
        u = abs(t)
        h = self.top(x)
        haunch = gauss(x - self.m.axles[0], self.half * 0.75)
        h = h + np.maximum(0.0, self.m.tail + 1.08 - self.top(0)) * gauss(x, 3.75)
        delta = h - (self.roofline + 1.12 * haunch)
        cabin = 0.5 * (delta + np.sqrt(delta * delta + 2.1))
        # Progressive curvature at the cant rail, then nearly straight glazing.
        rail = self.tumble + self.section(x, self.rail)
        rake = transition(u, rail - 0.11, 0.9)
        rake = 0.73 * rake + 0.27 * transition(u, rail - 0.045, 0.955)
        shoulder = gauss(u - 0.87, 0.102)
        hood = transition(x, self.cowl - 3, self.m.axles[1] + 7)
        fender = hood * (1.92 * gauss(u - 0.78, 0.235) - 1.53 + 0.18 * transition(u, 0.42, 0.58))
        fender -= 0.28 * transition(x, self.m.axles[1], LENGTH) * gauss(u - 0.44, 0.115)
        fender -= self.tweak("hood_sink") * hood * transition(u, 0.68, 0.26)
        fender += haunch * (0.66 + self.tweak("hip_lift")) * gauss(u - 0.91, 0.127)
        fender += 0.18 * gauss(u - 0.35, 0.043) * hood
        fender *= 1 - 0.55 * self.section(x, self.squareness)
        surface = (
            h - 0.85 * u * u - cabin * rake - 1.70 * transition(u, 0.885, 1.03) + 0.53 * shoulder + fender
        )

        if self.program:
            surface += self.program.offset("crown", x, u)
            surface += self.program.section("ridge", x) * shoulder
            surface += self.program.section("roof", x) * (1 - rake)
        if self.lens is not None:
            (cx, cy, cz), (rx, ry, rz) = self.lens
            dy = self.width(x) * u - cy
            dx = self.plan(x, u) - cx + 0.22 * dy
            rho = np.hypot(dx / rx, dy / ry)
            # A tangent seat lets the lens curve into the fender while
            # preserving its two measured diameters in front elevation.
            surface += transition(rho, 2.08, 0.90) * (cz - rz * dx / rx - surface)
        return surface

    def point(self, x, u):
        return xyz(self.plan(x, u), self.width(x) * u, self.height(x, u))

    # Distances down the flank. A shoulder line, a shallow door hollow
    # and the rocker are interpolated between each measured pair of bounds.
    levels = np.array(
        [0.0, 0.027, 0.073, 0.102, 0.16, 0.24, 0.44, 0.67, 0.82, 0.89, 0.926, 0.958, 0.984, 1.0]
    )
    bulge = np.array(
        [-1.38, -0.51, -0.26, -0.37, -0.87, -1.03, -0.62, 0.16, 0.33, 0.31, 0.26, 0.20, 0.12, 0.0]
    )

    def flank(self, x, v):
        z = self.low(x) + v * (self.height(x, 1.0) - self.low(x))
        return xyz(self.end_curve(x, 1.0, v), self.width(x) + self.relief(x, v), z)

    def relief(self, x, v):
        depth = self.tweak("door_scoop") * gauss(x - self.m.axles.mean(), 19.0)
        relief = (np.interp(v, self.levels, self.bulge) * (1 - 0.72 * self.section(x, self.squareness))
                  - depth * gauss(v - 0.48, 0.23))
        if self.program:
            relief += self.program.offset("flank", x, v) * (4 * v * (1 - v))
        return relief * transition(np.minimum(x, LENGTH - x), 0, 11)

    def end_curve(self, x, u, v):
        # Sweep the bumper through the end of the body without a planar cap.
        taper = transition(x, LENGTH - 12, LENGTH) - transition(x, 12.0, 0.0)
        return self.plan(x, u) + 0.96 * taper * np.sin(np.pi * np.clip(v, 0, 1)) ** 2

    def end_face(self, x, y, z):
        u = y / self.width(x)
        v = (z - self.low(x)) / np.maximum(1.0, self.height(x, u) - self.low(x))
        return xyz(self.end_curve(x, u, v), y, z)

    def body(self):
        u = grid(-1.0, 1.0, 121)[None, :, None]
        x = grid(0.0, LENGTH, 201)[:, None, None]
        v = self.levels[None, None, :]
        # Interpolate the two end faces and both flanks on one welded mesh.
        y = u * (self.width(x) + self.relief(x, v))
        z = (1 - v) * self.low(x) + v * self.height(x, u)
        hull = closed(xyz(self.end_curve(x, u, v), y, z))
        cutters = []
        for pos, r in zip(self.m.axles, self.m.tyres):
            c = disc(pos, self.half, r, r + 0.56, self.half * 0.64, 112)
            cutters.extend([c, c.mirror([0, 1, 0])])
        return hull - union(cutters)
