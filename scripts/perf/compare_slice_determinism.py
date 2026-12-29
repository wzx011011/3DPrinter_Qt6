#!/usr/bin/env python3
"""Compare two runs of an identical CLI job, including M73 placement.

Each directory must contain fixed.3mf, owzx.json and one generated *.gcode.
Compare only at equal input and embedded workload. Exit 1 on output differences,
2 on incomparable/invalid jobs. Feed-free motion is diagnostic only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from itertools import zip_longest
from pathlib import Path

from cli_slice_benchmark import digest, gcode_evidence, workload_config


def commands(path, progress=None, layers=None):
    count = 0
    layer, role = 0, ""
    use_z = False
    with path.open(encoding="utf-8") as stream:
        for number, line in enumerate(stream, 1):
            line = line.strip()
            if line in (";LAYER_CHANGE", "; CHANGE_LAYER"):
                layer += 1
                role = ""
            elif line.startswith((";Z:", "; Z_HEIGHT:")) and (layer == 0 or use_z):
                use_z = True
                layer += 1
                role = ""
            elif line.startswith((";TYPE:", "; FEATURE:")):
                role = line.split(":", 1)[1].strip()
            cmd = line.partition(";")[0].strip()
            if not cmd:
                continue
            token = cmd.split(None, 1)[0].upper()
            if token == "M73":
                if progress is not None:
                    progress.append((count, cmd))
                continue
            count += 1
            if layers is not None:
                if layer not in layers:
                    layers[layer] = hashlib.sha256()
                layers[layer].update(cmd.encode() + b"\n")
            yield cmd, number, layer, role


def motion(records):
    for cmd, number, layer, role in records:
        words = cmd.split()
        if words[0].upper() in ("G0", "G1", "G2", "G3", "G5", "G92"):
            args = [word for word in words[1:] if not word.upper().startswith("F")]
            if args:
                yield " ".join([words[0], *args]), number, layer, role


def first_difference(left, right, *, exhaust=True):
    # Collect all layer digests and M73 positions even after a divergence.
    first = None
    for index, (a, b) in enumerate(zip_longest(left, right), 1):
        if a and b and (a[0], a[2]) == (b[0], b[2]):
            continue
        if first is None:
            first = {"index": index, "left": a, "right": b}
            if not exhaust:
                break
    return first


def compare(left: Path, right: Path) -> dict:
    inputs = {}
    for name in ("fixed.3mf", "owzx.json"):
        inputs[name] = digest(left / name)
        if inputs[name] != digest(right / name):
            raise ValueError(f"Different {name}")
    paths = []
    evidence = []
    configs = []
    for folder in (left, right):
        files = list(folder.glob("*.gcode"))
        if len(files) != 1:
            raise ValueError(f"Expected one .gcode in {folder}, found {len(files)}")
        path = files[0]
        data, config = gcode_evidence(path)
        paths.append(path)
        evidence.append(data)
        configs.append(workload_config(config))
    if configs[0] != configs[1]:
        keys = sorted(k for k in configs[0].keys() | configs[1].keys()
                      if configs[0].get(k) != configs[1].get(k))
        raise ValueError(f"Embedded workload differs at {keys}")
    a, b = evidence
    progress_a, progress_b = [], []
    layers_a, layers_b = {}, {}
    first = first_difference(commands(paths[0], progress_a, layers_a),
                             commands(paths[1], progress_b, layers_b))
    changed = sorted(k for k in layers_a.keys() | layers_b.keys()
                     if k not in layers_a or k not in layers_b or
                     layers_a[k].digest() != layers_b[k].digest())
    first_motion = None
    if first:
        first_motion = first_difference(*(motion(commands(path)) for path in paths), exhaust=False)
    same_values = a["m73_values_sha256"] == b["m73_values_sha256"]
    offsets = ([y[0] - x[0] for x, y in zip(progress_a, progress_b) if x != y]
               if same_values else None)
    same_commands = a["machine_commands_sha256"] == b["machine_commands_sha256"]
    same_layers = (a["layer_positions"] == b["layer_positions"] and
                   a["layer_changes"] == b["layer_changes"])
    exact = a["executable_sha256"] == b["executable_sha256"]
    return dict(inputs=inputs, raw=[a["raw_sha256"], b["raw_sha256"]],
                machine_match=same_commands, layer_z_match=same_layers, changed_layers=changed,
                m73_values_match=same_values, m73_offsets=offsets,
                first_command=first, first_motion_without_feed=first_motion,
                match=exact and same_layers and first is None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("left", type=Path)
    parser.add_argument("right", type=Path)
    args = parser.parse_args()
    try:
        result = compare(args.left, args.right)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
    return int(not result["match"])


if __name__ == "__main__":
    raise SystemExit(main())
