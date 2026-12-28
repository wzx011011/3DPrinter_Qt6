"""Build paired lamps and blind recesses on the measured body charts."""

from dataclasses import dataclass

import manifold3d as md
import numpy as np

from surface import LENGTH, M, union


FACES = {
    "headlamp": ("hood", "front"),
    "taillamp": ("rear",),
    "side_vent": ("flank",),
    "hood_vent": ("hood",),
    "rear_vent": ("rear",),
    "trim": ("hood", "flank", "front", "rear"),
}
RECESS_NAMES = {
    "side_vent": "Side vents",
    "hood_vent": "Hood vents",
    "rear_vent": "Rear vents",
    "trim": "Panel trim",
}


class PanelFitError(ValueError):
    """An outline was syntactically valid but did not fit its supporting surface."""

    def __init__(self, index, message):
        self.index = index
        super().__init__(f"part {index + 1}: {message}")


def signed_area(points):
    u, v = points.T
    return float((u @ np.roll(v, -1) - v @ np.roll(u, -1)) / 2)


def simple_polygon(vertices):
    if len(np.unique(vertices, axis=0)) != len(vertices):
        return False
    bounds = np.roll(vertices, -1, axis=0)
    incoming = vertices - np.roll(vertices, 1, axis=0)
    outgoing = bounds - vertices
    turns = incoming[:, 0] * outgoing[:, 1] - incoming[:, 1] * outgoing[:, 0]
    if np.any((np.abs(turns) < 1e-10) & ((incoming * outgoing).sum(axis=1) < 0)):
        return False
    for i, (a, b) in enumerate(zip(vertices, bounds)):
        for j in range(i + 2, len(vertices) - (i == 0)):
            c, d = vertices[j], bounds[j]
            if np.any(np.maximum(np.minimum(a, b), np.minimum(c, d))
                      > np.minimum(np.maximum(a, b), np.maximum(c, d))):
                continue
            ab, cd = b - a, d - c
            side1 = np.linalg.det([ab, c - a]) * np.linalg.det([ab, d - a])
            side2 = np.linalg.det([cd, a - c]) * np.linalg.det([cd, b - c])
            if side1 <= 0 and side2 <= 0:
                return False
    return True


def check_solid(shape, description):
    if shape.status() != md.Error.NoError or not shape.volume() > 0:
        raise ValueError(description)


class Chart:
    def __init__(self, surface, face):
        self.surface = surface
        self.face = face
        x = LENGTH if face == "front" else 0.0
        self.end = x
        if face == "hood":
            self.scale = np.array([LENGTH, surface.width(LENGTH / 2)])
            self.out = np.array([0, 0, 1])
        elif face == "flank":
            h = surface.height(LENGTH / 2, 1) - surface.low(LENGTH / 2)
            self.scale = np.array([LENGTH, h])
            self.out = np.array([0, 1, 0])
        else:
            self.scale = np.array([surface.width(x), surface.height(x, 0) - surface.low(x)])
            self.out = np.array([1 if face == "front" else -1, 0, 0])

    def map(self, points):
        s = self.surface
        u, v = (points / self.scale).T
        if self.face == "hood":
            return s.point(LENGTH * u, v)
        if self.face == "flank":
            return s.flank(LENGTH * u, v)
        low = s.low(self.end)
        return s.end_face(self.end, u * self.scale[0], low + v * (s.height(self.end, u) - low))

    def lift(self, projected):
        """Recover the skin height above a point of the triangulated projection."""
        s = self.surface
        p, q = projected.T
        if self.face in ("front", "rear"):
            return s.end_face(self.end, p, q)

        def point_at(x):
            if self.face == "hood":
                return s.point(x, q / s.width(x))
            return s.flank(x, (q - s.low(x)) / (s.height(x, 1) - s.low(x)))

        # Inward sweeps use a fixed axis. Solve the longitudinal coordinate
        # because the actual plan curves back from the ends across the width.
        lo = np.zeros_like(p)
        hi = np.full_like(p, LENGTH)
        for _ in range(25):
            mid = (lo + hi) * 0.5
            before = point_at(mid)[:, 0] < p
            lo = np.where(before, mid, lo)
            hi = np.where(before, hi, mid)
        points = point_at((lo + hi) * 0.5)
        points[:, 0] = p
        return points

    def section(self, vertices):
        if not simple_polygon(vertices):
            raise ValueError("invalid panel outline")
        if signed_area(vertices) < 0:
            vertices = vertices[::-1]
        section = md.CrossSection([vertices])
        contours = section.to_polygons()
        if (
            len(contours) != 1
            or section.area() < 0.015
            or not np.isclose(section.area(), signed_area(vertices), rtol=1e-7)
        ):
            raise ValueError("invalid panel outline")
        if self.face == "flank":
            return section
        axis = 1 if self.face == "hood" else 0
        on_center = vertices[:, axis] == 0
        if np.any(on_center & ~(np.roll(on_center, 1) | np.roll(on_center, -1))):
            raise ValueError("panel meets the centreline without a continuous edge")
        paired = section + section.mirror([axis == 0, axis == 1])
        expected = 1 if on_center.any() else 2
        if sum(signed_area(p) > 0 for p in paired.to_polygons()) != expected:
            raise ValueError("panel meets the centreline without a continuous edge")
        return paired


def subdivide(points, faces):
    """Split long edges conformingly, retaining the exact polygon boundary."""
    while True:
        edges = np.sort(faces[:, [[0, 1], [1, 2], [2, 0]]], axis=2)
        unique, lookup = np.unique(edges.reshape(-1, 2), axis=0, return_inverse=True)
        long_edges = np.linalg.norm(points[unique[:, 0]] - points[unique[:, 1]], axis=1) > 0.60
        if not long_edges.any():
            return points, faces
        midpoints = points[unique[long_edges]].mean(axis=1)
        indices = np.full(len(unique), -1)
        indices[long_edges] = len(points) + np.arange(len(midpoints))
        cuts = indices[lookup].reshape(-1, 3)
        refined = [faces[(cuts < 0).all(axis=1)]]
        refined.append(cuts[(cuts >= 0).all(axis=1)])
        for i in range(3):
            a, b, c = np.roll(faces, -i, axis=1).T
            ab, bc, ca = np.roll(cuts, -i, axis=1).T
            for mask, triangles in (
                ((ab >= 0) & (ca >= 0), ((a, ab, ca),)),
                ((ab >= 0) & (bc < 0) & (ca < 0), ((a, ab, c), (ab, b, c))),
                ((ab >= 0) & (bc >= 0) & (ca < 0), ((a, ab, c), (ab, bc, c))),
            ):
                refined.extend(np.column_stack(triangle)[mask] for triangle in triangles)
        faces = np.concatenate(refined)
        points = np.concatenate([points, midpoints])


class Patch:
    """A triangulated surface and its shared boundary, swept along the chart axis."""

    def __init__(self, chart, section):
        self.out = chart.out
        self.mirror = chart.face == "flank"
        axes = np.flatnonzero(self.out == 0)
        contours = []
        for contour in section.to_polygons():
            edges = np.roll(contour, -1, axis=0) - contour
            counts = np.maximum(1, np.ceil(np.linalg.norm(edges, axis=1) / 0.5)).astype(int)
            samples = [a + np.arange(n)[:, None] * d / n for a, d, n in zip(contour, edges, counts)]
            projected = chart.map(np.concatenate(samples))[:, axes]
            # Keep the original exterior/hole winding when changing charts.
            if signed_area(projected) * signed_area(contour) < 0:
                projected = projected[::-1]
            contours.append(projected)
        projected_area = sum(signed_area(p) for p in contours)
        domain = md.CrossSection(contours)
        if not np.isclose(domain.area(), projected_area, rtol=1e-7) or domain.num_contour() != len(contours):
            raise ValueError("panel outline folds on the measured surface")
        contours = domain.to_polygons()
        projected, faces = subdivide(np.concatenate(contours), md.triangulate(contours))
        self.points = chart.lift(projected)
        a, b, c = np.moveaxis(self.points[faces], 1, 0)
        projected = np.cross(b - a, c - a) @ self.out
        if np.all(projected < -1e-12):
            faces = faces[:, ::-1]
        elif not np.all(projected > 1e-12):
            raise ValueError("panel outline folds on the measured surface")
        self.faces = faces
        edges = faces[:, [[0, 1], [1, 2], [2, 0]]].reshape(-1, 2)
        _, index, count = np.unique(np.sort(edges, axis=1), axis=0, return_index=True, return_counts=True)
        self.boundary = edges[index[count == 1]]

    def solid(self, inner, outer):
        n = len(self.points)
        a, b = self.boundary.T
        faces = np.concatenate([
            self.faces[:, ::-1], self.faces + n,
            np.column_stack([a, b, b + n]), np.column_stack([a, b + n, a + n]),
        ])
        points = np.concatenate([self.points + inner * self.out, self.points + outer * self.out])
        solid = M(md.Mesh64(np.ascontiguousarray(points), np.ascontiguousarray(faces, dtype="uint64")))
        check_solid(solid, "invalid panel solid")
        return solid + solid.mirror([0, 1, 0]) if self.mirror else solid


def inset(section, distance):
    # Keep narrow or concave outlines usable without replacing their shape.
    for _ in range(8):
        result = section.offset(-distance, md.JoinType.Square)
        if result.num_contour() == section.num_contour() and result.area() > 0.1 * section.area():
            return result
        distance *= 0.5
    raise ValueError("panel outline has no usable interior")


@dataclass
class Panel:
    kind: str
    face: str
    envelope: M
    parts: list


def make_panel(surface, spec, body):
    kind, face, depth = spec["kind"], spec["face"], spec["depth"]
    if face not in FACES.get(kind, ()) or not 0.25 <= depth <= 1.8:
        raise ValueError("invalid panel kind, face or depth")
    vertices = np.asarray([(p["u"], p["v"]) for p in spec["points"]], dtype=float)
    if not 3 <= len(vertices) <= 16 or not ((vertices >= 0) & (vertices <= 1)).all():
        raise ValueError("invalid panel coordinates")
    chart = Chart(surface, face)
    if kind in RECESS_NAMES:
        zero_limit = (0,) if face == "hood" else (0, 1) if face == "flank" else (1,)
        if (vertices == 1).any() or (vertices[:, zero_limit] == 0).any():
            raise ValueError("panel recess reaches a body chart edge")
    section = chart.section(vertices * chart.scale)
    patch = Patch(chart, section)
    # The inset floor must be inside the uncut body, even at a wheel arch.
    anchor = patch.solid(-depth - 0.18, -depth - 0.09)
    if (anchor - body).volume() > max(0.00005, anchor.volume() * 0.0001):
        raise ValueError("panel crosses a body edge or wheel opening")
    envelope = patch.solid(-depth, 0.65)
    removed = envelope ^ body
    if removed.volume() < 0.76 * patch.solid(-depth, 0).volume():
        raise ValueError("panel does not follow the body skin")
    if kind in RECESS_NAMES:
        floor = Patch(chart, inset(section, 0.095)).solid(-depth - 0.13, -depth + min(0.13, depth * 0.40))
        return Panel(kind, face, envelope, [(RECESS_NAMES[kind], "seal", floor)])

    front = kind == "headlamp"
    # Three disjoint visible surfaces. A shallow overlap below each step
    # keeps their union printable and leaves no coincident exposed caps.
    rim = patch.solid(-depth, 0.09)
    lens_section = inset(section, 0.38 if front else 0.28)
    lens = Patch(chart, lens_section).solid(0.04, 0.175)
    optic_section = inset(lens_section, 0.56 if front else 0.34)
    optic = Patch(chart, optic_section).solid(0.13, 0.255)
    if (rim ^ lens).volume() <= 0 or (lens ^ optic).volume() <= 0:
        raise ValueError("lamp layers do not connect")
    parts = [
        ("Light rings" if front else "Tail lamps", "rim" if front else "signal", rim),
        ("Headlamp lenses" if front else "Tail lamp lenses", "optic" if front else "smoke", lens),
        ("Headlamp light guides" if front else "Tail lamp light guides", "light" if front else "signal", optic),
    ]
    return Panel(kind, face, envelope, parts)


def build_panel_parts(surface, body, specs):
    """Return the cut body, named detail solids and cutters for existing trim."""
    panels = []
    for index, spec in enumerate(specs):
        try:
            panel = make_panel(surface, spec, body)
            for previous in panels:
                if panel.envelope.min_gap(previous.envelope, 0.015) < 0.015:
                    raise ValueError("panel overlaps or touches another outline")
            panels.append(panel)
        except (ValueError, KeyError, TypeError) as exc:
            raise PanelFitError(index, str(exc)) from exc

    cutters = [p.envelope for p in panels if p.kind in RECESS_NAMES]
    cutter = union(cutters) if cutters else None
    if cutter is not None:
        original_genus = body.genus()
        body = body - cutter
        check_solid(body, "invalid body after panel cuts")
        if len(body.decompose()) != 1 or body.genus() != original_genus:
            raise ValueError("panel cuts split or pierce the body")
    groups = {}
    for panel in panels:
        if (panel.parts[0][2] ^ body).volume() <= 0:
            raise ValueError(f"{panel.parts[0][0]} does not connect to the body")
        for name, material, solid in panel.parts:
            groups.setdefault((name, material), []).append(solid)
    parts = [(name, material, union(shapes)) for (name, material), shapes in groups.items()]
    return body, parts, cutter
