"""Bounded fitting in the template's coordinate system, entirely in mm."""
import numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.ndimage import gaussian_filter1d

from contours import (Candidate, improve, GROUND, PPM, InvalidViews, envelope, glass_top, scores,
                      side_pair, silhouettes, wheel_centres)


# Knots stay in template coordinates; the wheel bands translate rigidly.
TOP = np.array([2., 6., 12., 17., 23., 30., 40., 53., 62., 69., 76., 84., 91., 100., 110., 116., 119.])
LOW = np.array([2., 6., 10., 40., 60., 80., 113., 116., 119.])
WIDTH = np.array([6., 11., 17., 21., 24., 33., 36.])
BELT = np.array([39., 45., 49., 58., 62., 66.])
STATIONS = dict(roof=TOP, sill=LOW, half_width=WIDTH, window=BELT, axle=np.array([24., 98.]),
                mirror=np.array([28.]))


def ramp(v, a, b):
    t = np.clip((v - a) / (b - a), 0., 1.)
    return t * t * (3 - 2 * t)


def spline(knots, values, coords):
    return PchipInterpolator(knots, values)(np.clip(coords, knots[0], knots[-1]))


def deform(v, p):
    """Apply the same field to the printable union and every presentation part."""
    x, y, z = v.T
    rear, front = p["axle"]
    dx = (rear * ramp(x, 0, 12) * ramp(x, 54, 35)
          + front * ramp(x, 55, 87) * ramp(x, 120, 110))
    # Stay outside the wheel contact patches. Smoothly raise the two ends
    # independently, but preserve the straight line of the sill.
    bumper = p["sill"]
    rear_lip = spline(LOW[:3], bumper[:3], x)
    front_lip = spline(LOW[-3:], bumper[-3:], x)
    lower = (rear_lip * ramp(x, 17, 9) + bumper[3] * ramp(x, 29, 35) * ramp(x, 93, 87)
             + front_lip * ramp(x, 106, 113))
    # Keep all wheel contact geometry rigid even for a high rear valance.
    radius = np.hypot(np.minimum(abs(x - 23.56), abs(x - 98.33)), z - 10.24)
    dz = lower * ramp(z, 17, 5) * ramp(radius, 10.35, 12.5)
    dz += spline(TOP, p["roof"], x) * ramp(z, 19, 30)
    dz += spline(BELT, p["window"], x) * ramp(x, 23, 40) * ramp(x, 83, 65) * (
        ramp(z, 28, 35) * ramp(z, 38, 35))
    # A mirror or a tyre edge must not become a crease across all four doors.
    half = p["half_width"]
    dy = (half[0] + (half[-1] - half[0]) * ramp(z, 15, 38)) * y / 24
    mirror = ramp(abs(y), 20., 24.) * ramp(z, 24., 26.) * ramp(x, 75, 78) * ramp(x, 84, 82)
    dy += p["mirror"][0] * np.sign(y) * mirror
    return np.column_stack((x + dx, y + dy, z + dz))


def regularize(p):
    """Project residuals onto smooth fields before applying each update."""
    def smooth(u, knots, sigma):
        fine = np.arange(121.)
        return np.interp(knots, fine, gaussian_filter1d(np.interp(fine, knots, u), sigma, mode="nearest"))
    p["roof"] = smooth(p["roof"], TOP, 7.)
    p["window"] = smooth(p["window"], BELT, 8.)
    bumper = p["sill"]
    bumper[:3] = smooth(bumper[:3], LOW[:3], 4)
    bumper[3:6] = np.median(bumper[3:6])
    bumper[6:] = smooth(bumper[6:], LOW[6:], 3)
    half = p["half_width"]
    half[:4] = min(np.median(half[:4]), 1.2)
    half[4:] = np.clip(np.median(half[4:]), half[0] - 1.05, half[0] + 1.05)
    return p


def sample(data, position, radius=1.4):
    x = (np.arange(len(data)) + .5 - 32) / PPM
    local = data[(abs(x - position) < radius) & np.isfinite(data)]
    return np.median(local) if len(local) else 0.


def width_profile(mask):
    # Discard the topmost pixel of a row discontinuity by taking a band median.
    spans = (mask.shape[1] - mask.argmax(1) - mask[:, ::-1].argmax(1)) / (2 * PPM)
    return np.array([np.median(spans[int(GROUND - z * PPM) - 5:int(GROUND - z * PPM) + 5])
                     for z in WIDTH])


def observations(masks):
    sides = side_pair(masks)
    upper, lower = zip(*(envelope(side) for side in sides))
    centres = np.array([wheel_centres(row) for row in lower])
    if np.max(np.ptp(centres, axis=0)) > 1.4:
        raise InvalidViews
    top = [[sample(row, x, 1.15) for x in TOP] for row in upper]
    sill = [[sample(row, x) for x in LOW] for row in lower]
    # The full end-view span is set by the mirrors, independent of the
    # shoulder widths. Estimate this from the mask, not a single pixel row.
    widths = [np.flatnonzero(m.any(axis=0)) for m in (masks[0], masks[2])]
    mirror = np.mean([np.ptp(ix) + 1 for ix in widths]) / (2 * PPM)
    return dict(mirror=np.array([mirror]), roof=np.mean(top, axis=0), sill=np.mean(sill, axis=0),
                axle=centres.mean(axis=0),
                half_width=(width_profile(masks[0]) + width_profile(masks[2])) / 2)


def window_heights(points, stations):
    # Intersect upper glass edge polylines with the measurement planes.
    a, b = points.transpose(1, 0, 2)
    values = []
    for x in stations:
        cut = (a[:, 0] <= x) & (b[:, 0] > x)
        lo, hi = a[cut], b[cut]
        if not len(lo):
            return None
        z = lo[:, 2] + (x - lo[:, 0]) * (hi[:, 2] - lo[:, 2]) / (hi[:, 0] - lo[:, 0])
        values.append(z.max())
    return np.asarray(values)


def fit(views, solid, glazing, progress):
    target = tuple(view.mask for view in views)
    reference = observations(target)
    stations, measured = glass_top(views)
    edge = glazing.vertices[glazing.edges_unique]
    edge = edge[(edge[:, :, 1].min(1) > 14.5) & (edge[:, :, 2].min(1) > 29)]
    edge = np.concatenate([edge, edge[:, ::-1]])

    def evaluate(params):
        vertices = deform(solid.vertices, params)
        masks = silhouettes(vertices, solid.faces)
        actual = observations(masks)
        gaps = {k: reference[k] - actual[k] for k in reference}
        windows = window_heights(deform(edge.reshape(-1, 3), params).reshape(-1, 2, 3), stations)
        gaps["window"] = np.zeros_like(BELT)
        if windows is not None and len(stations) >= 3:
            gaps["window"] = np.interp(BELT, stations, measured - windows)
        return Candidate(params, masks, scores(target, masks), gaps)

    best = initial = evaluate({k: np.zeros_like(v) for k, v in STATIONS.items()})
    # Reject reversed side views. They may still have roughly the same
    # aspect ratio, ground contact and wheelbase as the correct orientation.
    reversed_iou = scores(target, [m[:, ::-1] for m in initial.masks])
    if best.iou.min() < .82 or any(best.iou[i] < reversed_iou[i] for i in (1, 3)):
        raise InvalidViews
    rounds = [dict(best.record(), accepted=True)]
    chosen = 0
    gain = .74
    for attempt in range(1, 6):
        progress(attempt)
        g = best.gaps
        # Coupled updates: the roof moves the glass as well.
        adjust = dict(g)
        adjust['window'] = ((g['window'] - np.interp(BELT, TOP, g['roof']))
                            if len(stations) >= 3 else np.zeros_like(BELT))
        adjust["mirror"] = g["mirror"] - .5 * np.median(g["half_width"][:4])
        bounds = dict(mirror=1.35, roof=1.8, sill=2.65, axle=1.65, half_width=1.5, window=.75)
        params = {k: np.clip(best.params[k] + gain * np.clip(d, -1.8, 1.8),
                             -bounds[k], bounds[k]) for k, d in adjust.items()}
        trial = evaluate(regularize(params))
        accept = improve(best, trial) and np.min(trial.iou - initial.iou) >= -.001
        rounds.append(dict(trial.record(), accepted=bool(accept)))
        if accept:
            best, chosen = trial, attempt
        else:
            gain *= .42
        if gain < .1:
            break

    report = dict(rounds=rounds, chosen=chosen, window_samples=stations.tolist(),
                  stations_mm={k: v.tolist() for k, v in STATIONS.items()})
    return initial, best, report
