"""Zeekr 001 Plus V8. Dimensions in mm, rear to front along X, Z up."""

# Millimetres. X rear to front, Z up. Independent cross sections based on the supplied elevations.
from functools import lru_cache
from scipy.interpolate import CubicSpline
import numpy as np
import manifold3d as m
from math import sin, cos, pi, sqrt
from scipy.interpolate import PchipInterpolator as P
M = m.Manifold


def union(parts):
    return M.batch_boolean(parts, m.OpType.Add)


def sub(a, parts):
    return M.batch_boolean([a, *parts], m.OpType.Subtract)


def box(c, s):
    return M.cube(s, True).translate(c)


def ball(c, s):
    return M.sphere(1, 32).scale(s).translate(c)


def hull(*a):
    return M.batch_hull(a)


def cyl(x, y, z, r, d, n=96):
    return M.cylinder(d, r, r, n, True).rotate((90, 0, 0)).translate((x, y, z))


def pair(o):
    return [o, o.mirror([0, 1, 0])]


def mesh(v, f):
    v = np.array(v, dtype='d')
    f = np.array(f, dtype='uint64')
    a, b, c = v[f].transpose(1, 0, 2)
    if (a * np.cross(b, c)).sum() < 0:
        f = f[:, ::-1].copy()
    h = M(m.Mesh64(v, f))
    assert h.status() == m.Error.NoError, h.status()
    return h


def loft(rings):
    n = len(rings[0])
    v = np.vstack(rings)
    f = []
    for i in range(len(rings) - 1):
        for j in range(n):
            a = i * n + j
            b = i * n + (j + 1) % n
            f.extend([[a, b, b + n], [a, b + n, a + n]])

    # triangulate planar end polygons
    for rev, r in enumerate([rings[0], rings[-1]]):
        r = np.array(r)
        k = np.argmax(abs(np.cross(r[1] - r[0], r[len(r) // 2] - r[0])))
        u = np.delete(r, k, 1)
        area = np.sum(u[:, 0] * np.roll(u[:, 1], -1) - u[:, 1] * np.roll(u[:, 0], -1))
        ix = np.arange(n)
        if area < 0:
            ix = ix[::-1]
        t = ix[m.triangulate([u[ix]])]
        if area < 0:
            t = t[:, ::-1]
        if n in (24, 30, 64, 80):
            t = np.array([q for i in range(n // 2 - 1) for q in [(i, i + 1, n - 1 - i),
                (i + 1, n - 2 - i, n - 1 - i)]])
        f.extend((t[::-1, ::-1] if rev == 0 else t + (len(rings) - 1) * n).tolist())
    return mesh(v, f)


def along(st):
    return loft([[(x, y, z) for y, z in r] for x, r in st])


def profile(points, t, axis=1, c=0):
    u = np.array(points, float)
    u = u if np.sum(u[:, 0] * np.roll(u[:, 1], -1) - u[:, 1] * np.roll(u[:, 0], -1)) > 0 else u[::-1].copy()
    q = m.CrossSection([u]).extrude(t)
    if axis == 1:
        return q.rotate((90, 0, 0)).translate((0, c + t / 2, 0))
    if axis == 0:
        return q.rotate((90, 0, 90)).translate((c - t / 2, 0, 0))
    return q.translate((0, 0, c - t / 2))


def curve(xy):
    return P(*np.array(xy).T)


def line(pts, r=0.22):
    spheres = [M.sphere(r, 12).translate(q) for q in pts]
    return union([hull(a, b) for a, b in zip(spheres, spheres[1:])])


def dual(r):
    return r + [(-y, z) for y, z in reversed(r)]


def grid(a, b, n):
    return np.linspace(a, b, n)


def make_parts():
    wheels = (23.8, 98.5)

    # Side elevation and transverse crown stations (millimetres).
    width = curve([(0, 19.5),
        (6, 22.55),
        (14, 23.97),
        (23, 24.34),
        (32, 23.86),
        (45, 22.96),
        (64, 22.63),
        (79, 22.95),
        (95, 23.82),
        (99, 23.93),
        (105, 23.39),
        (111, 22.63),
        (115, 21.42),
        (120, 18.97)])
    deck = curve([(0, 27.01),
        (9, 27.25),
        (27, 27.53),
        (45, 26.78),
        (68, 26.33),
        (82, 26.15),
        (89, 25.8),
        (98, 25.0),
        (105, 24.35),
        (111, 23.2),
        (115, 21.92),
        (118, 20.47),
        (120, 19.04)])

    def blend(a, b, x):
        t = np.clip((x - a) / (b - a), 0.0, 1.0)
        return t * t * (3.0 - 2.0 * t)

    @lru_cache(None)
    def side(x):
        w = float(width(x))
        h = float(deck(x))
        rear = np.exp(-((x - 23) / 12) ** 2)
        front = np.exp(-((x - 98.4) / 10.8) ** 2)
        arch = rear + front
        taper = blend(34, 47, x) * blend(88, 75, x)
        press = blend(33, 42, x) * blend(88, 78, x)
        k = blend(35, 84, x)

        # A rising spear below the door handle, broken at the wheel openings.
        z0 = 11.53 + 1.52 * k + 0.57 * taper
        ya = w - 0.45 - 1.08 * press
        z1 = 21.63 + 1.19 * rear + 0.48 * front + 1.23 * (1 - k)
        z1 = 0.5 * (z1 + h - 2.41 - sqrt((z1 - h + 2.41) ** 2 + 1.48))
        z0 = min(z0, z1 - 3.4)
        r = [(w - 2.8, 3.64),
            (w - 1.05, 4.24),
            (w - 0.89, 5.18),
            (w - 0.4, 5.52),
            (w - 0.32, 6.22),
            (w - 0.65, 6.51),
            (w - 1.06 + 0.73 * arch, 7.27),
            (w - 1.38 + 0.91 * arch, 8.34),
            (w - 1.29 + 0.88 * arch, 8.54 + 0.64 * taper),
            (w - 0.65 + 0.29 * arch + 0.26 * press, 8.98 + 1.01 * taper),
            (w - 0.54 + 0.24 * arch + 0.21 * press, 9.28 + 1.02 * taper),
            (w - 0.69 + 0.36 * arch - 0.56 * press, z0 - 1.25),
            (ya, z0 - 0.43),
            (ya - 0.12 * press, z0 - 0.1),
            (ya + 0.05 + 0.41 * press, z0 + 0.12),
            (w - 0.41 + 0.48 * press, z0 + 1.0),
            (w - 0.35 + 0.52 * press, z0 + 1.42),
            (w - 0.34 + 0.54 * press, z0 + 1.62)]

        # Raised beltline and deep scallop below the rear quarter.
        z2 = z0 + 1.62
        for f in [0.13, 0.25, 0.4, 0.55, 0.7, 0.84, 0.93, 1.0]:
            r.append((w + (-0.34 + 0.54 * press) * (1 - f) + 0.44 * arch * f - 0.32 * press * sin(pi * f), z2 + f * (z1 - z2)))
        w1 = r[-1][0]
        ridge = blend(23, 40, x) * blend(88.83, 76.15, x)
        r.extend([(w1 + 0.025 + 0.118 * ridge, z1 + 0.2), (w1 + 0.043 + 0.019 * ridge, z1 + 0.44)])

        # Crown over the tyres. The near-vertical part turns into a concave hood channel.
        lift = 0.89 * front + 0.24 * rear + 0.68 * blend(86, 108, x) * blend(118, 110, x)
        base = w1 + 0.06
        for u in grid(0.08, 1, 14):
            r.append((base - (base - w + 3.62) * u ** 1.95, z1 + 0.44 + (h + lift - z1 - 0.44) * (1 - (1 - u) ** 1.67)))
        valley = blend(82, 98, x) * blend(119, 110, x)
        for f, c in [(4.14, 0.91),
            (4.75, 0.59),
            (5.6, 0.18),
            (6.24, -0.08),
            (6.55, -0.16),
            (6.88, -0.11),
            (8, -0.035),
            (10, 0.03),
            (12, 0.1),
            (15, 0.08)]:
            r.append((w - f, h + lift * c - 0.48 * valley * max(0, 1 - abs(f - 6.55) / 3) - 0.012 * (w - f)))
        r.extend([(3.1, h - 0.03), (1.48, h)])

        # Reconstruct the front quarter as a continuous wheel shoulder, with an

        # independent crown by the longitudinal hood cut. No global smoothing.
        fender = blend(79.45, 95.3, x)
        if fender > 0:
            crown = 1.21 * np.exp(-((x - 99.4) / 11.9) ** 2) + 0.2 * np.exp(-((x - 108.0) / 6.1) ** 2)
            zpeak = h + crown
            peak = w - 4.46
            zbase = 16.12 + 0.82 * np.exp(-((x - 98) / 12) ** 2)
            lateral = 0.12 + 0.24 * front
            local = []
            for j, (y0, z) in enumerate(r[:18]):
                v = (z - 4) / 12.8
                y = w + lateral - 0.79 * (1 - v) ** 2
                local.append((y - 0.84 * blend(7.48, 4.4, z), z))
            for u in grid(0, 1, 10)[1:]:
                z = z2 + (zbase - z2) * u
                local.append((w + lateral - 0.79 * (1 - (z - 4) / 12.8) ** 2, z))

            # Cubic Bezier from arch lip into the upper shoulder
            for u in grid(0.0, 1.0, 17)[1:]:
                v = 1 - u
                y = peak + (w + lateral - peak) * (v ** 3 + 3 * v * v * u + 3 * v * u * u * 0.65)
                z = zbase + (zpeak - zbase) * (3 * u * v * v * 0.64 + 3 * u * u * v + u ** 3)
                local.append((y, z))
            seat = 15.28 - 2.2 * blend(93, 116, x)
            for u in grid(0.0, 1.0, 7)[1:]:
                local.append((peak + (seat - peak) * u, zpeak - (crown + 0.32) * (3 * u * u - 2 * u ** 3)))
            for u in [0.14, 0.3, 0.56, 0.81, 1]:
                local.append((seat + (1.48 - seat) * u, h - 0.32 + 0.32 * (1 - (1 - u) ** 2) + 0.07 * sin(pi * u)))
            assert len(local) == len(r), (len(local), len(r))
            r = [(a + (c - a) * fender, b + (d - b) * fender) for (a, b), (c, d) in zip(r, local)]
        if x > 94:
            Y, Z = np.asarray(r).T
            z = Z.copy()
            hcap = cap_table(x, Y)
            gauge = 3.21
            correction = np.maximum(0.0, 1.0 - abs(Z - hcap) / gauge)
            roof = np.minimum(Z, hcap) - gauge * 0.25 * correction ** 2
            z += (roof - Z) * blend(17.8, 21.32, Z) * blend(118.03, 115.63, x) * blend(94, 102, x) * blend(24.55, 21.76, Y)
            r = list(zip(Y, z))
        return r

    # Sweep the arch flare into the panel in radial coordinates. Densify the

    # transverse curves along arc length so the changing highlight has no seam.

    @lru_cache(None)
    def skin(x):
        old = np.asarray(side(x))
        if x < 15:
            blendback = blend(15, 8, x)
            taper = np.array([(4, -1.04),
                (6, -0.67),
                (8, -0.29),
                (13, -0.1),
                (15.3, -0.02),
                (15.8, 0.06),
                (16.27, -0.13),
                (18.7, -0.57),
                (20.4, -0.51),
                (22.2, 0.0),
                (24, 0.23),
                (26, -1.55)])
            old[:27, 0] += (float(width(x)) + np.interp(old[:27, 1], *taper.T) - old[:27, 0]) * blendback

        # The upper edge loses its hard crease just before the front axle.
        uv = old[:42]
        param = np.r_[0.0, np.cumsum(np.hypot(*np.diff(uv, axis=0).T))]
        f = CubicSpline(param, uv, axis=0)
        samples = np.sort(np.r_[param, (param[:-1] + param[1:]) * 0.5, param[:21] * 0.75 + param[1:22] * 0.25])
        panel = f(samples)

        # Keep the crisp pressed door folds away from the tyres.
        crisp = max(blend(33, 37, x) * blend(89, 81, x), blend(12, 4, x))
        if crisp:
            linear = np.column_stack([np.interp(samples, param, uv[:, i]) for i in [0, 1]])
            panel += crisp * (linear - panel)
        Y, Z = panel.T
        rad = np.hypot(x - (98.5 if x > 60 else 23.8), Z - 10.24)
        flare = 0.38 * blend(14.26, 11.17, rad) + 0.082 * np.exp(-((rad - 11.13) / 0.48) ** 2)
        rear_turn = blend(43.0, 29.0, x) * blend(10.0, 18.0, x)
        target = float(width(x)) + 0.25 - 0.0105 * (Z - 19.4) ** 2
        Y += rear_turn * (target - Y) * blend(6, 13, Z) * blend(25.65, 20.6, Z)
        Y += flare * blend(4, 6, Z)
        panel = np.concatenate([panel, old[42:]], axis=0)
        return list(map(tuple, panel))

    def sy(x, z):
        r = skin(x)[:104]
        return np.interp(z, [a[1] for a in r], [a[0] for a in r])

    def top(x, y):
        r = side(x)[27:][::-1]
        z = np.interp(y, [a[0] for a in r], [a[1] for a in r])
        return min(z, float(cap_table(x, np.asarray([y], float))[0])) if x > 110 else z

    def symXY(points, z0, z1):
        return profile(points + [(x, -y) for x, y in points[::-1]], z1 - z0, 2, (z1 + z0) / 2)

    # Continuous nose cut and bumper trim use the same family of front sections.
    noseLine = curve([(0, 119.34),
        (4, 119.63),
        (5, 119.13),
        (8, 118.56),
        (11.55, 119.32),
        (13.1, 119.52),
        (14, 119.31),
        (16.55, 119.13),
        (17.68, 119.26),
        (18.6, 118.92),
        (20, 118.07),
        (21, 116.89),
        (22, 115.18),
        (23.5, 112.06),
        (25, 107.83),
        (28, 100.21),
        (35, 79.3)])

    def nose(y, z):
        u = abs(y) / 20
        return noseLine(z) - (1.34 * u ** 2 + 1.05 * u ** 4 + 0.87 * u ** 8) * (1.0 - 0.28 * blend(19.4, 24.4, z))

    def cap_table(x, y):
        lo = np.full_like(y, 17.8)
        hi = np.full_like(y, 32.0)
        for _ in range(22):
            md = 0.5 * (lo + hi)
            ok = nose(y, md) > x
            lo[ok] = md[ok]
            hi[~ok] = md[~ok]
        return lo

    def front_limit():
        zz = grid(1.0, 30.0, 152)
        return loft([[(x, y, z) for x, z in zip(nose(y, zz), zz)] + [(-2, y, 30.0),
            (-2, y, 1.0)] for y in grid(-25, 25, 165)])

    # Tailgate envelope. z stations encode the inflection under the lamp, then the bumper.
    aft_x = curve([(0, 3.46),
        (4, 2.81),
        (5.4, 1.87),
        (7.6, 0.96),
        (8.64, 0.66),
        (12.4, 0.87),
        (14.9, 0.62),
        (15.64, 0.53),
        (16.19, 0.84),
        (17.4, 1.54),
        (19.48, 2.03),
        (20.1, 1.98),
        (21.42, 1.18),
        (22.49, 0.94),
        (24.53, 1.07),
        (25.62, 1.34),
        (26.48, 2.09),
        (27.8, 5.7),
        (32, 7.8)])

    def aft(y, z):
        u = abs(y) / 20
        return aft_x(z) + (0.67 * u ** 2 + 0.48 * u ** 4 + 1.58 * u ** 12) * (1 + 0.12 * blend(20, 25, z))

    def rear_limit():
        zz = grid(1.0, 30.0, 163)
        return loft([[(x, y, z) for x, z in zip(aft(y, zz), zz)] + [(125, y, 30),
            (125, y, 1)] for y in grid(-25.4, 25.4, 171)])
    shell = along([(x, dual(skin(x))) for x in grid(0.18, 120.5, 429)]) ^ rear_limit() ^ front_limit()
    shell = sub(shell, [a for x in wheels for a in pair(cyl(x, 21.2, 10.24, 10.96, 12.5))])

    # The greenhouse is a separate loft, with a narrow reveal along the sill.
    ht = curve([(7, 26.96),
        (12, 28.71),
        (18, 32.46),
        (22, 35.29),
        (28, 36.55),
        (44, 37.98),
        (57, 38.27),
        (63, 37.92),
        (68, 37.07),
        (74, 34.52),
        (80, 31.22),
        (88, 26.64),
        (90.5, 25.44),
        (92, 25.24)])
    bw = curve([(7, 16.4), (13, 19), (30, 20.64), (52, 20.15), (76, 20.1), (88, 18.25), (92, 17.12)])

    def cab(x):
        w = float(bw(x))
        h = float(ht(x))
        b = float(deck(x)) - 0.53
        d = h - b
        return [(w - 0.45, b - 1.55),
            (w, b - 0.23),
            (w + 0.06, b),
            (w + 0.015, b + 0.1 * d),
            (w - 0.12 * d, b + 0.36 * d),
            (w - 0.287 * d, b + 0.76 * d),
            (w - 0.367 * d, b + 0.89 * d),
            (w - 0.435 * d, b + 0.95 * d),
            (w - 0.52 * d, b + 0.972 * d),
            (w - 0.64 * d, b + 0.985 * d),
            (6, h - 0.05 * d / 12),
            (2, h)]

    def gside(x, t):
        r = cab(x)[2:9]
        z = r[0][1] + t * (float(ht(x)) - r[0][1])
        return (float(np.interp(z, [a[1] for a in r], [a[0] for a in r])), z)

    def ctop(x, y):
        r = cab(x)[3:][::-1]
        return float(np.interp(y, [a[0] for a in r], [a[1] for a in r]))
    cabin = along([(x, dual(cab(x))) for x in grid(7, 92, 218)])

    # Genuine recessed side windows and proud weatherstrips

    # Sloping pillars. Let the B-pillar lean rearward and the C-pillar sweep forward.
    windows = []
    pockets = []
    outlines = []

    def pane(a, b, shape, da, db):
        fn = P(np.array(shape)[:, 0], np.array(shape)[:, 1:], axis=0)

        def panel(off, depth):
            rows = []
            for u in grid(a, b, int((b - a) * 2.6) + 16):
                lo, hi = fn(u)
                dx = da + (db - da) * (u - a) / (b - a)
                path = []
                for t in grid(lo, hi, 12):
                    x = u + t * dx
                    y, z = gside(x, t)
                    path.append((x, y, z))
                rows.append([(x, y + off, z) for x, y, z in path] + [(x, y - depth, z) for x, y, z in path[::-1]])
            return loft(rows)
        outlines.extend(((u, lo, hi, da + (db - da) * (u - a) / (b - a)) for u, lo, hi in shape))
        windows.extend(pair(panel(-0.344, 1.67)))
        pockets.extend(pair(panel(0.72, 1.07)))

    # The quarter glass rises off the belt and tucks into a broad rear pillar.

    # Both pillars use the same rake as the adjoining edges of their panes.
    pane(23.58, 31.58, [(23.58, 0.288, 0.341),
        (23.91, 0.242, 0.427),
        (24.65, 0.206, 0.516),
        (26, 0.172, 0.615),
        (28.38, 0.132, 0.686),
        (31.58, 0.102, 0.725)], 3.17, 5.03)
    pane(32.68, 53.09, [(32.68, 0.098, 0.733),
        (37, 0.085, 0.751),
        (44, 0.078, 0.764),
        (50, 0.074, 0.769),
        (53.09, 0.073, 0.77)], 5.03, -2.55)
    pane(56.02, 84.35, [(56.02, 0.072, 0.769),
        (59, 0.071, 0.766),
        (62.4, 0.071, 0.755),
        (65.5, 0.072, 0.732),
        (68.7, 0.073, 0.697),
        (73, 0.08, 0.649),
        (78, 0.108, 0.555),
        (82, 0.162, 0.439),
        (84.35, 0.24, 0.316)], -2.55, -0.58)

    # One continuous weatherstrip across all three side windows, including

    # the pillars. Roll its ends around the quarter window and mirror base.

    def surround():
        pts = np.array([(23.142, 0.306, 0.313, 3.17),
            (23.245, 0.274, 0.343, 3.17)] + [(u, lo - 0.038, hi + (0.05 if u == 23.58 else 0.031), dx) for u, lo, hi, dx in outlines] + [(84.78, 0.222, 0.329, -0.58),
            (85.18, 0.262, 0.293, -0.58)])
        fn = P(pts[:, 0], pts[:, 1:], axis=0)
        rows = []
        for u in np.unique(np.r_[grid(23.142, 85.18, 261), pts[:, 0]]):
            lo, hi, dx = fn(u)
            path = []
            for t in grid(lo, hi, 15):
                x = u + dx * t
                y, z = gside(x, t)
                path.append((x, y, z))
            rows.append([(x, y + 0.101, z) for x, y, z in path] + [(x, y - 0.79, z) for x, y, z in path[::-1]])
        return loft(rows)
    rims = pair(surround())

    def wind(a, b, wa, wb, curve):
        rows = []
        for u in grid(0, 1, 60):
            base = a + (b - a) * u
            w = wa + (wb - wa) * u
            r = []
            for y in grid(-w, w, 40):
                x = base + curve * (y / w) ** 2 * (0.61 + 0.39 * u)
                r.append((x, y, ctop(x, abs(y))))
            rows.append([(x, y, z + 0.12) for x, y, z in r] + [(x, y, z - 1.12) for x, y, z in reversed(r)])
        return loft(rows)
    winds = [wind(67.65, 89.24, 14.13, 16.68, -2.45), wind(10.48, 22.86, 16.67, 14.26, 1.2), wind(25.2, 65.84, 13.12, 13.21, -1.2)]
    body = union([shell, cabin])

    # Etched door shut lines and hood creases
    cuts = []
    for coords in [[(32.84, 26.68),
        (32.98, 25.01),
        (33.41, 23.37),
        (35.21, 19.79),
        (36.3, 15.52),
        (37.5, 7.22)], [(54.2, 26.03),
        (54.38, 22),
        (54.53, 16),
        (54.48, 7.22)], [(84.75, 25.42),
        (85.6, 23),
        (86.55, 19.3),
        (86.3, 14.8),
        (85.33, 7.22)], [(37.5, 7.22),
        (55, 7.22),
        (72, 7.22),
        (85.33, 7.22)]]:
        points = []
        for (x, z), (u, k) in zip(coords, coords[1:]):
            for t in grid(0, 1, int(np.hypot(u - x, k - z) * 1.6) + 2)[:-1]:
                X = x + (u - x) * t
                Z = z + (k - z) * t
                points.append((X, sy(X, Z) - 0.055, Z))
        X, Z = coords[-1]
        points.append((X, sy(X, Z) - 0.055, Z))
        cuts.extend(pair(line(points, 0.245)))
    for s in [1, -1]:
        cuts.append(line([(x, s * y, top(x, y)) for x, y in zip(grid(89, 114.75, 40), grid(15.41, 13.46, 40))], 0.22))
    cuts.append(line([(114.75 + 1.52 * (1 - (y / 13.46) ** 2), y, top(114.75 + 1.52 * (1 - (y / 13.46) ** 2), abs(y))) for y in grid(-13.46, 13.46, 32)], 0.215))
    flap = []
    for a in grid(0, 2 * pi, 64):
        X = 18.25 + 2.77 * np.sign(cos(a)) * abs(cos(a)) ** 0.52
        Z = 22.98 + 1.86 * np.sign(sin(a)) * abs(sin(a)) ** 0.52
        flap.append((X, sy(X, Z) - 0.036, Z))
    cuts.append(line(flap, 0.15))
    body = sub(body, cuts)

    # Set the glass below the surrounding frames instead of painting the skin
    frames = sub(union(rims), pockets)
    glass = union(windows)
    body = sub(body, pockets + winds)
    glass = union([glass] + [a.translate((0, 0, -0.29)) for a in winds])

    # Car colours used only by the presentation copy
    paint = {'metal': '323c49', 'rim': '525b65', 'lip': '222934', 'trim': '11151d', 'rubber': '1c2025', 'carbon': '30363d', 'glass': '111e2b', 'gold': 'f6c21b', 'red': 'eb2339', 'white': 'f4fcff', 'disc': '606771'}
    parts = []

    def add(mat, name, obj, mirror=False):
        if mirror:
            obj = union(pair(obj))
        assert obj.volume() > 1e-05, (name, obj.volume())
        parts.append((name, mat, obj))

    # Swept bezels and ducts, with real recesses in the one-piece print.

    def band(st, front, back, full=False):
        tab = np.array(st)
        lo, hi = (tab[0, 0], tab[-1, 0])
        fn = P(tab[:, 0], tab[:, 1:])
        ys = np.unique(np.r_[grid(lo, hi, int((hi - lo) * 3.6) + 4), tab[:, 0]])
        if full:
            ys = np.r_[-ys[:0:-1], ys]
        rings = []
        for y in ys:
            z = np.linspace(*fn(abs(y)), 12)
            x = nose(y, z)
            rings.append([(u + front, y, t) for u, t in zip(x, z)] + [(u - back, y, t) for u, t in zip(x[::-1], z[::-1])])
        return loft(rings)
    fascia = [(0, 13.69, 17.32),
        (9, 13.62, 17.47),
        (15, 13.87, 17.71),
        (18.8, 14.12, 17.96),
        (20.8, 14.43, 17.82),
        (21.53, 15.02, 17.46),
        (21.8, 15.48, 16.59)]
    cooling = [(0, 5.01, 11.37), (6, 5.18, 11.05), (10, 5.36, 9.44), (14.7, 5.6, 7.29), (16.56, 5.94, 6.56)]
    cheek = [(12.1, 5.05, 5.51),
        (14, 5.17, 7.7),
        (16.1, 5.36, 12.85),
        (17.3, 5.2, 13.32),
        (20.1, 5.0, 13.15),
        (21, 4.71, 11.8),
        (21.88, 5.0, 8)]

    # Patch in tailgate coordinates. Positive offsets point away from the car.

    def rearpatch(st, dist, depth, full=True):
        data = np.array(st)
        fn = P(data[:, 0], data[:, 1:])
        ys = np.unique(np.r_[data[:, 0], grid(data[0, 0], data[-1, 0], int(4.7 * (data[-1, 0] - data[0, 0])) + 4)])
        if full:
            ys = np.r_[-ys[:0:-1], ys]
        out = []
        for y in ys:
            z = grid(*fn(abs(y)), 12)
            x = aft(y, z)
            out.append([(u - dist, y, v) for u, v in zip(x, z)] + [(u + depth, y, v) for u, v in zip(x[::-1], z[::-1])])
        return loft(out)
    lamp = [(0, 22.18, 25.99),
        (13.5, 22.06, 25.91),
        (18.0, 21.93, 25.7),
        (20.24, 21.75, 25.37),
        (21.1, 21.84, 25.06),
        (22.36, 22.45, 24.78),
        (22.82, 23.23, 24.44)]
    platewell = [(0, 9.21, 14.44), (8.37, 9.22, 14.37), (11.57, 9.22, 13.14), (16.57, 9.44, 10.04)]
    basewell = [(0, 8.73, 15.57),
        (12.1, 8.69, 15.54),
        (18.4, 8.32, 15.58),
        (20.19, 8.24, 15.14),
        (21.14, 8.58, 13.37),
        (21.61, 9.23, 11.66)]
    gate = []

    # True U-shaped hatch shut, with V-cut returns at both taillights
    for sygn in [-1, 1]:
        edge = [(0, 16.98),
            (10.98, 16.98),
            (13.21, 17.1),
            (14.5, 17.34),
            (15.11, 17.72),
            (15.93, 18.88),
            (16.71, 20.66),
            (17.49, 22.12)]
        pts = []
        for (y0, z0), (y1, z1) in zip(edge, edge[1:]):
            for t in grid(0, 1, int(np.hypot(y1 - y0, z1 - z0) * 2.1) + 3)[:-1]:
                y = sygn * (y0 + (y1 - y0) * t)
                z = z0 + (z1 - z0) * t
                pts.append((float(aft(y, z)) + 0.041, y, z))
        gate.append(line(pts, 0.208))
    body = sub(body, [band(fascia, 1.45, 2.13, True), band(cooling, 1.23, 1.87, True), *pair(band(cheek, 1.45, 1.64)), rearpatch(lamp, 1.4, 2.26), rearpatch(basewell, 1.28, 2.91), *gate])
    add('trim', 'Headlamp recess', band(fascia, -0.48, 2.91, True))
    add('trim', 'Radiator intake', band(cooling, -0.83, 2.56, True))
    add('trim', 'Air curtains', band(cheek, -0.49, 2.66), True)
    for i in range(3):
        u = 12.32 - 2.04 * i
        h = 6.04 + 1.27 * i
        add('carbon', 'Lower grille blade ' + str(i), band([(0, h, h + 0.39),
            (u, h + 0.22, h + 0.56)], -0.34, 1, True))
    for i in range(1, 8):
        y = i * 1.59
        h = 10.8 - 0.042 * y * y
        add('lip', 'Intake vane ' + str(i), band([(y - 0.15, 5.36, h),
            (y + 0.15, 5.36, h)], -0.48, 1.1), True)
    add('carbon', 'Lens surround', band([(10.04, 14.35, 16.42),
        (12.6, 14.26, 16.94),
        (18.92, 14.65, 17.44),
        (20.6, 15.14, 17.31),
        (20.94, 15.7, 16.92)], -0.22, 1.42), True)
    for j in range(5):
        y = 11.14 + 1.93 * j
        z = 15.17 + 0.115 * j
        add('disc', 'Projector ' + str(j), band([(y - 0.82, z - 0.46, z + 1.14),
            (y + 0.82, z - 0.33, z + 1.18)], 0.018, 0.82), True)
        add('white', 'Matrix ' + str(j), band([(y - 0.59, z - 0.12, z + 0.84),
            (y + 0.59, z - 0.08, z + 0.9)], 0.135, 0.39), True)
    add('lip', 'Eyebrow', band([(0, 17.2, 17.57),
        (8, 17.31, 17.76),
        (16, 17.64, 18.09),
        (20, 17.84, 18.23),
        (21.5, 17.25, 17.6)], 0.18, 0.94, True))
    add('rim', 'Grille lower fillet', band([(0, 13.53, 13.84),
        (8, 13.44, 13.76),
        (19.8, 14.01, 14.34)], 0.1, 0.75, True))
    add('trim', 'Plate mount', box((119.21, 0, 12.15), (1.03, 12.85, 3.21)))
    for j in range(2):
        b = 10.28 + j * 1.44
        add('gold', 'Corner blade ' + str(j), band([(17.86, b - 0.41, b + 0.01),
            (20.55, b + 0.19, b + 0.67)], 0.06, 1.03), True)
    add('carbon', 'Outboard fin', band([(13.82, 5.28, 5.67),
        (17.91, 6.69, 7.3),
        (20.64, 8.2, 8.89),
        (21.48, 8.64, 9.32)], 0.25, 1.22), True)

    # Hood spears and two daylight conductors on each fender.

    def ribbon(trace, rise, thickness):
        return along([(x, [(y + delta, top(x, y + delta) + z) for delta, z in [(-b, -thickness),
            (b, -thickness),
            (b, rise * 0.52),
            (0.63 * b, rise),
            (-0.65 * b, rise),
            (-b, rise * 0.52)]]) for x, y, b in trace])

    # Negative lamp bed, tapered into the fender crown

    def seat_section(t):
        x = 104.94 + 10.26 * t
        y = 19.14 - 1.09 * t - 1.1 * t * t * t
        w = 0.22 + 1.45 * sin(pi * t) ** 0.59
        return (x, y, w)
    bed = [seat_section(t) for t in grid(0, 1, 64)]
    socket = ribbon(bed, 0.74, 0.41)
    body = sub(body, pair(socket))
    add('trim', 'Forked running lamp socket', ribbon(bed, 0.097, 0.82).translate((0, 0, -0.17)), True)
    for i in [0, 1]:
        path = []
        for t in grid(0, 1, 44):
            x = 105.75 + 0.48 * i + 8.7 * t
            y = 19.75 - 1.36 * i - 1.04 * t - 0.99 * t ** 3
            path.append((x, y, 0.115 + 0.273 * sin(t * pi) ** 0.63))
        bezel = ribbon([(x, y, b * 1.8) for x, y, b in path], 0.068, 1.13)
        add('trim', 'DRL surround ' + str(i), bezel, True)
        add('white', 'DRL conductor ' + str(i), ribbon(path, 0.206, 0.89), True)

    # Slim fender insert behind the front wheel, flush with the quarter.

    def insert(x0, x1, z0, h, d):
        return along([(x, [(sy(x, z0) - 0.83, z0),
            (sy(x, z0) + d, z0),
            (sy(x, z0 + h) + d, z0 + h),
            (sy(x, z0 + h) - 0.83, z0 + h)]) for x in grid(x0, x1, 12)])
    add('lip', 'Fender blade', insert(87.02, 90.51, 17.03, 0.82, 0.09), True)
    add('disc', 'Fender blade inlay', insert(87.62, 89.33, 17.35, 0.26, 0.19), True)
    add('carbon', 'Hood badge', ribbon([(113.07, 0, 1.21),
        (114.22, 0, 1.03),
        (114.91, 0, 0.31)], 0.245, 1.15))
    add('gold', 'Badge inlay', ribbon([(113.34, 0, 0.69), (113.85, 0, 0.63), (114.46, 0, 0.13)], 0.36, 1.15))

    # Continuous splitter that follows the same projected nose radius.
    split = [(107.63, 22.34), (111.4, 22.51), (114.36, 22.22), (115.83, 21.76)]
    for y in grid(21.38, 0.2, 36):
        split.append((float(nose(y, 4)) + 0.19, y))
    add('lip', 'Split chin', symXY(split, 3.26, 4.82))
    add('gold', 'Front lip piping', band([(0, 3.86, 4.43),
        (11, 3.88, 4.52),
        (18, 3.96, 4.62),
        (21.37, 4.08, 4.76)], 0.52, 0.76, True))

    # Recessed smoked light housing, segmented red optics and swept returns.
    add('trim', 'Lamp housing', rearpatch(lamp, -0.32, 2.93))
    add('carbon', 'Tinted lens', rearpatch([(0, 22.99, 25.33),
        (9, 22.95, 25.24),
        (16, 22.79, 25.12),
        (19, 22.68, 24.89)], -0.108, 0.91))
    add('red', 'Light ribbon', rearpatch([(0, 24.85, 25.24),
        (10.2, 24.83, 25.22),
        (16.2, 24.65, 25.06),
        (19.58, 24.42, 24.9)], 0.106, 0.86))
    for j in range(8):
        y1 = 6.03 + 1.64 * j
        z = 23.45 - 0.24 * (j / 7) ** 2
        for k in range(2):
            t = y1 + 0.48 * k
            add('red', 'Prism ' + str(j) + '-' + str(k), rearpatch([(t, z, z + 0.82),
                (t + 0.27, z + 0.01, z + 0.82),
                (t + 0.34, z + 0.08, z + 0.69)], 0.151, 0.87, False), True)

    # Side wrap reads as a chevron in side view and a bar at the rear.

    def hook(ys, zs, dx):
        r = []
        for z, y, b in zip(zs, ys, dx):
            row = [(aft(v, z) - 0.29, v, z) for v in grid(y - b, y + b, 10)]
            r.append(row + [(x + 1.5, v, z) for x, v, z in row[::-1]])
        return loft(r)
    add('red', 'Return chevron', hook([21.04, 20.91, 20.46, 20.14, 20.43, 20.87, 21.02], [21.84, 22.19, 22.89, 23.42, 24.07, 24.81, 25.33], [0.31, 0.39, 0.44, 0.46, 0.42, 0.38, 0.31]), True)
    add('trim', 'Side lens', rearpatch([(20.7, 21.97, 25.08),
        (21.69, 22.18, 25.26),
        (22.55, 22.56, 25.34),
        (22.88, 23.63, 24.94)], 0.006, 2.72, False), True)
    add('carbon', 'Outer smoked return', rearpatch([(21.06, 23.22, 24.99),
        (21.72, 22.91, 24.95),
        (22.53, 23.88, 24.85)], 0.14, 0.94, False), True)
    add('lip', 'Lower hatch recess', rearpatch([(0, 18.56, 21.22),
        (12, 18.49, 21.18),
        (15.02, 18.73, 21.04),
        (15.93, 20.35, 20.86)], 0.095, 0.83))

    # A slim curved aerofoil hugs the hatch; the end plates follow the upper contour.

    def foil(y):
        u = abs(y) / 20.2
        x = 0.32 + 0.57 * u * u + 2.12 * u ** 6
        z = 29.21 + 0.21 * u * u + 0.28 * u ** 6
        return (x, z)

    def wing_row(y):
        x, z = foil(y)
        return [(x + a, y, z + b) for a, b in [(0, 0.22),
            (0.19, -0.28),
            (1.1, -0.53),
            (4.79, -0.58),
            (6.31, -0.42),
            (6.67, -0.16),
            (6.26, 0.019),
            (3.47, 0.092),
            (1.24, 0.34),
            (0.31, 0.39)]]
    add('carbon', 'Curved rear spoiler', loft([wing_row(y) for y in grid(-20.5, 20.5, 105)]))
    add('gold', 'Spoiler piping', loft([[(foil(y)[0] + dx, y, foil(y)[1] + dz) for dx, dz in [(-0.057, 0.17),
        (0.09, 0.082),
        (0.71, 0.22),
        (0.72, 0.44),
        (0.03, 0.42)]] for y in grid(-20.36, 20.36, 105)]))
    add('trim', 'Spoiler bracket', profile([(1.63, 25.37),
        (6.71, 25.63),
        (5.85, 26.82),
        (4.88, 27.3),
        (5.04, 28.92),
        (2.65, 28.96),
        (3.24, 27.63)], 1.18, 1, 10.21), True)
    add('carbon', 'Wing tip', profile([(2.57, 29.79),
        (4.57, 28.86),
        (8.79, 27.97),
        (10.37, 28.43),
        (9.54, 29.53),
        (6.31, 30.04)], 0.74, 1, 20.12), True)
    add('gold', 'Wing corner accent', profile([(2.82, 29.8),
        (3.42, 29.53),
        (6.81, 29.78),
        (6.42, 30.03)], 0.34, 1, 20.5), True)

    # Offset rear roof blade and the high stop light.
    add('trim', 'Roof lip', along([(x, dual([(w, b),
        (w, h)])) for x, w, b, h in [(18.25, 14.8, 35.33, 35.73),
        (18.94, 15.65, 35.13, 35.95),
        (21.44, 15.98, 35.04, 36.2),
        (25.84, 15.13, 34.77, 36.57)]]))
    add('red', 'Brake strip', box((18.44, 0, 35.55), (0.49, 17.78, 0.32)))

    # Recessed number plate, slant vents, lower rim and finned diffuser.
    add('lip', 'Bumper insert', rearpatch(basewell, -0.34, 3.26) - rearpatch(platewell, 0.42, 1.57))
    add('trim', 'Plate recess', rearpatch(platewell, -1.19, 2.11))
    add('carbon', 'Number plate', box((1.78, 0, 11.83), (0.94, 12.76, 3.98)))
    add('carbon', 'Rear number plate bevel', rearpatch([(7.12, 9.48, 14.13),
        (8.16, 9.43, 14.16),
        (10.24, 9.46, 13.07),
        (14.78, 9.47, 9.84)], -0.88, 1.71, False), True)
    add('carbon', 'Lower corner return', rearpatch([(15.74, 5.57, 6.23),
        (17.49, 4.78, 5.4),
        (19.98, 4.76, 5.2),
        (21.74, 5.86, 6.39)], 0.26, 2.04, False), True)
    add('red', 'Lower reflector', rearpatch([(9.16, 6.18, 6.59),
        (13.24, 6.23, 6.54)], 0.427, 0.5, False), True)
    add('trim', 'Bumper lip', rearpatch([(0, 8.28, 8.91),
        (14.6, 8.11, 8.79),
        (20.8, 7.96, 8.54)], 0.21, 0.88))
    for i in range(2):
        z = 11.84 + i * 1.39
        add('gold', 'Vent bar ' + str(i), rearpatch([(17.33, z + 0.04, z + 0.47),
            (19.72, z + 0.18, z + 0.63)], 0.012, 0.91, False), True)
    add('trim', 'Rear air blade', rearpatch([(17.12, 9.06, 9.45),
        (18.08, 9.19, 10.33),
        (20.62, 12.32, 13.55)], 0.078, 1.25, False), True)
    add('trim', 'Raised diffuser', rearpatch([(0, 4.08, 7.69),
        (12, 4.16, 7.57),
        (14.3, 4.27, 7.18),
        (18.42, 4.66, 5.48),
        (20.03, 4.76, 5.11)], 0.34, 2.27))
    add('gold', 'Diffuser accent', rearpatch([(0, 7.01, 7.55),
        (12, 6.99, 7.54),
        (14.78, 6.59, 7.14),
        (17.83, 4.92, 5.55),
        (18.81, 4.73, 5.26)], 0.58, 0.91))
    for j in range(3):
        add('carbon', 'Strake ' + str(j), profile([(0.92 + 0.25 * j, 6.82),
            (1.01 + 0.32 * j, 4.4),
            (2.84, 3.58),
            (11.2, 3.32),
            (13, 4.93),
            (6.33, 6.71)], 0.56, 1, 3.98 + j * 4.33), True)
    add('trim', 'Logo plinth', rearpatch([(0, 23.09, 24.97), (5.62, 23.08, 24.9)], 0.19, 0.92))

    def lettering():
        paths = [[[(-0.58, 0.76),
            (0.58, 0.76),
            (-0.58, -0.76),
            (0.58, -0.76)]], [[(0.56, 0.76),
            (-0.53, 0.76),
            (-0.53, -0.76),
            (0.56, -0.76)], [(-0.53, 0),
            (0.42, 0)]], None, [[(-0.54, 0.76),
            (-0.54, -0.76)], [(0.57, 0.76),
            (-0.49, 0),
            (0.57, -0.76)]], [[(-0.53, -0.76),
            (-0.53, 0.76),
            (0.37, 0.76),
            (0.54, 0.56),
            (0.54, 0.21),
            (0.37, 0.01),
            (-0.53, 0.01)], [(-0.05, 0.01),
            (0.6, -0.76)]]]
        paths[2] = paths[1]
        strokes = []
        for i, letter in enumerate(paths):
            for points in letter:
                strokes.append(line([(float(aft(1.92 * (i - 2) + y, 23.98 + z)) - 0.253, 1.92 * (i - 2) + y, 23.98 + z * 0.84) for y, z in points], 0.144))
        return union(strokes)
    add('rim', 'Rear badge', lettering())
    add('carbon', 'Sills', along([(x, [(21, 3.48),
        (w, 3.34),
        (w + 0.43, 4.15),
        (w - 0.54, 5.83),
        (21, 5.58)]) for x, w in [(34, 23.29),
        (40, 23.48),
        (82, 23.26),
        (88, 23.08)]]), True)
    add('gold', 'Sill pinstripe', along([(x, [(22.88, 3.73),
        (w, 3.71),
        (w + 0.14, 4.27),
        (22.88, 4.31)]) for x, w in [(35, 23.71),
        (41, 23.95),
        (82, 23.8),
        (87, 23.49)]]), True)
    for j, x in enumerate([38, 59]):
        add('carbon', 'Flush handle ' + str(j), hull(*[cyl(a, sy(a, 20.75), 20.75, 0.432, 0.79, 24) for a in [x - 1.95, x + 1.95]]), True)
    add('trim', 'Mirror support', hull(ball((81, 19.95, 25.38),
        (1.79, 1.28, 0.68)), ball((79.39, 24.74, 27.11),
        (1.15, 1.11, 0.69))), True)
    add('lip', 'Mirror housing', ball((79.44, 24.52, 27.81), (2.42, 2.36, 1.29)), True)
    add('white', 'Mirror indicator', ball((80.51, 26.19, 27.97), (0.98, 0.5, 0.18)), True)
    add('rim', 'Mirror insert', ball((77.81, 24.62, 27.89), (0.48, 1.66, 0.82)), True)
    add('glass', 'Glazing', glass)
    add('trim', 'Window surrounds', frames)
    add('metal', 'Body panels', body)

    # Radial tyre cross-section, inset rims, staggered split spokes and calipers
    for j, x in enumerate(wheels):
        z = 10.24

        def disk(y, r, d, x=x, z=z):
            return cyl(x, y, z, r, d)

        def ring(y, r, ri, d):
            return disk(y, r, d) - disk(y, ri, d + 1)
        tyre = m.CrossSection([np.asarray([(7.9, 16.32),
            (9.58, 16.32),
            (10.01, 16.64),
            (10.24, 17.24),
            (10.24, 22.58),
            (10.05, 23.1),
            (9.67, 23.46),
            (9.07, 23.66),
            (8.36, 23.66),
            (7.9, 23.37)])]).revolve(112).rotate((-90, 0, 0)).translate((x, 0, z))
        add('rubber', 'Tyre ' + str(j), tyre, True)
        add('carbon', 'Barrel ' + str(j), union([disk(17.8, 8.11, 3.8), disk(15.14, 3.03, 6), ring(21, 8.14, 7.43, 4.68)]), True)
        add('rim', 'Rim lip ' + str(j), ring(23.33, 8.04, 7.58, 0.61), True)
        rotor = disk(20.86, 6.48, 0.73)
        rotor = sub(rotor, [cyl(x + 5.58 * cos(a), 20.89, z + 5.58 * sin(a), 0.31, 1.32, 16) for a in grid(0, 2 * pi, 25)[:-1]])
        add('carbon', 'Rotor ' + str(j), rotor, True)
        add('gold', 'Caliper ' + str(j), profile([(x - 6.41, z - 1.86),
            (x - 5.28, z - 3.27),
            (x - 4.04, z - 3.02),
            (x - 4.04, z + 2.84),
            (x - 5.53, z + 3.29),
            (x - 6.33, z + 2.35)], 1.29, 1, 21.39), True)
        spokes = []
        for i in range(7):
            for sign in [1, -1]:
                a = i * 2 * pi / 7 + 0.09
                rows = []
                for r, t, w, h in [(1.29, 0.13, 0.44, 22.92),
                    (2.32, 0.22, 0.46, 22.95),
                    (3.45, 0.43, 0.358, 23.18),
                    (6.42, 1.2, 0.31, 23.43),
                    (7.86, 1.28, 0.394, 23.42)]:

                    def polar(dt, dz, *, sign=sign, t=t, r=r, x=x, z=z, a=a, h=h):
                        u = sign * t + dt + 0.12 * (r - 2)
                        return (x + r * cos(a) - u * sin(a), h + dz, z + r * sin(a) + u * cos(a))
                    rows.append([polar(-w, -0.58), polar(w, -0.58), polar(w, 0.07), polar(0.54 * w, 0.26), polar(-0.6 * w, 0.26), polar(-w, 0.1)])
                spokes.append(loft(rows))
        add('rim', 'Split spokes ' + str(j), union(spokes + [disk(22.31, 2.19, 2.84)]), True)
        add('carbon', 'Hub lip ' + str(j), ring(23.62, 2.23, 2.01, 0.4), True)
        add('lip', 'Hub ' + str(j), disk(23.72, 1.3, 0.34), True)
        add('disc', 'Bolts ' + str(j), union([cyl(x + 1.72 * cos(a), 23.77, z + 1.72 * sin(a), 0.229, 0.28, 16) for a in grid(0, 2 * pi, 6)[:-1]]), True)
    return [(name, paint[color], part) for name, color, part in parts]
