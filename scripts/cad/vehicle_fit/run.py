"""Local, fixed-code worker. No input Python, network, or user-selected executables."""

import hashlib
import json
from pathlib import Path
import sys
import time

if __name__ == "__main__":
    # -I disables PYTHONPATH and the working directory. Only the bundled
    # modules staged alongside this worker are importable here.
    sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np
import trimesh
import manifold3d as md

from contours import DIRECTIONS, InvalidViews, comparison, register, scores, silhouettes


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2, allow_nan=False), encoding="utf-8")


def build(parts=None):
    from_views = parts is not None
    if parts is None:
        from zeekr_001 import make_parts

        parts = make_parts()
    body = md.Manifold.batch_boolean([o for _, _, o in parts], md.OpType.Add)
    components = sorted(body.decompose(), key=lambda o: -o.volume())
    if not components or any(not -0.0005 < part.volume() < 0 for part in components[1:]):
        raise ValueError("detached parts")
    # Nonlinear section edits happen after this union. Preserve the samples
    # supporting the crown and near-tangent trim until after deformation.
    body = components[0].simplify(0.0002 if from_views else 0.0018)
    x0, _, _, x1, _, _ = body.bounding_box()

    def mesh(part):
        data = part.translate((-x0, 0, 0)).scale((120 / (x1 - x0), 1.0, 1.0)).to_mesh64()
        return trimesh.Trimesh(np.asarray(data.vert_properties)[:, :3], data.tri_verts, process=False)

    return mesh(body), {name: (colour, mesh(part)) for name, colour, part in parts}


def stl_candidate(solid):
    """Resolve slivers that collapse on the binary STL coordinate grid."""
    xyz = np.asarray(solid.vertices, dtype=np.float32).astype(np.float64)
    a, b, c = xyz[solid.faces].transpose(1, 0, 2)
    if np.all(np.any(np.cross(b - a, c - a), axis=1)):
        return solid
    # Quantize before retriangulation. Simplifying the original doubles can
    # produce the same collinear edges again on write. Bound the tolerance to
    # about ten float32 steps at our 120 mm scale. The unsimplified solid is
    # still the reference for all shape, topology and volume checks below.
    body = md.Manifold(md.Mesh64(xyz, np.ascontiguousarray(solid.faces, dtype=np.uint64)))
    if body.is_empty():
        raise ValueError("invalid STL coordinates")
    data = body.simplify(0.00008).to_mesh64()
    return trimesh.Trimesh(np.asarray(data.vert_properties)[:, :3], data.tri_verts, process=False)


def export_scene(parts, deform, params, path):
    scene = trimesh.Scene()
    for name, (colour, part) in parts.items():
        v = deform(part.vertices, params)
        part.vertices = (v[:, [0, 2, 1]] - [60, 0, 0]) * [0.001, 0.001, -0.001]
        q = trimesh.graph.smooth_shade(part, angle=np.deg2rad(16), facet_minarea=None)
        q.metadata.clear()
        q.visual.face_colors = list(bytes.fromhex(colour)) + [255]
        scene.add_geometry(q, node_name=name, geom_name=name)
    scene.export(str(path), include_normals=True)


def validate(mesh):
    edges = np.bincount(mesh.edges_unique_inverse)
    if (
        not np.isfinite(mesh.vertices).all()
        or not mesh.is_volume
        or mesh.body_count != 1
        or not (edges == 2).all()
        or mesh.area_faces.min() <= 0
        or abs(mesh.extents[0] - 120.0) > 0.01
    ):
        raise ValueError("invalid printable mesh")
    return dict(
        triangles=len(mesh.faces),
        extents=mesh.extents.tolist(),
        volume=float(mesh.volume),
        watertight=bool(mesh.is_watertight),
        winding_consistent=bool(mesh.is_winding_consistent),
        bodies=mesh.body_count,
    )


def generate(folder, from_views, reviewed=False):
    start = time.monotonic()
    inputs = json.loads((folder / "input-sha256.json").read_text())
    views = register(folder / "views", calibrate=from_views)
    print("build", flush=True)

    def progress(step):
        print(f"fit {step}", flush=True)

    if from_views:
        from details import Assembly
        from measurements import measure
        from panel_parts import PanelFitError
        from reconstruction import Refinement
        from surface import Surface
        from sculpt import Evidence

        measured = measure(views)
        evidence = Evidence(views, measured.landmarks)

        def from_controls(edits=None, program=None):
            # A photographic cue can straddle an arch. Remove only that
            # unconfirmed inference, keep its evidence penalty and report it.
            # Explicit user-confirmed CAD instructions are always atomic.
            omitted = {}
            while True:
                surface = Surface(measured, edits, program, omit=omitted)
                try:
                    solid, parts = build(Assembly(surface).build())
                    break
                except PanelFitError as error:
                    kind = surface.parts_spec[error.index]["kind"]
                    if kind in omitted or any(p["kind"] == kind for p in getattr(program, "parts", ())):
                        raise
                    omitted[kind] = str(error)
            refiner = Refinement(surface)
            progress(0)
            initial, best, report = refiner.fit(views, solid, progress)
            report["observations"]["unresolved_features"] = sorted(
                set(measured.landmarks) - {p["kind"] for p in surface.parts_spec})
            report["observations"]["rejected_detections"] = omitted
            return solid, parts, refiner.deform, initial, best, report

        if reviewed:
            from review import revised, comparable, Rejected

            request = json.loads((folder / "review.json").read_text())
            try:
                candidate = revised(request, from_controls, views, evidence)
            except Rejected:
                sys.exit(3)
        else:
            candidate = from_controls()
        solid, parts, deform, initial, best, report = candidate
        report["observations"]["edges_px"] = evidence.distances(parts, deform, best.params)
    else:
        from fitting import deform, fit

        solid, parts = build()
        progress(0)
        initial, best, report = fit(views, solid, parts["Glazing"][1], progress)
        report.update(template="zeekr-001-plus-v8")
    stl, glb = folder / "print.stl", folder / "master.glb"
    solid.vertices = deform(solid.vertices, best.params)
    stl_candidate(solid).export(folder / "candidate.stl")
    # CGAL in the host repairs only the candidate and re-reads its STL.
    # Do not publish until we have independently reprojected those bytes.
    print("verify", flush=True)
    hits = int(input())
    if hits < 0:
        raise ValueError("uncertified mesh")
    result = trimesh.load(stl, process=True)
    topology = validate(result)
    if (
        abs(result.volume - solid.volume) > 0.0001 * solid.volume
        or not np.allclose(result.bounds, solid.bounds, atol=0.02)
        or result.euler_number != solid.euler_number
    ):
        raise ValueError("repair changed body dimensions or topology")
    topology.update(initial_intersection_pairs=hits, intersection_pairs=0)
    # The result package admits exactly one printable STL.
    (folder / "candidate.stl").unlink()
    masks = silhouettes(result.vertices, result.faces)
    final = scores([v.mask for v in views], masks)
    if from_views and views[0].perspective:
        raw = register(folder / "views", correct_perspective=False)
        report["uncalibrated_iou"] = scores([v.mask for v in raw], masks).tolist()
    if np.max(abs(final - best.iou)) > 0.0001 or final.mean() + 0.00001 < initial.iou.mean():
        raise ValueError("STL projection diverged")
    if reviewed and not comparable(request["baseline_iou"], final):
        sys.exit(3)
    export_scene(parts, deform, best.params, glb)
    scene = trimesh.load(glb, process=False)
    if len(scene.geometry) != len(parts) or not np.allclose(
        scene.extents[[0, 2, 1]] * 1000, result.extents, atol=0.02
    ):
        raise ValueError("GLB verification failed")
    comparison(views, initial.masks).save(folder / "before.png")
    comparison(views, masks).save(folder / "after.png")
    report.update(
        directions=DIRECTIONS,
        pixels_per_mm=[v.pixels_per_mm for v in views],
        verified_iou=final.tolist(),
        elapsed_s=time.monotonic() - start,
    )
    write(folder / "fit.json", report)
    write(folder / "topology.json", dict(stl_sha256=digest(stl), stl_readback=topology))
    write(
        folder / "run.json",
        dict(
            inputs=inputs,
            output=glb.name,
            size=glb.stat().st_size,
            sha256=digest(glb),
            fit_sha256=digest(folder / "fit.json"),
        ),
    )


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[2] not in ("--from-views", "--zeekr-template", "--reviewed"):
        sys.exit(2)
    try:
        generate(Path(sys.argv[1]), sys.argv[2] != "--zeekr-template", sys.argv[2] == "--reviewed")
    except InvalidViews:
        sys.exit(2)
