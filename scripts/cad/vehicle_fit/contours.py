"""Fixed, shared orthographic registration for the four RGBA elevations.

Canonical coordinates are millimetres at a 120 mm reference length. Keep
registration fixed throughout the search, including when evaluating the STL.
"""
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

PPM = 8
# Keep a common 8 px/mm raster including the roof of a tall, short vehicle.
GROUND = 520
HEIGHT = 560
END_WIDTH = 640
SIDE = (1, 3)
DIRECTIONS = ("front", "left", "rear", "right")


class InvalidViews(ValueError):
    pass


@dataclass
class Elevation:
    image: Image.Image
    mask: np.ndarray
    pixels_per_mm: float
    perspective: float = 0.0


def _side_projection(image, mid, base, k, disparity):
    # Fixed first-order perspective correction. The near flank is closer to
    # the turntable camera than the two bumper centres. Keep both endpoints
    # fixed and blend to the flank scale over the terminal quarter of the car.
    width = 1024
    edges = np.arange(0, width + 1, 16)
    x = edges - width / 2
    fade = np.clip((60 * PPM - np.abs(x)) / (30 * PPM), 0, 1)
    source = mid + k * x * (1 + disparity * fade * (2 - fade))
    top = base - GROUND * k
    bottom = top + HEIGHT * k
    strips = [
        ((int(i), 0, int(i + 16), HEIGHT), (a, top, a, bottom, b, bottom, b, top))
        for i, a, b in zip(edges, source, source[1:])
    ]
    return image.transform((width, HEIGHT), Image.Transform.MESH, strips, Image.Resampling.BILINEAR)


def _without_ground_shadow(image, mask, bottom, height):
    """Discard flat black contact shadows, never a dark panel or tyre by colour alone."""
    # Turntable cutouts sometimes keep even the opaque core of a cast shadow.
    # Require a translucent fringe, horizontal extent and separation from the
    # upper tyre. Never change the source PNG.
    start = bottom - height // 8
    rgba = np.asarray(image)[start:bottom]
    dark = (rgba[:, :, :3].max(axis=2) <= 3) & mask[start:bottom]
    labels, n = ndimage.label(dark, np.ones((3, 3)))
    if not n:
        return mask
    discard = np.zeros(n + 1, dtype=bool)
    for i, (y, x) in enumerate(ndimage.find_objects(labels), 1):
        if y.start == 0 or y.stop < len(dark) - height // 25:
            continue
        if x.stop - x.start < max(6, 3 * (y.stop - y.start)):
            continue
        fringe = (labels[y, x] == i) & (rgba[y, x, 3] < 254)
        discard[i] = np.count_nonzero(fringe) >= 4
    if discard.any():
        mask = mask.copy()
        mask[start:bottom] &= ~discard[labels]
    return mask


def register(folder, *, calibrate=True, correct_perspective=True):
    raw, body_widths = [], []
    for i in range(4):
        file = Path(folder) / f"view{i:02}_azim{i * 90:03}.png"
        with Image.open(file) as source:
            if source.size != (1024, 1024) or source.mode != "RGBA":
                raise InvalidViews
            alpha = np.asarray(source.getchannel("A")) >= 128
            # Reject tiny, clipped or fragmented objects. Isolated pixels must
            # not change the registration of the whole vehicle.
            labels, n = ndimage.label(alpha, np.ones((3, 3)))
            if not 0 < n < 1024:
                raise InvalidViews
            largest = labels == (np.argmax(np.bincount(labels.ravel())[1:]) + 1)
            if largest.sum() < max(8000, .97 * alpha.sum()):
                raise InvalidViews
            y, x = np.nonzero(largest)
            if min(x.min(), y.min()) < 1 or max(x.max(), y.max()) >= 1023:
                raise InvalidViews
            if calibrate:
                largest = _without_ground_shadow(source, largest, y.max() + 1, np.ptp(y) + 1)
                y, x = np.nonzero(largest)
            if i not in SIDE:
                # The mirrors can project beyond the body in just one view.
                rows = largest[y.min():y.max()+1]
                spans = (rows.shape[1] - rows.argmax(1) - rows[:, ::-1].argmax(1)) * rows.any(1)
                body_widths.append(float(np.quantile(spans, .75)))
            w, h = int(x.max() - x.min() + 1), int(y.max() - y.min() + 1)
            limits = (1.95, 4.55) if i in SIDE else (0.86, 2.18)
            if not limits[0] < w / h < limits[1]:
                raise InvalidViews
            image = source.copy()
            image.putalpha(Image.fromarray(255 * largest.astype("uint8")))
            raw.append((image, float(x.min() + w / 2), int(y.max()) + 1, w, h))

    heights = np.array([a[4] for a in raw])
    if heights.max() / heights.min() > 1.16:
        raise InvalidViews
    for pair in ((0, 2), (1, 3)):
        for column in (3, 4):
            a, b = (raw[i][column] for i in pair)
            if max(a, b) / min(a, b) > 1.10:
                if calibrate and pair == (0, 2) and column == 3 and min(body_widths) > 0:
                    if (max(body_widths) <= 1.10 * min(body_widths)
                            and a <= 1.20 * body_widths[0] and b <= 1.20 * body_widths[1]):
                        continue
                raise InvalidViews
    # Use a single bounded camera estimate for the entire run. Only apply it
    # for a consistent scale difference at *both* ends. The front/rear wheel
    # to roof span samples about half the depth of the nearest bumper.
    disparity = 0.0
    if calibrate and correct_perspective and min(heights[::2]) > 1.01 * max(heights[1::2]):
        disparity = float(np.clip(heights[::2].mean() / heights[1::2].mean() - 1, 0, 0.09))
    scale = (raw[1][3] + raw[3][3]) / 240
    elevations = []
    for i, (image, mid, base, w, _) in enumerate(raw):
        width = 1024 if i in SIDE else END_WIDTH
        ppm = w / 120 if i in SIDE else scale
        k = ppm / PPM
        if i in SIDE and disparity:
            frame = _side_projection(image, mid, base, k, disparity)
        else:
            kx = k * (1 + 2 * disparity)
            ky = k * (1 + disparity)
            frame = image.transform((width, HEIGHT), Image.Transform.AFFINE,
                                    (kx, 0, mid - width / 2 * kx, 0, ky, base - GROUND * ky),
                                    Image.Resampling.BILINEAR)
        mask = np.asarray(frame.getchannel("A")) >= 128
        if mask[0].any() or mask[:, [0, -1]].any():
            raise InvalidViews
        elevations.append(Elevation(frame, mask, ppm, disparity))
    return elevations


def side_pair(masks):
    # Local X increases towards the nose. The left photo faces left.
    return masks[1][:, ::-1], masks[3]


def silhouettes(vertices, faces):
    """Rasterize the actual closed mesh. Opposite orthographic masks are mirrors."""
    x, y, z = vertices.T
    rows = np.rint(GROUND - z * PPM - .5).astype(np.int32)
    views = []
    for width, horizontal in [(END_WIDTH, -y), (1024, x - 60)]:
        cols = np.rint(width / 2 + horizontal * PPM - .5).astype(np.int32)
        uv = np.column_stack((cols, rows))[faces]
        # A closed surface covers every interior pixel once or more in each
        # winding. Filter after projection, including integer quantization.
        a, b, c = uv.transpose(1, 0, 2)
        d, e = b - a, c - a
        keep = d[:, 0] * e[:, 1] > d[:, 1] * e[:, 0]
        canvas = Image.new("L", (width, HEIGHT))
        fill = ImageDraw.Draw(canvas).polygon
        for triangle in uv[keep].reshape(-1, 6).tolist():
            fill(triangle, fill=255)
        views.append(np.asarray(canvas) != 0)
    front, right = views
    return front, right[:, ::-1], front[:, ::-1], right


def scores(target, actual):
    return np.array([np.count_nonzero(t & m) / np.count_nonzero(t | m)
                     for t, m in zip(target, actual)])


def envelope(mask):
    valid = mask.any(axis=0)
    upper = np.where(valid, (GROUND - mask.argmax(0) - .5) / PPM, np.nan)
    lower = np.where(valid, (GROUND - HEIGHT + mask[::-1].argmax(0) + .5) / PPM, np.nan)
    return upper, lower


def wheel_centres(lower):
    # Connected contact patches, independent of wheel colour or hub texture.
    groups, count = ndimage.label(lower < 1.2)
    wheels = []
    for i in range(1, count + 1):
        ix = np.flatnonzero(groups == i)
        if 3 < len(ix) / PPM < 16:
            wheels.append((ix.mean() + .5 - 32) / PPM)
    if len(wheels) != 2 or not (18 < wheels[0] < 30 and 92 < wheels[1] < 105):
        raise InvalidViews
    return np.asarray(wheels)


def glass_top(views):
    """Seek a dark upper seal just below a highlight in both side images.

    Flat paint, reflections or inconsistent evidence leave that station free.
    """
    xs = np.array([39., 45., 49., 58., 62., 66.])
    estimates = []
    for index, mask in zip(SIDE, side_pair([v.mask for v in views])):
        gray = np.asarray(views[index].image.convert("L"), dtype=float)
        if index == 1:
            gray = gray[:, ::-1]
        top = envelope(mask)[0]
        samples = []
        for x in xs:
            col = int(32 + x * PPM)
            roof = np.median(top[col - 6:col + 6])
            if not np.isfinite(roof):
                raise InvalidViews
            start = int(GROUND - roof * PPM)
            cols = slice(col - 6, col + 6)
            profile = np.median(gray[:, cols], axis=1)
            ix = np.arange(start + 17, start + 31)
            strength = profile[ix - 2] - profile[ix]
            j = ix[strength.argmax()]
            samples.append((GROUND - j - .5) / PPM if strength.max() >= 15 else np.nan)
        estimates.append(np.array(samples))
    left, right = estimates
    agree = abs(left - right) <= .55
    return xs[agree], ((left + right) / 2)[agree]


def comparison(views, masks):
    """Reference pixels with unobscured interior. Cyan tracks the projected mesh."""
    sheet = Image.new("RGB", (END_WIDTH + 1024, HEIGHT * 2), "#eff2f5")
    for i, (view, mask) in enumerate(zip(views, masks)):
        tile = Image.new("RGB", view.image.size, "#f5f7fa")
        tile.paste(view.image, mask=view.image.getchannel("A"))
        edge = ndimage.binary_dilation(mask) ^ ndimage.binary_erosion(mask)
        tile.paste("#00b4c8", (0, 0, *tile.size), Image.fromarray(edge))
        sheet.paste(tile, (END_WIDTH if i in SIDE else 0, HEIGHT if i >= 2 else 0))
    return sheet


@dataclass
class Candidate:
    params: dict
    masks: tuple
    iou: np.ndarray
    gaps: dict

    def record(self):
        return dict(mean=float(self.iou.mean()), iou=self.iou.tolist(),
                    params={k: v.tolist() for k, v in self.params.items()},
                    residual_mm={k: v.tolist() for k, v in self.gaps.items()})


def improve(best, trial):
    # All four directions have equal voice. Avoid sacrificing one view or
    # drifting away from a reliable interior landmark for a tiny IoU gain.
    return (trial.iou.mean() > best.iou.mean() + .00005
            and np.min(trial.iou - best.iou) >= -.001
            and ('window' not in best.gaps or
                 np.mean(abs(trial.gaps['window'])) <= np.mean(abs(best.gaps['window'])) + .10))
