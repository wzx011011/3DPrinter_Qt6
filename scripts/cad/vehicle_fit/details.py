"""Generate trim on the measured surface. Decorative cross sections are generic."""

from math import pi

import numpy as np
import manifold3d as md

from surface import M, LENGTH, bead, disc, emboss, grid, transition, union, xyz
from panel_parts import build_panel_parts

PALETTE = {
    "glass": "111e2b",
    "rubber": "1c2025",
    "seal": "11151d",
    "rim": "9da2aa",
    "inset": "222934",
    "disc": "383e48",
    "light": "f4fcff",
    "signal": "eb2339",
    "smoke": "445563",
    "caliper": "727782",
}


class Assembly:
    def __init__(self, s):
        self.s = s
        self.parts = []
        self.panel_specs = tuple(getattr(s, "parts_spec", ()))
        self.custom_lights = {part.get("kind") for part in self.panel_specs}
        self.paint = s.m.paint
        self.palette = PALETTE.copy()
        for name, key, target in [
            ("optic", "lamp_light", (185, 191, 200)),
            ("spoke", "spoke_dark", (33, 35, 39)),
        ]:
            start = bytes.fromhex(PALETTE["inset" if name == "optic" else "rim"])
            self.palette[name] = bytes(
                round(a + s.tweak(key) * (b - a)) for a, b in zip(start, target)
            ).hex()

    def add(self, name, material, shape, pair=False):
        if pair:
            shape = shape + shape.mirror([0, 1, 0])
        if shape.status() != md.Error.NoError or shape.volume() <= 0:
            raise ValueError(name)
        self.parts.append((name, self.palette.get(material, self.paint), shape))

    def wheels(self):
        s = self.s
        for index, (x, r, rim) in enumerate(zip(s.m.axles, s.m.tyres, s.m.rims)):
            end = s.width(x) - 0.18
            depth = 0.72 * r

            def add(label, color, part, index=index):
                self.add(("Rear " if not index else "Front ") + label, color, part, True)

            center = (x, end, r)

            def revolve(outline, center=center):
                return M.revolve(md.CrossSection([outline]), 112).rotate((-90, 0, 0)).translate(center)

            # Round the tread on both shoulders, with an actual recess for the rim.
            add(
                "tyres",
                "rubber",
                revolve(
                    [
                        (rim - 0.25, -depth),
                        (r - 0.82, -depth),
                        (r - 0.24, 0.45 - depth),
                        (r, 0.98 - depth),
                        (r, -0.94),
                        (r - 0.13, -0.51),
                        (r - 0.52, -0.14),
                        (r - 0.91, -0.012),
                        (rim, -0.045),
                        (rim - 0.16, -0.19),
                        (rim - 0.25, -1.35),
                    ]
                ),
            )
            add("barrels", "inset", disc(x, end - 0.5 * depth - 0.72, r, rim + 0.03, depth - 1.44))
            add("rotors", "disc", disc(x, end - 1.38, r, rim * 0.79, 0.63))
            add(
                "lip",
                "rim",
                revolve(
                    [
                        (rim - 0.52, -1.64),
                        (rim, -1.64),
                        (rim + 0.015, -0.06),
                        (rim - 0.24, 0.004),
                        (rim - 0.5, -0.28),
                    ]
                ),
            )
            add("hub", "rim", disc(x, end - 0.69, r, rim * 0.205, 1.48))
            add("caps", "inset", disc(x, end + 0.033, r, rim * 0.123, 0.15, 40))
            add("centres", "disc", disc(x, end + 0.12, r, rim * 0.083, 0.10, 32))
            studs = [
                disc(x + rim * 0.153 * np.cos(a), end + 0.084, r + rim * 0.153 * np.sin(a), 0.135, 0.15, 14)
                for a in grid(0, 2 * pi, 5, endpoint=False)
            ]
            add("wheel bolts", "inset", union(studs))
            # Fourier peaks in concentric bands of the reference wheel decide count.
            spokes, webs = [], []
            for a in grid(0, 360, s.m.spokes, endpoint=False):
                if s.m.split_spokes:
                    fork = 1 + s.tweak("spoke_fork")
                    ends = [
                        M.cube(size, True).translate(pos)
                        for size, pos in [
                            ((0.61, 0.33, 0.37), (0, -0.56, rim * 0.14)),
                            ((rim * 0.31 * fork, 0.32, 0.41), (0, -0.43, rim * 0.925)),
                        ]
                    ]
                    webs.append(M.batch_hull(ends).rotate((0, a, 0)).translate(center))
                    for sign in (-1, 1):
                        ends = [
                            M.cube(size, True).translate(pos)
                            for size, pos in [
                                ((0.42, 0.5, 0.58), (sign * 0.168, -0.39, rim * 0.18)),
                                ((0.32, 0.32, 0.27), (sign * rim * 0.155 * fork, -0.19, rim * 0.963)),
                            ]
                        ]
                        spokes.append(M.batch_hull(ends).rotate((0, a, 0)).translate(center))
                    continue
                ends = [
                    M.cube(size, True).translate(pos)
                    for size, pos in [
                        ((0.61, 0.46, 0.6), (0.0, -0.32, rim * 0.16)),
                        ((0.39, 0.32, 0.4), (0.19, -0.22, rim * 0.96)),
                    ]
                ]
                spokes.append(M.batch_hull(ends).rotate((0, a, 0)).translate(center))
            if webs:
                add("spoke inserts", "seal", union(webs))
            add("spokes", "spoke", union(spokes))
            add(
                "brakes",
                "caliper",
                M.cube((1.56, 0.61, r * 0.64), True).translate((x - rim * 0.64, end - 0.91, r)),
            )
            # Overlap the axle with the inboard web, independent of track.
            add("axle", "seal", disc(x, end - depth, r, r * 0.35, depth))
            angle = grid(-0.22, pi + 0.22, 53)
            xx = x + (r + 0.83) * np.cos(angle)
            zz = r + (r + 0.83) * np.sin(angle)
            t = (zz - s.low(xx)) / (s.height(xx, 1) - s.low(xx))
            if t.max() < 1.03:
                yy = s.width(xx) + (s.relief(xx, t) if s.program else np.interp(t, s.levels, s.bulge))
                add("wheel arch", "body", bead(xyz(xx, yy - 0.12, zz), 0.26))

    def windows(self):
        s = self.s
        # Discover the visible length of glass from the height above the belt.
        start, end = s.span(0.32)
        start = max(s.span(0.456)[0], s.rear_deck + 2.6)
        end = min(end, s.cowl - 1.0)
        # Shift the pillar relative to where the first build actually placed
        # it. The measured feature may already be outside the glass bounds.
        pillar = np.clip(s.m.pillar, start + 0.25 * (end - start), end - 0.23 * (end - start))
        start += s.tweak("quarter_cut")
        end += s.tweak("front_glass")
        if end - start < 24:
            raise ValueError("short cabin")
        pillar = np.clip(
            pillar + s.tweak("pillar_shift"), start + 0.25 * (end - start), end - 0.23 * (end - start)
        )
        # The rear door shut line and handle must clear an actual side scoop.
        for spec in self.panel_specs:
            if spec["kind"] == "side_vent":
                limit = max(p["u"] for p in spec["points"]) * LENGTH + 2.2
                if limit < s.m.axles.mean():
                    pillar = max(pillar, limit)

        def side_window(a, b, inset):
            x = grid(a, b, 94)[:, None]
            v = grid(0, 1, 18)
            u0 = s.tumble + 0.012 + inset - 0.029 * s.tweak("glass_top")
            u1 = 0.844 - inset - 0.037 * s.tweak("glass_bottom")
            arch = s.tweak("glass_round")
            fraction = (x - start) / (end - start)
            u0 = u0 + arch * 0.038 * (2 * fraction - 1) ** 2
            u1 = u1 - arch * 0.056 * transition(fraction, 0.31, 0.0)
            u0 = np.minimum(u0, u1 - 0.012) if arch else u0
            # Taper the two ends of the window, leaving a continuous painted rail.
            taper = np.minimum(
                transition(x, start - 0.18, start + 0.22 * (end - start)),
                transition(x, end + 0.14, end - 0.19 * (end - start)),
            )
            fraction_up = (0.12 + 0.88 * np.sqrt(taper)) * v
            if s.has_profile("side_glass"):
                lo, hi = s.program.interval("side_glass", fraction)
                fraction_up += s.program.weight("side_glass") * (lo + (hi - lo) * v - fraction_up)
            t = u1 - (u1 - u0) * fraction_up
            rounded = x + arch * transition(fraction, 0.25, 0.0) * (v - 0.45) ** 2 * 4.0
            return s.point(rounded, t)

        self.add(
            "Side window gaskets",
            "seal",
            emboss(side_window(start, end, 0.0), (0, 0.78, 0.64), 0.087),
            True,
        )
        for name, a, b in [
            ("Quarter glass", start + 0.79, pillar - 0.62),
            ("Door glass", pillar + 0.62, end - 0.73),
        ]:
            self.add(name, "glass", emboss(side_window(a, b, 0.015), (0, 0.78, 0.64), 0.145), True)

        for front in (False, True):
            tag = "Windscreen" if front else "Backlight"
            begin, finish = (s.screen, s.cowl) if front else (s.rear_glass, s.rear_deck)
            sign = 1 if front else -1
            if not front and s.m.vents and finish - begin < -6:
                finish += min(8.0, 0.29 * abs(finish - begin))
                x = grid(s.rear_deck + 0.387, finish - 0.74, 22)[:, None]
                t = grid(-0.454, 0.454, 61)
                self.add("Deck grille", "seal", emboss(s.point(x, t), (0, 0, 1), 0.15))
                ribs = [
                    emboss(s.point(x[1:-1], u + grid(-0.006, 0.006, 3)), (0, 0, 1), 0.35)
                    for u in grid(-0.428, 0.428, 22)
                    if abs(u) > 0.035
                ]
                self.add("Cooling vanes", "inset", union(ribs))
                if "taillamp" not in self.custom_lights:
                    self.add(
                        "High stop",
                        "signal",
                        emboss(s.point(x[2:-2], grid(-0.021, 0.021, 5)), (0, 0, 1), 0.396),
                    )
            if not front and abs(finish - begin) < 3:
                # A vertical rear door has no deck on which to lay glass.
                # Map its glazing directly onto the rear cross section.
                t = grid(-0.63, 0.63, 49)[:, None]
                v = grid(0, 1, 21)
                low = max(s.roofline + 1, s.m.tail + 1.5)
                hi = s.height(0, t) - 1
                if hi.min() > low + 2.0:
                    self.add("Backlight glass", "glass",
                             emboss(s.end_face(0, s.width(0) * t, low + (hi - low) * v), (-1, 0, 0)))
                continue
            if abs(finish - begin) < 3:
                continue

            def pane(margin, begin=begin, finish=finish, sign=sign):
                t = grid(0.0, 1.0, 51)[:, None]
                across = grid(-1.0, 1.0, 59)
                u = across * (s.tumble - 0.074 - margin * 0.039 + t * 0.061)
                bound = min(1.0, abs(finish - begin) / 6.0)
                x = (begin + sign * bound * (margin - 0.83 * across**2)) * (1 - t) + (
                    finish - sign * bound * (margin + 2.32 * across**2)
                ) * t
                return s.point(x, u)

            for margin, color, offset in ((0.0, "seal", 0.11), (0.51, "glass", 0.156)):
                self.add(tag + " " + color, color, emboss(pane(margin), (sign * 0.35, 0, 1), offset))

        # Door shut lines on the flanks, with a matching shoulder seam.
        rear, front = s.m.axles
        for i, x in enumerate([pillar, min(end, front - s.m.tyres[1] - 1.5)]):
            v = grid(0.106, 0.998, 46)
            xs = x - (0.64 if i else 1.97) * (1 - v) ** 1.6 + 0.38 * np.sin(v * pi)
            if not i:
                xs += 3.9 * (1 - np.sqrt(np.clip(1 - ((np.minimum(v, 0.39) - 0.39) / 0.284) ** 2, 0, 1)))
            points = s.flank(xs, v)
            self.add("Door seam " + str(i), "seal", bead(points, 0.103), True)
        x = grid(pillar + 2.4, min(end, front - s.m.tyres[1] - 1.5) - 0.6, 38)
        self.add("Door base", "seal", bead(s.flank(x, 0.109), 0.089), True)
        x = grid(pillar + 1.1, pillar + 6.3, 15)
        self.add("Handles", "inset", bead(s.flank(x, 0.817), 0.34), True)
        self.add("Handle trim", "body", bead(s.flank(x, 0.825) + [0, 0.244, 0], 0.218), True)
        x = grid(rear + s.m.tyres[0] + 0.72, front - s.m.tyres[1] - 0.73, 52)
        self.add("Rocker trim", "inset", bead(s.flank(x, 0.06), 0.35), True)
        if "sill_blade" in s.features:
            v = grid(0.045, 0.117, 6)
            blade = s.flank(x[:, None], v)
            self.add("Sill blades", "seal", emboss(blade, (0, 1, 0), 0.46, 0.68), True)
        # Supports join at the waist rather than floating over the glass.
        x = end - 2.25
        y = s.width(x)
        z = s.height(x, 0.87)
        # A mirror occluded in the rear photo cannot be narrower than its
        # mount. Give it clearance from the widest shoulder, not just the
        # locally narrow waist at the A-pillar.
        outside = max(y + 1.1, s.half + 1.5, s.m.mirrors)
        mount = [s.point(x + 1, 0.87), (x, outside - 2.3, z + 1.07), (x - 0.2, outside - 1.94, z + 1.6)]
        self.add("Mirror arms", "inset", bead(mount, 0.57), True)
        for name, color, radius, dz in [
            ("Mirrors", "body", (1.68, 2.25, 1.03), 2.14),
            ("Mirror bases", "inset", (1.6, 2.21, 0.63), 1.72),
        ]:
            self.add(
                name,
                color,
                M.sphere(1, 32)
                .scale(np.array(radius) * (1 + s.tweak("mirror_size")))
                .translate((x - 0.52, outside - 2.25, z + dz)),
                True,
            )

    def tail_returns(self, height):
        # Intersect a constant-height plane with the rounded shoulder. Cutting
        # the height at the flank's top produces a dip at each bumper corner.
        s = self.s
        span = min(9.0, s.m.axles[0] - s.m.tyres[0] - 0.85)
        if span <= 0:
            raise ValueError("no room for rear lamp returns")
        x = grid(0, span, 30)
        lo, hi = np.full_like(x, 0.875), np.ones_like(x)
        if np.any(s.height(x, lo) < height):
            raise ValueError("lamp above rear deck")
        for _ in range(16):
            mid = (hi + lo) / 2
            above = s.height(x, mid) > height
            lo, hi = np.where(above, mid, lo), np.where(above, hi, mid)
        v = (height - s.low(x)) / (s.height(x, 1) - s.low(x))
        side = np.where((v > 1)[:, None], s.point(x, hi), s.flank(x, v))
        y = grid(min(0.914 * s.width(0), side[0, 1] - 0.12), side[0, 1], 11)
        corner = s.end_face(0, y, np.full_like(y, height))
        path = np.vstack([corner[:-1], side])
        normal = np.cross([0, 0, 1], np.gradient(path, axis=0))
        normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-6)
        self.add("Corner housings", "seal", bead(path, 0.39), True)
        self.add("Tail returns", "signal", bead(path + 0.32 * normal, 0.17), True)

    def intakes(self, bar, w, low, top, apron, ramp):
        s = self.s
        if s.alignment:
            c = s.alignment.get("center_intake", (0, 0, 0, 0))
            outer = s.alignment.get("side_intake", (0, 0, 0, 0))
            if 1.09 + outer[0] - c[1] < 0.5:
                raise ValueError("overlapping openings")
        flush = "flush_front" in s.features
        openings = [(-bar, bar), (bar + 1.09, 0.91 * w)]
        if flush:
            # The middle and mirrored outer portions share one boundary.
            # Keep the two regions separately measurable in the photo.
            openings = [(-bar, bar), (bar, 0.91 * w)]
        for j, (start, finish) in enumerate(openings):
            v = grid(-1.0, 1.0, 39)[:, None]
            taper = s.tweak("intake_taper") if j else 0.0
            profile = "side_intake" if j else "center_intake"
            left, right, bottom, upper = s.alignment.get(profile, (0, 0, 0, 0))
            start = start + left if j else start - right
            finish = min(finish + right, 0.975 * w)
            if finish - start < 1.0:
                raise ValueError("collapsed intake")

            floor = low - s.lip + bottom
            ceiling = top + upper
            if s.alignment and (floor < 0.5 or ceiling < floor + 1.5):
                raise ValueError("invalid intake height")
            if flush:
                y = grid(start, finish, 35)[:, None]
                z = floor + 0.84 + ramp * min(1.7, (ceiling - floor) * 0.26)
                self.add("Intake " + str(j), "seal", apron(y, z, 0.24, 0.72), bool(j))
                continue

            def mouth(
                u,
                v=v,
                profile=profile,
                j=j,
                start=start,
                finish=finish,
                taper=taper,
                floor=floor,
                ceiling=ceiling,
            ):
                # The blades and the recessed panel share a single surface map.
                h = u
                if s.has_profile(profile):
                    lo, hi = s.program.interval(profile, (v + 1) / 2 if j else abs(v))
                    h = u + s.program.weight(profile) * (lo + (hi - lo) * u - u)
                y = (start + finish) / 2 + (finish - start) * 0.5 * v * (
                    1 - (0.08 + taper) * h - 0.115 * h**10
                )
                z = floor + 0.61 + (ceiling - floor - 0.71) * h - 0.39 * h * v**6
                return y, z

            self.add("Intake " + str(j), "seal", apron(*mouth(ramp), 0.235, 1.65), bool(j))
            for i, f in enumerate([0.29, 0.53, 0.77]):
                if s.has_profile(profile):
                    yy, zz = mouth(f + grid(-0.022, 0.022, 2), 0.97 * v)
                else:
                    yy = (start + finish) / 2 + (finish - start) * 0.477 * v * (1 - (0.12 + taper) * f)
                    zz = floor + 0.61 + (ceiling - floor - 0.71) * f + grid(-0.12, 0.12, 2)
                self.add("Slat %s-%s" % (j, i), "smoke", apron(yy, zz, 0.401), bool(j))
            if j and "intake_blades" in s.features:
                # Use space between openings for the turning vane. On a
                # narrow divider it must sit inside the outer intake instead.
                divider = start - bar - s.alignment.get("center_intake", (0, 0, 0, 0))[1]
                if divider > 1.48:
                    centre = start - divider * (0.46 + 0.16 * ramp)
                    y = centre + grid(-0.24, 0.24, 3)[:, None] * divider
                    z = floor + 0.58 + (ceiling - floor - 0.76) * ramp * 0.74
                    self.add("Intake blade recesses", "seal", apron(y, z, 0.23), True)
                    blade = centre + grid(0.15, 0.29, 3)[:, None] * divider
                    self.add("Intake blades", "smoke", apron(blade, z, 0.55), True)
                else:
                    inner = grid(-0.61, -0.51, 3)[:, None]
                    self.add("Intake blades", "inset", apron(*mouth(ramp, inner), 0.58), True)

    def openings(self):
        s = self.s
        for front in (True, False):
            x = LENGTH if front else 0.0
            sign = 1 if front else -1
            low = s.low(x)
            h = s.top(x)
            w = s.width(x)

            def apron(y, z, r=0.12, under=0.85, *, x=x, sign=sign):
                yy, zz = np.broadcast_arrays(y, z)
                return emboss(s.end_face(x, yy, zz), (sign, 0, 0), r, under)

            t = grid(-1.0, 1.0, 69)[:, None]
            ramp = grid(0.0, 1.0, 12)
            top = low + (h - low) * (0.665 if front else 0.38)
            # End bulges follow transverse rows of the same surface.
            self.add(
                ("Front" if front else "Rear") + " splitter",
                "inset",
                apron(0.955 * w * t, low - 0.20 + 0.71 * ramp + 0.15 * t * t, 0.43, 1.12),
            )
            if front:
                top += s.tweak("intake_top") - 0.335 * s.lip
                bar = np.clip(s.m.lamps[4] + s.tweak("intake_split"), 0.36 * w, 0.59 * w)
                self.intakes(bar, w, low, top, apron, ramp)
            else:
                y = 0.86 * w * t
                self.add(
                    "Rear valance",
                    "seal",
                    apron(y * (1 - 0.15 * ramp * ramp), low + 0.16 + (top - low) * ramp, 0.19, 1.6),
                )
                if "diffuser_vanes" in s.features:
                    fins = [
                        apron(
                            f * w + grid(-0.18, 0.18, 3)[:, None],
                            low + 0.22 + (top - low - 0.52) * ramp,
                            0.65,
                        )
                        for f in (0.10, 0.26)
                    ]
                    self.add("Diffuser vanes", "inset", union(fins), True)
                pipes = [] if "concealed_exhaust" in s.features else [
                    ("Tips", 1.6, 0.38, "rim"), ("Tailpipes", 1.28, 0.5, "seal")]
                for tag, r, d, material in pipes:
                    yy = 0.56 * w + s.tweak("exhaust_spacing")
                    r *= 1 + s.tweak("exhaust_size")
                    q = M.cylinder(2 + d, r, r, 56).rotate((0, -90, 0)).scale((1, 1.28, 1))
                    self.add(tag, material, q.translate((s.plan(x, yy / w) + 1.14, yy, low + 2.38)), True)
                # Project the measured red peak onto the upper rear fascia.
                line = min(s.m.tail + s.tweak("tail_height") - 0.39, s.height(0.0, 0.0) - 1.16)
                center = line - 0.51 * t * t
                taper = 1.0 - 0.42 * t**8
                if s.has_profile("tail_band"):
                    lo, hi = s.program.interval("tail_band", abs(t))
                    center += (
                        s.program.weight("tail_band")
                        * (lo + hi - 1)
                        * 1.04
                        * (1 + s.tweak("tail_thickness"))
                    )
                    taper += s.program.weight("tail_band") * (hi - lo - taper)
                if "taillamp" not in self.custom_lights:
                    for tag, size, d, mat in [
                        ("Rear fascia", 1.04 * (1 + s.tweak("tail_thickness")), 0.21, "seal"),
                        ("Tail lamps", 0.218, 0.36, "signal"),
                    ]:
                        y = w * 0.928 * t
                        z = center + size * (2 * ramp - 1) * taper
                        self.add(tag, mat, apron(y, z, d, 1.34))
                    if "tail_returns" in s.features:
                        self.tail_returns(center[-1, 0])
                    yy = w * (0.809 + 0.12 * t)
                    self.add("Rear reflectors", "signal", apron(yy, top + 1.12 + 0.32 * ramp, 0.182), True)
                self.add("Tailgate shut", "inset", apron(t * w * 0.8, line - 2.1 + 0.15 * ramp, 0.104))
            holder = top + 0.49 if front else low + (s.m.tail - low) * 0.46
            if front and "center_intake" in s.alignment:
                holder += s.alignment["center_intake"][3]
            plate = min(0.318 * w, 7.6)
            self.add(
                ("Front" if front else "Rear") + " plate bracket",
                "inset",
                apron(plate * t, holder + 3.61 * (ramp - 0.5), 0.46, 0.78),
            )
            self.add(
                ("Front" if front else "Rear") + " plate",
                "smoke",
                apron((plate - 0.243) * t, holder + 3.15 * (ramp - 0.5), 0.524, 0.27),
            )

    def headlights(self):
        s = self.s
        if s.lens is not None:
            (cx, cy, cz), (rx, ry, rz) = s.lens

            def lamp(radius, level, shift=(0, 0)):
                q = grid(-1, 1, 25)[:, None]
                t = grid(-1, 1, 24)
                xx = shift[0] + radius * q * np.sqrt(1 - t * t * 0.5)
                yy = shift[1] + radius * t * np.sqrt(1 - q * q * 0.5)
                face = xyz(
                    cx + xx * rx - 0.22 * yy * ry, cy + yy * ry, cz - xx * rz + 0.38 * (1 - xx**2 - yy**2)
                )
                return emboss(face, (0, 0, 1), level, 0.89)

            for tag, factor, offset, color in [
                ("Headlight surrounds", 1.0, 0.124, "body"),
                ("Headlight seals", 0.94, 0.203, "seal"),
                ("Light rings", 0.86, 0.283, "rim"),
                ("Optics", 0.804, 0.331, "optic"),
                ("Reflector", 0.416, 0.422, "smoke"),
            ]:
                self.add(tag, color, lamp(factor, offset), True)
            if "projector_optics" in s.features:
                for name, radius, level, color in [
                    ("Projector rims", 0.335, 0.47, "rim"),
                    ("Projector lenses", 0.273, 0.55, "glass"),
                    ("Projector cores", 0.157, 0.604, "smoke"),
                ]:
                    self.add(name, color, lamp(radius, level), True)
            for sign in (-1, 1):
                # Small paired light guides inside the lens, following the tangent seat.
                xx = sign * 0.382 + grid(-0.038, 0.038, 3)[:, None]
                yy = grid(-0.623, 0.623, 19)
                face = xyz(
                    cx + xx * rx - 0.22 * yy * ry, cy + yy * ry, cz - xx * rz + 0.38 * (1 - xx**2 - yy**2)
                )
                self.add("Light guide " + str(sign), "rim", emboss(face, (0, 0, 1), 0.478, 0.27), True)
                for edge in (-1, 1):
                    self.add(
                        "Running light %s %s" % (sign, edge),
                        "light",
                        lamp(0.077, 0.538, (sign * 0.382, edge * 0.538)),
                        True,
                    )
        else:
            for index, (size, depth, color) in enumerate([(0.064, 0.15, "seal"), (0.031, 0.23, "light")]):
                x = grid(s.m.axles[1] + 1.0, LENGTH - 5.0, 36)[:, None]
                t = 0.75 + grid(-size, size, 6)
                self.add("Headlights " + str(index), color, emboss(s.point(x, t), (0, 0, 1), depth), True)
    def lighting(self):
        s = self.s
        if "headlamp" not in self.custom_lights:
            self.headlights()
        c = s.m.axles[1] + s.m.tyres[1] + 0.86
        if c < LENGTH - 8.0:
            x = grid(c, c + 3.6, 15)
            self.add("Side repeaters", "inset", bead(s.flank(x, 0.772), 0.224), True)
        x = grid(s.cowl + 0.6, LENGTH - 4.9, 46)
        self.add(
            "Hood joins",
            "inset",
            bead(s.point(x, 0.536 - 0.102 * transition(x, s.cowl, LENGTH)), 0.085),
            True,
        )
        self.add("Hood edge", "inset", bead(s.point(x[-1], grid(-0.437, 0.437, 43)), 0.085))

    def build(self):
        body = self.s.body()
        panel_parts = []
        cutter = None
        if self.panel_specs:
            body, panel_parts, cutter = build_panel_parts(self.s, body, self.panel_specs)
        self.add("Panels", "body", body)
        self.wheels()
        trim_start = len(self.parts)
        self.windows()
        self.openings()
        self.lighting()
        if cutter is not None:
            # Existing raised seams must not fill a new recess.
            for i in range(trim_start, len(self.parts)):
                name, color, shape = self.parts[i]
                if (shape ^ cutter).volume() > 0:
                    if name.startswith(("Intake ", "Slat ")):
                        raise ValueError(f"panel recess overlaps {name}")
                    trimmed = shape - cutter
                    if trimmed.status() != md.Error.NoError or trimmed.volume() <= 0:
                        raise ValueError(f"panel recess consumes {name}")
                    self.parts[i] = (name, color, trimmed)
        for name, material, shape in panel_parts:
            self.add(name, material, shape)
        return self.parts
