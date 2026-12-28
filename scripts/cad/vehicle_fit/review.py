"""Choose a locally rebuilt candidate without executing generated code."""

import json
from pathlib import Path

import numpy as np

from contours import InvalidViews
from sculpt import Evidence, Program, Rejected


def check_controls(values, allow_zero=False):
    limits = json.loads(Path(__file__).with_name("controls.json").read_text())
    if not isinstance(values, dict) or values.keys() != limits.keys():
        raise Rejected
    for key, (lo, hi, _) in limits.items():
        value = values[key]
        if type(value) not in (int, float) or not lo <= value <= hi:
            raise Rejected
    if not allow_zero and not any(values.values()):
        raise Rejected


def comparable(baseline, actual):
    # Similar silhouettes are a guard against gross drift. Changes to glazing,
    # headlights and interior lines need not increase the exterior area overlap.
    delta = np.asarray(actual) - np.asarray(baseline)
    return bool(delta.shape == (4,) and delta.min() >= -0.008 and delta.mean() >= -0.003)


# Groups sharing a datum are tuned together. In particular, moving the intake
# divider independently for the middle and outer openings could cause overlap.
GROUPS = (
    (
        ("Quarter glass", "Door glass"),
        ("side_glass",),
        ("pillar_shift", "quarter_cut", "front_glass", "glass_top", "glass_bottom", "glass_round"),
    ),
    (
        ("Intake 0", "Intake 1"),
        ("center_intake", "side_intake"),
        ("intake_split", "intake_top", "intake_taper"),
    ),
    (("Tail lamps",), ("tail_band",), ("tail_height", "tail_thickness")),
    (("Light rings",), (), ("lamp_size",)),
)


def regressions(baseline, actual):
    """A mean improvement cannot pay for losing a part or a large local regression."""
    return [name for name, prior in baseline.items()
            if name not in actual or actual[name] > prior + 1.5]


def revised(request, build, views, evidence=None):
    proposal = request["adjustments"]
    geometry = request["geometry"]
    program = Program(geometry)
    check_controls(proposal, allow_zero=bool(program))
    evidence = evidence or Evidence(views)
    baseline = request.get("baseline_edges", {})
    trials = []
    chosen, lowest = None, float("inf")

    def evaluate(factor, scales, profiles, alignment=None):
        nonlocal chosen, lowest
        edits = {key: value * scales.get(key, factor) for key, value in proposal.items()}
        trial = dict(factor=factor, profile_gains=profiles, control_gains=scales, eligible=False)
        trial["alignment_mm"] = alignment or {}
        trials.append(trial)
        print(f"trial {len(trials)}", flush=True)
        try:
            result = build(edits, Program(geometry, factor, profiles, alignment))
            _, parts, deform, _, best, report = result
            trial["iou"] = best.iou.tolist()
            if not comparable(request["baseline_iou"], best.iou):
                trial["rejected"] = "silhouette"
                return
            distances = evidence.distances(parts, deform, best.params)
        except (InvalidViews, ValueError):
            trial["invalid"] = True
            return
        error = float(np.mean(list(distances.values())))
        trial.update(edges_px=distances, mean_px=error)
        losses = regressions(baseline, distances)
        if losses:
            trial["regressed"] = losses
            return
        trial["eligible"] = True
        if error < lowest:
            chosen, lowest = result, error
            report["review"] = dict(
                request,
                trials=trials,
                applied=edits,
                factor=factor,
                selected_trial=len(trials) - 1,
                profile_gains=profiles,
            )

    for factor in (1.0, 0.65, 0.35):
        evaluate(factor, {}, {})
    if chosen is None:
        raise Rejected

    # Rear lamps and side glazing often need different corrections. Try a
    # combined rebuild, and measure the whole result again before adoption.
    accepted = [t for t in trials if t["eligible"]]
    base = chosen[-1]["review"]["factor"]
    controls, profiles = {}, {}
    for names, curves, keys in GROUPS:
        if not all(name in accepted[0]["edges_px"] for name in names):
            continue
        strongest = min(accepted, key=lambda t, names=names: sum(t["edges_px"][n] for n in names))
        gain = strongest["factor"]
        if gain != base:
            controls.update({k: gain for k in keys if proposal[k]})
            profiles.update({k: gain for k in curves if k in program.curves})
    if controls or profiles:
        evaluate(base, controls, profiles)
    # Refine position using the actual projection, after fitting the entire
    # car. An image-space estimate alone can never qualify a printable part.
    _, parts, deform, _, best, report = chosen
    alignment = {} if "flush_front" in program.features else evidence.align_intakes(
        parts, deform, best.params, program.curves)
    if alignment:
        selected = trials[report["review"]["selected_trial"]]
        evaluate(selected["factor"], selected["control_gains"], selected["profile_gains"], alignment)
    return chosen
