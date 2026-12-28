"""Landmarks in the registered image planes. X runs from the rear to the nose."""

from dataclasses import dataclass

import numpy as np
from scipy import ndimage as nd

from contours import GROUND, HEIGHT, PPM, InvalidViews, envelope, side_pair

LENGTH = 120.0
X = (np.arange(1024) + 0.5 - 32) / PPM
Z = (GROUND - np.arange(HEIGHT) - 0.5) / PPM


def profile(masks):
    sides = side_pair(masks)
    upper, lower = zip(*(envelope(m) for m in sides))
    return np.mean(upper, axis=0), np.mean(lower, axis=0)


def contact_patches(mask, *, photograph=False):
    lower = envelope(mask)[1]
    # A slight camera roll can lift one contact above a fixed ground strip.
    # Estimate the ground separately at each axle in photographs. Retain the
    # strict flat-bed test for generated geometry.
    ground = 0.0
    if photograph:
        low = [np.min(lower, where=(X > a) & (X < b) & np.isfinite(lower), initial=np.inf)
               for a, b in ((10, 43), (77, 110))]
        if not np.all(np.isfinite(low)) or max(low) > 2.5:
            raise InvalidViews
        ground = np.where(X < LENGTH / 2, low[0], low[1])
    bands = nd.find_objects(nd.label(nd.binary_closing(lower < ground + 1.25, iterations=3))[0])
    xs = [X[b].mean() for b in bands if 2 < len(X[b]) / PPM < 21]
    if len(xs) != 2 or not (10 < xs[0] < 43 and 77 < xs[1] < 110):
        raise InvalidViews
    return np.array(xs)


def ring(cx, cy, radii, axes, wheel_edge=False, support=None):
    """Circular edge integral with a separate score for each quadrant."""
    gx, gy = axes
    angles = np.arange(64) * np.pi / 32
    sn, cs = np.sin(angles), np.cos(angles)
    scores = []
    for r in radii:
        yi = np.rint((cy[:, None] + sn * r)[:, None, :]).astype(int)
        xi = np.rint((cx[:, None] + cs * r)[None, :, :]).astype(int)
        response = np.abs(cs * gx[yi, xi] + sn * gy[yi, xi])
        quadrants = np.minimum(27.0, response).reshape(len(cy), len(cx), 4, -1).mean(axis=-1)
        scores.append(0.6 * quadrants.mean(axis=-1) + 0.4 * quadrants.min(axis=-1))
    score = np.stack(scores)
    if wheel_edge:
        valid = radii[:, None] / (GROUND - cy)
        score[(valid < 0.54) | (valid > 0.87)] = 0
        if support is not None:
            score *= support
    k, j, i = np.unravel_index(score.argmax(), score.shape)
    return np.array([cx[i], cy[j], radii[k], score[k, j, i]])


def gradients(gray):
    return nd.gaussian_filter(gray, 1.1, order=(0, 1)), nd.gaussian_filter(gray, 1.1, order=(1, 0))


def wheel(gray, contact, mask=None):
    # Tire-to-road contacts constrain the search. The strongest concentric
    # edge inside the tire is normally the outer machined rim.
    if gray.shape != (HEIGHT, 1024) or not 10 < contact < 110:
        raise InvalidViews
    cx = round(32 + contact * PPM)
    xs = np.arange(cx - 15, cx + 16)
    ys = np.arange(GROUND - 123, GROUND - 51)
    area = gray[GROUND - 140:GROUND - 35, cx - 43:cx + 43]
    level = np.percentile(area, 75)
    support = None
    image = gray
    if mask is not None and level < 65:
        # A black wheel on black paint can have a stronger arch than rim.
        # Boost interior contrast, then require agreement with the visible
        # lower tyre arc, independent of any spec or wheel style.
        image = np.clip(gray * min(6., 130. / max(1., level)), 0, 255)
        arc = np.linspace(-1.05, 1.05, 33)
        outline = envelope(mask)[1] * PPM
        radius = (GROUND - ys)[:, None, None]
        cols = np.rint(xs[None, :, None] + radius * np.sin(arc)).astype(int)
        deviation = outline[cols] - radius * (1 - np.cos(arc))
        support = np.mean(np.exp(-0.5 * (np.nan_to_num(deviation, nan=1e3) / 4.0) ** 2), axis=2)
    x, y, r, score = ring(xs, ys, np.arange(29, 89), gradients(image), wheel_edge=True, support=support)
    radius = (GROUND - y) / PPM
    if score < 3 or not 0.5 < r / (GROUND - y) < 0.93:
        raise InvalidViews
    a = np.arange(360) * np.pi / 180
    u = np.linspace(0.34, 0.86, 25)[:, None] * r
    rays = nd.map_coordinates(gray, [y + u * np.sin(a), x + u * np.cos(a)], order=1)
    power = np.abs(np.fft.rfft(rays, axis=1)).mean(axis=0)
    return (x - 32) / PPM, radius, r / PPM, power


def end_width(mask):
    return mask.any(axis=1) * (mask.shape[1] - mask.argmax(1) - mask[:, ::-1].argmax(1)) / (2 * PPM)


def measure_nose(view, high, width):
    gray = np.asarray(view.image.convert("L"), float)
    center = gray.shape[1] // 2
    folded = (gray + gray[:, ::-1]) * 0.5
    # Search the outer thirds of the front for symmetric, round lamp bezels.
    x, y, r, strength = ring(
        center + np.arange(int(width * PPM * 0.54), int(width * PPM * 0.89), 2),
        np.arange(int(GROUND - high * PPM * 0.67), int(GROUND - high * PPM * 0.41), 2),
        np.arange(16, 35),
        gradients(folded),
    )
    distance = (x - center) / PPM
    # Bilateral dark openings below the light clusters.
    row = (Z > high * 0.18) & (Z < high * 0.38)
    values = folded[row, center : center + int(width * PPM)].mean(axis=0)
    ridge = values[int(len(values) * 0.34) : int(len(values) * 0.72)]
    separator = (np.argmax(nd.gaussian_filter1d(ridge, 4)) + int(len(values) * 0.34)) / PPM
    return distance, (GROUND - y) / PPM, r / PPM, strength, separator


@dataclass
class Measurements:
    upper: np.ndarray
    lower: np.ndarray
    axles: np.ndarray
    tyres: np.ndarray
    rims: np.ndarray
    spokes: int
    width: float
    mirrors: float
    crown: float
    belt: float
    pillar: float
    lamps: tuple
    tail: float
    vents: bool
    split_spokes: bool
    paint: str
    end_sections: np.ndarray
    perspective: float
    landmarks: dict
    bumper_floors: tuple = ()

    def record(self):
        return dict(
            axles_mm=self.axles.tolist(),
            radii_mm=self.tyres.tolist(),
            rim_radii_mm=self.rims.tolist(),
            spokes=self.spokes,
            split_spokes=self.split_spokes,
            rear_vents=self.vents,
            belt_mm=self.belt,
            pillar_mm=self.pillar,
            body_half_width_mm=self.width,
            mirror_span_mm=2 * self.mirrors,
            roof_half_width_mm=self.crown,
            headlight=dict(
                zip(("lateral_mm", "height_mm", "radius_mm", "edge_score", "intake_split_mm"), self.lamps)
            ),
            tail_height_mm=self.tail,
            paint=self.paint,
            camera_disparity=self.perspective,
            bumper_floors_mm=list(self.bumper_floors),
            transverse_half_widths_mm=self.end_sections.tolist(),
            photo_features={name: row["bounds"] for name, row in self.landmarks.items()},
        )


def measure(views):
    masks = [v.mask for v in views]
    upper, lower = profile(masks)
    high = np.nanmax(upper)
    if not 26 < high < 62:
        raise InvalidViews
    # The supported class has a lower nose. Never silently reverse inputs
    # when the two sides agree with each other but face the wrong way.
    aft = np.median(upper[(X > 3) & (X < 13)])
    fore = np.median(upper[(X > LENGTH - 13) & (X < LENGTH - 3)])
    if fore - aft > 2:
        raise InvalidViews
    sides = side_pair(masks)
    contacts = np.array([contact_patches(m, photograph=True) for m in sides])
    if np.ptp(contacts, axis=0).max() > 3:
        raise InvalidViews
    gray = side_pair([np.asarray(v.image.convert("L"), float) for v in views])
    circles = [[wheel(g, x, m) for x in xs] for g, m, xs in zip(gray, sides, contacts)]
    axles, tyres, rims = np.array([[w[:3] for w in row] for row in circles]).mean(axis=0).T
    if np.max(abs(axles - contacts.mean(axis=0))) > 1.75:
        raise InvalidViews
    power = np.mean([w[3] for row in circles for w in row], axis=0)
    harmonics = np.arange(5, 17)
    votes = power[harmonics] + 0.82 * power[2 * harmonics] + 0.73 * power[3 * harmonics]
    spokes = int(harmonics[np.argmax(votes)])
    split = bool(
        spokes % 2 == 0
        and spokes >= 10
        and power[spokes // 2] > 0.32 * power[spokes]
        and power[3 * spokes // 2] > 0.68 * power[spokes]
    )
    if split:
        spokes //= 2
    # Determine the sill of the glazing and the mid-pillar from edge support
    # in the span between the two wheel housings.
    core = (X > axles[0] + tyres[0]) & (X < axles[1] - tyres[1])
    edges = np.mean([np.abs(gradients(g)) for g in gray], axis=0)
    response = np.mean(edges[1][:, core], axis=1)
    # Within the plausible sill band, prefer edges where the cabin darkens
    # above the paint. A blank panel must not turn row zero into the sill.
    band = (Z > high * 0.485) & (Z < high * 0.79)
    response = response * band * (1 - 0.38 * np.abs(Z / high - 0.66))
    belt = Z[response.argmax()] if response.max() > 2 else high * 0.665
    cabin = (Z > belt + 1) & (Z < high - 2)
    pillars = nd.gaussian_filter1d(edges[0][cabin].mean(0), 3) * core * (X < axles.mean())
    pillar = X[pillars.argmax()] if pillars.max() > 1.5 else axles.mean()
    ends = [end_width(masks[i]) for i in (0, 2)]
    # Read the underside of the centre of each bumper independently of
    # the outer corners in the side photographs. Ignore detached shadows.
    floors = []
    for i in (0, 2):
        mid = masks[i].shape[1] // 2
        section = masks[i][:, mid - 8 * PPM:mid + 8 * PPM]
        labels, count = nd.label(section)
        if not count:
            raise InvalidViews
        main = labels == (np.argmax(np.bincount(labels.ravel())[1:]) + 1)
        floors.append(float(np.nanmedian(envelope(main)[1])))
    spans = np.mean(ends, axis=0)
    width = float(np.median(spans[(Z > 0.2 * high) & (Z < 0.54 * high)]))
    mirrors = np.mean([np.max(s) for s in ends])
    crown = np.median(spans[(Z > high * 0.88) & (Z < high * 0.94)])
    if not (15 < width < 34 and 0.37 * width < crown < width * 1.03 and mirrors < 38):
        raise InvalidViews
    # Measure the tumblehome at independent vertical stations on each end.
    # The high and low outliers of a row are often an antenna or a mirror.
    end_sections = np.array([
        [np.median(span[abs(Z - f * high) < 0.8]) for f in (0.35, 0.51, 0.70, 0.82, 0.92)]
        for span in ends
    ])
    lamps = measure_nose(views[0], high, width)
    rear = np.asarray(views[2].image, float)
    red = np.maximum(0.0, rear[:, :, 0] - rear[:, :, 1] - 18) * masks[2]
    lines = nd.gaussian_filter1d(red.sum(axis=1), 2) * (Z > high * 0.42) * (Z < high * 0.75)
    tail = Z[lines.argmax()] if lines.max() > 150 else 0.56 * high
    # Vertical cooling louvres give repeated sharp changes across rows above the tail lamps.
    zone = (Z > tail + 1.5) & (Z < 0.83 * high)
    mid = rear.shape[1] // 2
    grille = np.asarray(views[2].image.convert("L"), float)[zone, mid - 108:mid + 108]
    vents = bool(len(grille) and np.sum((abs(np.diff(grille, axis=1)) > 16).mean(1) > 0.28) > 4)
    side_rgb = np.asarray(views[3].image.convert("RGB"), float)
    paint = side_rgb[(Z > 0.31 * high) & (Z < 0.62 * high)][:, core].reshape(-1, 3)
    rgb = np.clip(np.percentile(paint, 85, axis=0) * 1.18, 35, 228).astype("uint8")
    from landmarks import detect

    return Measurements(
        upper,
        lower,
        axles,
        tyres,
        rims,
        spokes,
        width,
        mirrors,
        crown,
        belt,
        pillar,
        lamps,
        tail,
        vents,
        split,
        rgb.tobytes().hex(),
        end_sections,
        views[0].perspective,
        detect(views, high, width, axles, tyres, belt),
        tuple(floors),
    )
