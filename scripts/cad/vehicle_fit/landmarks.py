"""Paired cues measured independently of the proposed geometry, on registered photos."""

import numpy as np
from scipy import ndimage as nd

from contours import GROUND, PPM, side_pair

# Mesh names are also the keys in the per-part quality report.
PART_NAMES = {
    "headlamp": "Light rings", "taillamp": "Tail lamps", "side_vent": "Side vents",
    "rear_vent": "Rear vents", "hood_vent": "Hood vents", "trim": "Panel trim",
}


def _blob(binary, u, z, limits, min_area, min_fill, *, bridge=1):
    """Reject clipped spans and isolated highlights. Return an actual foreground mask."""
    x0, x1, z0, z1 = limits
    area = (u > x0) & (u < x1) & (z > z0) & (z < z1)
    labels, n = nd.label(nd.binary_closing(binary & area, iterations=bridge))
    choices = []
    for i, region in enumerate(nd.find_objects(labels, n), 1):
        h, w = [s.stop - s.start for s in region]
        if min(w, h) < 5 or w * h < min_area:
            continue
        patch = nd.binary_fill_holes(labels[region] == i)
        size = patch.sum()
        if size < min_area or size < min_fill * w * h:
            continue
        choices.append((size, region, patch))
    if not choices:
        return None
    _, region, patch = max(choices, key=lambda b: b[0])
    out = np.zeros_like(area)
    out[region] = patch
    return out


def _mark(mask, index, mid):
    y, x = np.nonzero(mask)
    bbox = [(x.min() + 0.5 - mid) / PPM, (x.max() + 0.5 - mid) / PPM,
            (GROUND - y.max() - 0.5) / PPM, (GROUND - y.min() - 0.5) / PPM]
    return dict(bounds=list(map(float, bbox)), mask=mask, index=index)


def detect(views, high, width, axles, radii, belt):
    """Only infer pieces with support in both halves or both side photos."""
    cues = {}
    z = (GROUND - np.arange(views[0].mask.shape[0])[:, None] - 0.5) / PPM
    mid = views[0].mask.shape[1] // 2
    u = (np.arange(mid * 2) + 0.5 - mid) / PPM
    for index in (0, 2):
        ref = views[index]
        rgb = np.asarray(ref.image, float)[:, :, :3]
        rgb = (rgb + rgb[:, ::-1]) * 0.5
        r, g, b = rgb.transpose(2, 0, 1)
        gray = r * 0.299 + g * 0.587 + b * 0.114
        inside = nd.binary_erosion(ref.mask & ref.mask[:, ::-1], iterations=3)
        skin = inside & (z > high * 0.34) & (z < high * 0.66)
        if not skin.any():
            continue
        if index == 2:
            # Red/green contrast alone confuses yellow paint with a lamp.
            red = inside & (r > 64) & (r - g > 35) & (r - b > 16) & (r > 1.65 * g) & (g - b < 0.48 * (r - g))
            lamp = _blob(red, u, z, (0, width, 0.38 * high, 0.82 * high), 65, 0.08, bridge=3)
            if lamp is not None:
                mark = _mark(lamp, index, mid)
                left, right, low, top = mark["bounds"]
                if right > width * 0.65 and top - low < high * 0.22 and left > 0.12 * width:
                    cues["taillamp"] = mark
            hole = _blob(inside & (gray < 0.32 * np.percentile(gray[skin], 80)), u, z,
                         (0.66 * width, width, high * 0.31, high * 0.64), 125, 0.48)
            if hole is not None:
                mark = _mark(hole, index, mid)
                a, b, c, d = mark["bounds"]
                if d - c > b - a and c > 0.32 * high and d < 0.63 * high:
                    cues["rear_vent"] = mark
        else:
            # Neutral lens on a saturated body. Require a different chroma
            # from nearby paint; a strong circular highlight alone is insufficient.
            chroma = np.ptp(rgb, axis=2)
            paint = np.percentile(chroma[skin], 72)
            if paint > 52:
                neutral = inside & (chroma < 0.38 * paint) & (gray > 27)
                lamp = _blob(neutral, u, z, (0.5 * width, width, 0.405 * high, 0.69 * high),
                             180, 0.36, bridge=3)
                if lamp is not None:
                    mark = _mark(lamp, index, mid)
                    a, b, c, d = mark["bounds"]
                    if 2 < b - a < width * .4 and 1 < d - c < 0.27 * high:
                        cues["headlamp"] = mark
            else:
                # On neutral paint, look for a paired dark lens housing.
                # Keep the windshield, main grille and lower intakes out.
                contrast = np.percentile(gray[skin], 80)
                dark = inside & (gray < 0.54 * contrast)
                lamp = _blob(dark, u, z, (0.53 * width, 0.98 * width,
                                          0.41 * high, 0.68 * high), 78, 0.18, bridge=2)
                if lamp is not None and contrast > 95:
                    mark = _mark(lamp, index, mid)
                    a, b, c, d = mark["bounds"]
                    if 2 < b - a < width * 0.41 and 1 < d - c < high * 0.22:
                        cues["headlamp"] = mark
    gray = side_pair([np.asarray(v.image.convert("L"), float) for v in views])
    body = np.maximum(*gray)
    x = (np.arange(body.shape[1]) + 0.5 - 32) / PPM
    lo = axles[0] + radii[0] + 0.35
    hi = axles.mean()
    side = (x >= lo) & (x < axles[1] - radii[1]) & (z > high * 0.31) & (z < belt)
    if side.any():
        dark = np.percentile(body[side], 75) * 0.35
        # A continuous dark stripe across the side is not an intake.
        left, right = side_pair([v.mask for v in views])
        inside = nd.binary_erosion(left & right, iterations=3)
        hole = _blob((body < dark) & inside, x, z, (lo, hi, 0.32 * high, belt), 90, 0.16, bridge=2)
        if hole is not None:
            mark = _mark(hole, 3, 32)
            a, b, c, d = mark["bounds"]
            if a > lo and b < hi - 0.5 and 1.8 < b - a < 15 and 1.5 < d - c < 12:
                cues["side_vent"] = mark
    return cues


def _outline(mask, mid):
    """Two monotone chains fitted to the measured vertical spans."""
    xs = np.flatnonzero(mask.any(0))
    lower, upper = [], []
    for columns in np.array_split(xs, min(6, len(xs) // 2)):
        rows, _ = np.nonzero(mask[:, columns])
        x = (columns.mean() + 0.5 - mid) / PPM
        lower.append((x, (GROUND - np.percentile(rows, 97)) / PPM))
        upper.append((x, (GROUND - np.percentile(rows, 3)) / PPM))
    return np.array(lower + upper[::-1])


def photo_parts(s):
    """Map detected outlines to the surface charts used by both local and Max construction."""
    for kind, cue in s.m.landmarks.items():
        mask = cue["mask"]
        a, b, c, d = cue["bounds"]
        x, z = _outline(mask, 32 if cue["index"] == 3 else mask.shape[1] // 2).T
        if kind == "headlamp" and (c + d) / 2 > s.top(120) - 1 and s.top(116) < s.roofline * 0.76:
            # Map each front-view row onto the rising deck, respecting the
            # visible span between the nose and the front wheel.
            face = "hood"
            end = max(s.m.axles[1] / 120 + 0.035, 0.83)
            u = 0.971 - (0.971 - end) * (z - c) / (d - c)
            v = x / s.half
        elif kind == "side_vent":
            face = "flank"
            u = x / 120
            v = (z - s.low(x)) / (s.height(x, 1) - s.low(x))
        else:
            face = "front" if kind == "headlamp" else "rear"
            at = 120 if face == "front" else 0
            u = x / s.width(at)
            v = (z - s.low(at)) / (s.height(at, u) - s.low(at))
        def fit_span(values, low, high):
            result = values * min(1, (high - low) / max(1e-8, np.ptp(values)))
            return result + np.clip(0, low - result.min(), high - result.max())

        lower, upper = (0.76, 0.91) if kind == "taillamp" else (0.10, 0.66) if kind == "rear_vent" else (0.08, 0.94)
        points = np.column_stack([fit_span(u, 0.035, 0.975), fit_span(v, lower, upper)])
        # A projection can become degenerate at the lip. Ignore ambiguous
        # estimates instead of publishing a collapsed or self-crossing solid.
        from panel_parts import signed_area, simple_polygon
        if not simple_polygon(points) or abs(signed_area(points)) < 0.0007:
            continue
        yield dict(kind=kind, face=face, depth=0.7,
                   points=[dict(u=float(u), v=float(v)) for u, v in points])
