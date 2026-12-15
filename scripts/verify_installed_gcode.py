"""Verify the default K1C first-run G-code contract for installed CLI checks."""

from __future__ import annotations

import argparse
import math
from pathlib import Path
import re
import sys

EXPECTED_CONFIG = {
    "printer_settings_id": "Creality K1C 0.4 nozzle",
    "print_settings_id": "0.20mm Standard @Creality K1C",
    "filament_settings_id": '"Generic PLA @K1C-all"',
    "filament_type": "PLA",
    "filament_colour": "#F2754E",
    "gcode_flavor": "klipper",
    "wall_generator": "classic",
    "sparse_infill_pattern": "grid",
    "gap_fill_target": "everywhere",
    "seam_gap": "10%",
    "wipe_speed": "80%",
    "nozzle_diameter": "0.4",
    "initial_layer_print_height": "0.2",
    "layer_height": "0.2",
    "printable_area": "0x0,220x0,220x220,0x220",
    "printable_height": "250",
    "filament_retraction_length": "1",
    "filament_retraction_speed": "45",
}

EXPECTED_LAYERS = 100
EXPECTED_LAYER_STEP_MM = 0.2
Z_TOLERANCE_MM = 1e-4

CONFIG_LINE_RE = re.compile(r"^;\s*([A-Za-z0-9_]+)\s*=(?:\s*(.*))?$")
TOTAL_LAYERS_RE = re.compile(r"^;\s*total layer number:\s*([0-9]+)\s*$")
FILAMENT_USED_MM_RE = re.compile(r"^;\s*filament used \[mm\]\s*=\s*([0-9]+(?:\.[0-9]+)?)\s*$")
EXTRUSION_MOVE_RE = re.compile(
    r"^G1\s+(?=.*\bX[-+]?(?:\d+(?:\.\d*)?|\.\d+))(?=.*\bY[-+]?(?:\d+(?:\.\d*)?|\.\d+)).*\bE([+]?(?:\d+(?:\.\d*)?|\.\d+))(?:\s|$)"
)
LAYER_Z_RE = re.compile(r"^;Z:([0-9]+(?:\.[0-9]+)?)$")
RETRACTION_RE = re.compile(r"^G1\s+E-(\d+(?:\.\d*)?|\.\d+)\s+F(\d+(?:\.\d*)?)$")


def _extract_nonempty_block(lines: list[str], start_marker: str, end_marker: str, label: str,
                            errors: list[str]) -> list[str] | None:
    starts = [idx for idx, line in enumerate(lines) if line == start_marker]
    ends = [idx for idx, line in enumerate(lines) if line == end_marker]
    if len(starts) != 1 or len(ends) != 1 or starts[0] >= ends[0]:
        errors.append(f"Missing or malformed {label} block ({start_marker}..{end_marker})")
        return None
    block = lines[starts[0] + 1 : ends[0]]
    if not any(line.strip() for line in block):
        errors.append(f"Empty {label} block ({start_marker}..{end_marker})")
        return None
    return block


def _has_positive_extrusion_move(lines: list[str]) -> bool:
    for line in lines:
        code = line.split(";", 1)[0].strip()
        match = EXTRUSION_MOVE_RE.match(code)
        if match is not None and float(match.group(1)) > 0.0:
            return True
    return False


def verify_installed_gcode_file(gcode_path: Path) -> None:
    """Validate a single Block20XY.stl -> sample.3mf -> G-code file."""
    if not gcode_path.is_file():
        raise ValueError(f"G-code file not found: {gcode_path}")
    if gcode_path.stat().st_size <= 0:
        raise ValueError(f"G-code file is empty: {gcode_path}")

    # Normalize LF / CRLF / CR line endings consistently across platforms.
    lines = gcode_path.read_bytes().decode("utf-8").splitlines()
    errors: list[str] = []

    total_layer_matches = [
        int(m.group(1))
        for line in lines
        if (m := TOTAL_LAYERS_RE.match(line)) is not None
    ]
    if total_layer_matches != [EXPECTED_LAYERS]:
        errors.append(
            f"Expected '; total layer number: {EXPECTED_LAYERS}', found {total_layer_matches!r}"
        )

    filament_mm_matches = [
        float(m.group(1))
        for line in lines
        if (m := FILAMENT_USED_MM_RE.match(line)) is not None
    ]
    if len(filament_mm_matches) != 1 or filament_mm_matches[0] <= 0.0:
        errors.append(
            f"Expected positive '; filament used [mm]', found {filament_mm_matches!r}"
        )

    exec_lines = _extract_nonempty_block(
        lines, "; EXECUTABLE_BLOCK_START", "; EXECUTABLE_BLOCK_END", "executable", errors
    )
    if exec_lines is not None:
        # A K1C preset name alone cannot rule out a Marlin fallback on reload.
        commands = [parts[0] for line in exec_lines
                    if (parts := line.partition(";")[0].split())]
        for command, expected in (("EXCLUDE_OBJECT_DEFINE", 1),
                                  ("EXCLUDE_OBJECT_START", EXPECTED_LAYERS),
                                  ("EXCLUDE_OBJECT_END", EXPECTED_LAYERS),
                                  ("M486", 0)):
            count = commands.count(command)
            if count != expected:
                errors.append(f"Expected {expected} {command} commands, found {count}")
        if not _has_positive_extrusion_move(exec_lines):
            errors.append("No positive G1 X... Y... E>0 extrusion moves found")

        # The first retract is full length. Later wipes may split a retract
        # across multiple moves, so their individual E values can differ.
        first_retract = next(
            (m for line in exec_lines
             if (m := RETRACTION_RE.fullmatch(line.partition(";")[0].strip()))),
            None,
        )
        if first_retract is None or tuple(map(float, first_retract.groups())) != (1.0, 2700.0):
            actual = first_retract.group(0) if first_retract else "none"
            errors.append(f"Expected first K1C PLA retraction G1 E-1 F2700, found {actual}")

        layer_change_indices = [
            idx for idx, line in enumerate(exec_lines) if line == ";LAYER_CHANGE"
        ]
        if len(layer_change_indices) != EXPECTED_LAYERS:
            errors.append(
                f"Expected {EXPECTED_LAYERS} ';LAYER_CHANGE' markers, found {len(layer_change_indices)}"
            )

        missing_z = 0
        z_mismatches: list[str] = []
        for layer_idx, line_idx in enumerate(layer_change_indices):
            match = (
                LAYER_Z_RE.match(exec_lines[line_idx + 1])
                if line_idx + 1 < len(exec_lines)
                else None
            )
            if match is None:
                missing_z += 1
                continue
            actual_z = float(match.group(1))
            expected_z = (layer_idx + 1) * EXPECTED_LAYER_STEP_MM
            if not math.isclose(actual_z, expected_z, abs_tol=Z_TOLERANCE_MM):
                z_mismatches.append(f"layer {layer_idx + 1}: expected {expected_z:g}, found {actual_z:g}")

        if missing_z:
            errors.append(f"{missing_z} ';LAYER_CHANGE' marker(s) missing immediate ';Z:<mm>' line")
        if z_mismatches:
            preview = "; ".join(z_mismatches[:5])
            suffix = f" (+{len(z_mismatches) - 5} more)" if len(z_mismatches) > 5 else ""
            errors.append(f"Layer ';Z:' sequence mismatch: {preview}{suffix}")

    config_lines = _extract_nonempty_block(
        lines, "; CONFIG_BLOCK_START", "; CONFIG_BLOCK_END", "config", errors
    )
    if config_lines is not None:
        config_values: dict[str, list[str]] = {}
        for line in config_lines:
            match = CONFIG_LINE_RE.match(line)
            if match is not None:
                key = match.group(1)
                value = (match.group(2) or "").strip()
                config_values.setdefault(key, []).append(value)

        for key, expected in EXPECTED_CONFIG.items():
            actual = config_values.get(key)
            if actual != [expected]:
                errors.append(f"Config '{key}': expected [{expected!r}], found {actual!r}")

    if errors:
        joined = "\n  - ".join(errors)
        raise ValueError(f"Installed G-code verification failed for {gcode_path}:\n  - {joined}")


def verify_installed_gcode_dir(output_dir: Path) -> Path:
    """Require exactly one .gcode file in output_dir and verify its K1C contract."""
    if not output_dir.is_dir():
        raise ValueError(f"G-code output directory not found: {output_dir}")
    paths = sorted(p for p in output_dir.glob("*.gcode") if p.is_file())
    if len(paths) != 1:
        names = [p.name for p in paths]
        raise ValueError(
            f"Expected exactly 1 .gcode file in {output_dir}, found {len(paths)}: {names}"
        )
    verify_installed_gcode_file(paths[0])
    return paths[0]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "output_dir",
        type=Path,
        help="Directory containing the unique .gcode produced by installed owzx-cli",
    )
    args = parser.parse_args(argv)
    try:
        gcode = verify_installed_gcode_dir(args.output_dir.resolve())
    except (ValueError, OSError, UnicodeDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    final_z = EXPECTED_LAYERS * EXPECTED_LAYER_STEP_MM
    print(
        f"Verified K1C first-run G-code contract: {gcode.name} "
        f"({gcode.stat().st_size} bytes, {EXPECTED_LAYERS} layers, final Z={final_z:g})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
