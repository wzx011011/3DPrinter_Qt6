"""Shared, artifact-backed CLI slicing benchmark for OWzxSlicer and OrcaSlicer."""
from __future__ import annotations

from collections import Counter
from contextlib import closing
import hashlib
from itertools import zip_longest
import json
import math
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from gcode_compare import normalize_gcode_text, semantic_summary

MODELS = {
    "400k": "bench_sphere_400k.stl",
    "tower": "bench_overhang_tower.stl",
    "2m": "bench_sphere_2m.stl",
    "5m": "bench_sphere_5m.stl",
    "grid": "bench_grid_20x100k.stl",
    "jumbo": "bench_jumbo_200mm.stl",
}
DEFAULT_TIERS = ("400k", "tower")
SCHEMA_VERSION = 1

MACHINE = {
    "printable_area": ["0x0", "256x0", "256x256", "0x256"],
    "printable_height": "250",
    "nozzle_diameter": ["0.4"],
    "gcode_flavor": "marlin",
    "printer_model": "Creality CR-10",
    "printer_technology": "FFF",
    "printer_variant": "0.4",
    "curr_bed_type": "Cool Plate",
    "support_multi_bed_types": "0",
    "use_relative_e_distances": "1",
    "machine_start_gcode": "; benchmark start",
    "machine_end_gcode": "; benchmark end",
    "machine_pause_gcode": "M25",
    "emit_machine_limits_to_gcode": "1",
    "machine_max_acceleration_x": ["1000", "1000"],
    "machine_max_acceleration_y": ["1000", "1000"],
    "machine_max_acceleration_z": ["500", "500"],
    "machine_max_acceleration_e": ["5000", "5000"],
    "machine_max_acceleration_extruding": ["1500", "1500"],
    "machine_max_acceleration_retracting": ["1500", "1500"],
    "machine_max_acceleration_travel": ["1500", "1500"],
    "machine_max_jerk_x": ["10", "10"],
    "machine_max_jerk_y": ["10", "10"],
    "machine_max_jerk_z": ["0.2", "0.2"],
    "machine_max_jerk_e": ["2.5", "2.5"],
    "machine_max_speed_x": ["500", "500"],
    "machine_max_speed_y": ["500", "500"],
    "machine_max_speed_z": ["12", "12"],
    "machine_max_speed_e": ["120", "120"],
    "enable_filament_dynamic_map": "0",
    "has_filament_switcher": "0",
    "pellet_modded_printer": "0",
    "retract_lift_above": ["0"],
    "retract_lift_below": ["0"],
    "retract_lift_enforce": ["All Surfaces"],
    "retract_restart_extra": ["0"],
    "before_layer_change_gcode": "; before benchmark layer",
    "layer_change_gcode": "G92 E0",
    "change_filament_gcode": "; benchmark filament change",
    "thumbnails": "96x96/PNG, 300x300/PNG",
}
PROCESS = {
    "layer_height": "0.2",
    "initial_layer_print_height": "0.2",
    "wall_loops": "2",
    "wall_generator": "classic",
    "sparse_infill_density": "15%",
    "sparse_infill_pattern": "grid",
    "top_shell_layers": "3",
    "bottom_shell_layers": "3",
    "top_shell_thickness": "0.6",
    "bottom_shell_thickness": "0.6",
    "line_width": "0.42",
    "initial_layer_line_width": "0.42",
    "outer_wall_line_width": "0.42",
    "inner_wall_line_width": "0.42",
    "sparse_infill_line_width": "0.45",
    "internal_solid_infill_line_width": "0.42",
    "top_surface_line_width": "0.42",
    "support_line_width": "0.42",
    "brim_type": "no_brim",
    "skirt_loops": "0",
    "enable_arc_fitting": "disabled",
    "gcode_comments": "0",
    "gcode_label_objects": "0",
    "only_one_wall_top": "0",
    "precise_outer_wall": "0",
    "reduce_infill_retraction": "0",
    "internal_solid_infill_pattern": "monotonic",
    "infill_wall_overlap": "15%",
    "resolution": "0.012",
    "independent_support_layer_height": "0",
    "enable_prime_tower": "0",
    "wipe_tower_x": ["15"],
    "wipe_tower_y": ["194"],
    "support_type": "normal(auto)",
    "support_style": "default",
    "support_interface_top_layers": "2",
    "support_interface_bottom_layers": "2",
    "support_threshold_angle": "45",
    "support_top_z_distance": "0.2",
    "default_acceleration": "5000",
    "outer_wall_speed": "100",
    "inner_wall_speed": "150",
    "sparse_infill_speed": "150",
    "internal_solid_infill_speed": "150",
    "travel_speed": "300",
    "gcode_skip_config_block": "0",
}
FILAMENT = {
    "filament_type": ["PLA"],
    "filament_diameter": ["1.75"],
    "filament_flow_ratio": ["1"],
    "filament_max_volumetric_speed": ["12"],
    "filament_density": ["1.24"],
    "temperature_vitrification": ["100"],
    "filament_retract_lift_above": ["0"],
    "filament_retract_lift_below": ["0"],
    "filament_retract_lift_enforce": ["All Surfaces"],
    "filament_retract_restart_extra": ["0"],
    "nozzle_temperature": ["210"],
    "nozzle_temperature_initial_layer": ["210"],
    "cool_plate_temp": ["60"],
    "cool_plate_temp_initial_layer": ["60"],
    "hot_plate_temp": ["60"],
    "hot_plate_temp_initial_layer": ["60"],
    "filament_start_gcode": ["; benchmark filament start"],
    "filament_end_gcode": ["; benchmark filament end"],
}

# Profile identity, UI availability, cost reporting, and host-upload metadata.
# Excluded values are still reported beside material write-back differences.
PROFILE_METADATA = {
    "bbl_use_printhost", "compatible_machine", "compatible_machine_condition", "compatible_print",
    "compatible_printers", "compatible_printers_condition", "compatible_prints",
    "compatible_prints_condition", "default_filament_colour", "default_filament_profile",
    "default_print_profile", "different_settings_to_system", "filament_colour",
    "filament_cost", "filament_ids", "filament_settings_id", "filament_vendor", "host_type",
    "inherits", "inherits_group", "print_compatible_printers", "print_settings_id",
    "printer_agent", "printer_settings_id", "printer_variant", "printhost_authorization_type",
    "printhost_ssl_ignore_revoke", "upward_compatible_machine",
}
RETRACTION_OVERRIDES = ("retract_lift_above", "retract_lift_below",
                        "retract_lift_enforce", "retract_restart_extra")
DISABLED_DEFAULTS = ("enable_filament_dynamic_map", "has_filament_switcher",
                     "multicolor_method", "pellet_modded_printer")
THUMBNAIL_SPEC = re.compile(r"\d+x\d+/(?:PNG|JPG|QOI|BTT_TFT|COLPIC)")
THUMBNAIL_START = re.compile(r"^;\s*(?:thumbnail|png)\s+begin\b", re.IGNORECASE)
THUMBNAIL_END = re.compile(r"^;\s*(?:thumbnail|png)\s+end\b", re.IGNORECASE)
CONFIG_LINE = re.compile(r"^;\s*([\w]+)\s*=\s?(.*)$")
BED_COORD = re.compile(r"-?\d+(?:\.\d+)?x-?\d+(?:\.\d+)?")
STL_TRIANGLE = struct.Struct("<12fH")


def digest(path: Path) -> str:
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def file_record(path: Path) -> dict:
    return {"path": str(path), "bytes": path.stat().st_size, "sha256": digest(path)}


def write_json(path: Path, value: dict) -> None:
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def binary_record(path: Path) -> dict:
    info = file_record(path)
    plist = path.parent.parent / "Info.plist"
    if plist.is_file():
        with plist.open("rb") as stream:
            meta = plistlib.load(stream)
        info["version"] = meta.get("CFBundleShortVersionString")
        info["bundle_version"] = meta.get("CFBundleVersion")
    else:
        try:
            version = subprocess.run([str(path), "--version"], capture_output=True, text=True,
                                     errors="replace", timeout=10, check=False)
            if version.returncode == 0 and version.stdout.strip():
                info["version"] = version.stdout.splitlines()[0]
        except (OSError, subprocess.TimeoutExpired):
            pass
    return info


def on_bed_stl(source: Path, output: Path) -> tuple[Path, dict]:
    """Give both engines the same binary mesh with its minimum Z at zero."""
    with source.open("rb") as stream:
        header = stream.read(84)
        count = struct.unpack_from("<I", header, 80)[0] if len(header) == 84 else 0
        if count == 0 or source.stat().st_size != 84 + count * STL_TRIANGLE.size:
            raise ValueError(f"Expected a non-empty binary STL: {source}")
        minimum = math.inf
        while block := stream.read(STL_TRIANGLE.size * 8192):
            for v in STL_TRIANGLE.iter_unpack(block):
                minimum = min(minimum, v[5], v[8], v[11])
        if not math.isfinite(minimum):
            raise ValueError(f"Invalid Z coordinates in {source}")
        if minimum != 0:
            stream.seek(84)
            with output.open("wb") as dst:
                dst.write(header)
                while block := stream.read(STL_TRIANGLE.size * 8192):
                    buf = bytearray()
                    for v in STL_TRIANGLE.iter_unpack(block):
                        buf.extend(STL_TRIANGLE.pack(*v[:5], v[5] - minimum, *v[6:8],
                                                    v[8] - minimum, *v[9:11],
                                                    v[11] - minimum, v[12]))
                    dst.write(buf)
            return output, {"triangle_count": count, "translation_z_mm": -minimum}
    return source, {"triangle_count": count, "translation_z_mm": 0.0}


def profile_files(folder: Path, enable_support: bool) -> tuple[dict, dict]:
    process = {**PROCESS, "enable_support": str(int(enable_support))}
    merged = {**MACHINE, **process, **FILAMENT}
    folder.mkdir()
    paths = {}
    for name, profile in (("owzx", merged), ("machine", MACHINE),
                          ("process", process), ("filament", FILAMENT)):
        path = folder / f"{name}.json"
        if name != "owzx":
            metadata = {"name": f"OWzx Benchmark {name}", "type": name, "from": "User"}
            if name == "filament":
                metadata["filament_id"] = "BENCHPLA"
            profile = {**metadata, **profile}
        write_json(path, profile)
        paths[name] = file_record(path)
    return paths, merged


def prepare_fixed_plate(arranged: Path, path: Path) -> dict:
    with zipfile.ZipFile(arranged) as archive:
        model = ET.fromstring(archive.read("3D/3dmodel.model"))
        plate_entry = "Metadata/model_settings.config"
        settings = ET.fromstring(archive.read(plate_entry))
        parts = model.findall("./{*}build/{*}item")
        plates = settings.findall("plate")
        if len(parts) != 1 or len(plates) != 1 or len(plates[0].findall("model_instance")) != 1:
            raise ValueError("Expected exactly one printable instance on a single plate")
        item, plate = parts[0], plates[0]
        if item.get("printable", "1") != "1":
            raise ValueError("The benchmark instance is marked non-printable")
        transform = list(map(float, item.get("transform", "1 0 0 0 1 0 0 0 1 0 0 0").split()))
        if len(transform) != 12 or not all(math.isfinite(value) for value in transform):
            raise ValueError("The benchmark instance has an invalid placement transform")
        # Some released Orca CLIs treat the archive's Default Plate marker as an
        # actual bed type. Set one concrete shared plate explicitly.
        bed = MACHINE["curr_bed_type"]
        for key, value in (("bed_type", bed), ("locked", "true")):
            element = plate.find(f"metadata[@key='{key}']")
            if element is None:
                element = ET.SubElement(plate, "metadata", key=key)
            element.set("value", value)
        with zipfile.ZipFile(path, "x", compression=zipfile.ZIP_DEFLATED) as fixed:
            for member in archive.infolist():
                if member.filename == plate_entry:
                    fixed.writestr(plate_entry, ET.tostring(settings, encoding="utf-8",
                                                           xml_declaration=True))
                else:
                    with archive.open(member) as source, fixed.open(member, "w") as destination:
                        shutil.copyfileobj(source, destination)
    return {"unit": model.attrib["unit"], "plates": 1, "instances": 1, "bed_type": bed,
            "locked": True, "object_id": item.attrib["objectid"], "transform": transform}


def run_trial(cmd: list[str], log: Path, timeout_s: float, env: dict, *,
              measure_rss: bool = False) -> dict:
    wrapper = []
    if measure_rss and platform.system() == "Darwin" and Path("/usr/bin/time").is_file():
        wrapper = ["/usr/bin/time", "-l"]
    invocation = wrapper + cmd
    sample = {"command": cmd, "invocation": invocation, "log": str(log), "exit_code": None,
              "wall_ms": None, "peak_rss_mib": None, "status": "command_error"}
    with log.open("wb") as output:
        started = time.perf_counter_ns()
        try:
            with subprocess.Popen(invocation, stdout=output, stderr=subprocess.STDOUT,
                                  env=env, start_new_session=os.name != "nt") as process:
                try:
                    sample["exit_code"] = process.wait(timeout=timeout_s)
                    sample["status"] = "ok" if process.returncode == 0 else "exit_error"
                except subprocess.TimeoutExpired:
                    sample["status"] = "timeout"
                    try:
                        if os.name != "nt":
                            os.killpg(process.pid, signal.SIGKILL)
                        else:
                            process.kill()
                    except ProcessLookupError:
                        pass
                    process.wait()
        except OSError as exc:
            sample["error"] = str(exc)
        sample["wall_ms"] = (time.perf_counter_ns() - started) / 1_000_000
    if wrapper and sample["exit_code"] is not None:
        match = re.search(rb"(?m)^\s*(\d+)\s+maximum resident set size\s*$", log.read_bytes())
        if match:
            sample["peak_rss_mib"] = int(match[1]) / (1024 * 1024)
    return sample


def serialized_value(key: str, value: str) -> str:
    if key == "printable_area":
        return ",".join(BED_COORD.findall(value)) or value
    if key in {"filament_start_gcode", "filament_end_gcode"} and value.startswith('"') and value.endswith('"'):
        return value[1:-1]
    return value


def workload_config(readback: dict[str, str]) -> dict[str, str]:
    config = {key: serialized_value(key, value) for key, value in readback.items()
              if key not in PROFILE_METADATA}
    # Exported layered G-code establishes FFF. The boolean defaults come
    # from upstream PrintConfig and apply when an option is not serialized.
    config.setdefault("printer_technology", "FFF")
    for key in DISABLED_DEFAULTS:
        config.setdefault(key, "0")
    for key in RETRACTION_OVERRIDES:
        # Print applies a nil filament override using the machine value.
        if key in config:
            config.setdefault("filament_" + key, config[key])
    thumbnail_specs = config.get("thumbnails", "").split(",")
    if all(THUMBNAIL_SPEC.fullmatch(item.strip()) for item in thumbnail_specs):
        # Explicit formats in each size override the preset's default format.
        config.pop("thumbnails_format", None)
    if (
        config.get("enable_prime_tower") == "0"
        and config.get("nozzle_diameter") == "0.4"
        and config.get("filament_diameter") == "1.75"
    ):
        # The single-filament plate has no inter-filament purges.
        config.pop("flush_volumes_matrix", None)
    return config


def gcode_evidence(path: Path) -> tuple[dict, dict[str, str]]:
    raw = path.read_bytes()
    text = raw.decode("utf-8")
    normalized = normalize_gcode_text(text)
    executable = hashlib.sha256()
    machine_commands = hashlib.sha256()
    progress_commands = hashlib.sha256()
    thumbnail_content = hashlib.sha256()
    thumbnails = 0
    in_thumbnail = False
    config: dict[str, str] = {}
    in_config = end_config = False
    aliases: dict[str, str] = {}
    commands: Counter[str] = Counter()
    first_path_xyz = None
    layer_positions = []
    filament_mm = None
    for line in text.splitlines():
        line = line.strip()
        if THUMBNAIL_START.match(line):
            in_thumbnail = True
            thumbnails += 1
        if in_thumbnail:
            thumbnail_content.update(line.encode("utf-8") + b"\n")
            if THUMBNAIL_END.match(line):
                in_thumbnail = False
            continue
        if line == "; CONFIG_BLOCK_START":
            if in_config or end_config:
                raise ValueError("Duplicate embedded G-code settings block")
            in_config = True
            continue
        if line == "; CONFIG_BLOCK_END":
            if not in_config:
                raise ValueError("Invalid embedded G-code settings block")
            in_config = False
            end_config = True
            continue
        if in_config:
            match = CONFIG_LINE.match(line)
            if match:
                key, value = match.groups()
                if key in config and config[key] != value:
                    # Upstream prints the plate coordinate, then the complete vector.
                    if key not in {"wipe_tower_x", "wipe_tower_y"} or float(config[key]) != float(
                        value.split(",")[0]
                    ):
                        raise ValueError(f"Conflicting embedded G-code values for {key}")
                    aliases[f"{key}_plate_1"] = config[key]
                config[key] = value
            continue
        if line.startswith((";Z:", "; Z_HEIGHT:")):
            layer_positions.append(line.split(":", 1)[1].strip())
        if line.startswith("; filament used [mm] = "):
            filament_mm = line.split("=", 1)[1].strip()
        command = line.partition(";")[0].strip()
        if command:
            token = command.split(maxsplit=1)[0].upper()
            commands[token] += 1
            if first_path_xyz is None and token in {"G0", "G1"}:
                words = dict(re.findall(r"([XYZ])(-?\d+(?:\.\d+)?)", command))
                if {"X", "Y"} <= words.keys():
                    first_path_xyz = words
            encoded = command.encode("utf-8") + b"\n"
            executable.update(encoded)
            if token == "M73":
                progress_commands.update(encoded)
            else:
                machine_commands.update(encoded)
    if in_thumbnail:
        raise ValueError("Missing G-code thumbnail end marker")
    if not end_config or not config:
        raise ValueError("Missing embedded G-code settings block")
    if not any(commands[key] for key in ("G0", "G1", "G2", "G3")):
        raise ValueError("G-code output contains no toolpath moves")
    if "bed_shape" in config:
        aliases["bed_shape"] = config.pop("bed_shape")
        if "printable_area" in config:
            if serialized_value("printable_area", config["printable_area"]) != serialized_value(
                "printable_area", aliases["bed_shape"]
            ):
                raise ValueError("Embedded printable_area and bed_shape disagree")
        else:
            config["printable_area"] = aliases["bed_shape"]
    # OWzx adds these compatibility copies of canonical embedded values.
    for alias, canonical in (("first_layer_height", "initial_layer_print_height"),
                             ("first_layer_temperature", "nozzle_temperature_initial_layer"),
                             ("first_layer_bed_temperature", "cool_plate_temp_initial_layer")):
        if (canonical in config and alias in config and
                (alias != "first_layer_bed_temperature" or config.get("curr_bed_type") == "Cool Plate")):
            try:
                equivalent = float(config[alias]) == float(config[canonical])
            except ValueError:
                equivalent = False
            if equivalent:
                aliases[alias] = config.pop(alias)
    summary = semantic_summary(normalized)
    summary["normalized_e_token_sum"] = summary.pop("total_e")
    evidence = {
        "raw_sha256": hashlib.sha256(raw).hexdigest(),
        "bytes": len(raw),
        "normalized_sha256": hashlib.sha256("\n".join(normalized).encode("utf-8")).hexdigest(),
        "normalized_lines": len(normalized),
        "executable_sha256": executable.hexdigest(),
        "machine_commands_sha256": machine_commands.hexdigest(),
        "m73_values_sha256": progress_commands.hexdigest(),
        "thumbnail_sha256": thumbnail_content.hexdigest(),
        "thumbnail_count": thumbnails,
        "executable_commands": dict(commands),
        "extrusion_modes": {key: commands[key] for key in ("M82", "M83", "G92")},
        "first_xy_move": first_path_xyz,
        "filament_used_mm": filament_mm,
        "layer_positions": layer_positions,
        "compatibility_aliases": aliases,
        **summary,
    }
    if not layer_positions and not evidence["layer_changes"]:
        raise ValueError("G-code output contains no layer markers")
    return evidence, config


def observe_output(sample: dict, output: Path, expected: dict, analysis: dict) -> None:
    outputs = sorted(output.glob("*.gcode"))
    sample["outputs"] = [str(p) for p in outputs]
    if sample["status"] != "ok":
        return
    if len(outputs) != 1 or not outputs[0].is_file() or outputs[0].stat().st_size == 0:
        sample["status"] = "missing_or_ambiguous_gcode"
        return
    path = outputs[0]
    try:
        summary, config = gcode_evidence(path)
    except (OSError, UnicodeError, ValueError) as exc:
        sample["status"], sample["error"] = "invalid_gcode", str(exc)
        return
    config_path = output / "effective-config.json"
    write_json(config_path, config)
    sample["effective_config"] = str(config_path)
    material = workload_config(config)
    sample["effective_workload_sha256"] = hashlib.sha256(
        json.dumps(material, sort_keys=True).encode("utf-8")
    ).hexdigest()
    sample["gcode"] = {"path": str(path), **summary}
    sample["requested_differences"] = requested_differences(expected, config, material)
    analysis.update(config)


def requested_differences(expected: dict, config: dict, material: dict) -> dict:
    differences = {}
    for key, value in expected.items():
        if key in PROFILE_METADATA:
            continue
        desired = ",".join(value) if isinstance(value, list) else value
        found = material.get(key)
        if found != desired:
            differences[key] = {"requested": value, "effective": found,
                                "embedded": config.get(key)}
    return differences


def machine_commands_with_line_numbers(path: Path):
    with path.open(encoding="utf-8") as stream:
        for number, line in enumerate(stream, 1):
            command = line.partition(";")[0].strip()
            if command and command.split(maxsplit=1)[0].upper() != "M73":
                yield {"line": number, "command": command}


def first_machine_difference(owzx: dict, orca: dict) -> dict:
    left = machine_commands_with_line_numbers(Path(owzx["gcode"]["path"]))
    right = machine_commands_with_line_numbers(Path(orca["gcode"]["path"]))
    with closing(left), closing(right):
        for a, b in zip_longest(left, right):
            if a is None or b is None or a["command"] != b["command"]:
                return {"owzx": a, "orca": b}
    return {}


SEMANTIC_FIELDS = ("machine_commands_sha256", "m73_values_sha256", "thumbnail_sha256",
                   "layer_changes", "layer_positions", "filament_used_mm")


def compare_records(owzx: dict, orca: dict, configs: dict) -> dict:
    if owzx["status"] != "ok" or orca["status"] != "ok":
        return {"eligible": False, "reasons": ["incomplete trial"]}
    left, right = configs["owzx"], configs["orca"]
    differences = {key: {"owzx": left.get(key), "orca": right.get(key)}
                   for key in sorted(left.keys() | right.keys()) if left.get(key) != right.get(key)}
    effective_left, effective_right = workload_config(left), workload_config(right)
    effective = {key: {"owzx": effective_left.get(key), "orca": effective_right.get(key)}
                 for key in sorted(effective_left.keys() | effective_right.keys())
                 if effective_left.get(key) != effective_right.get(key)}
    metadata = {key: differences[key] for key in sorted(PROFILE_METADATA & differences.keys())}
    explained = {key: difference for key, difference in differences.items()
                 if key not in metadata and key not in effective}
    # M73 only reports progress. Compare its ordered values and the complete
    # machine command stream independently of where an M73 enters that stream.
    semantic = {key: {side: trial["gcode"][key] for side, trial in (("owzx", owzx), ("orca", orca))}
                for key in SEMANTIC_FIELDS if owzx["gcode"][key] != orca["gcode"][key]}
    reasons = []
    if owzx["requested_differences"] or orca["requested_differences"]:
        reasons.append("requested settings differ from G-code readback")
    if effective:
        reasons.append("effective settings differ")
    if semantic:
        reasons.append("G-code semantics differ")
    result = {"eligible": not reasons, "reasons": reasons,
              "effective_config_differences": effective,
              "metadata_differences": metadata,
              "explained_readback_differences": explained,
              "semantic_differences": semantic,
              "normalized_equal": owzx["gcode"]["normalized_sha256"] == orca["gcode"]["normalized_sha256"],
              "executable_sequence_equal": owzx["gcode"]["executable_sha256"] == orca["gcode"]["executable_sha256"]}
    if "machine_commands_sha256" in semantic:
        result["first_machine_difference"] = first_machine_difference(owzx, orca)
    return result


def assemble_totals(model: dict, sides: tuple[str, ...], repeats: int) -> None:
    for side in sides:
        samples = [round_data["samples"][side] for round_data in model["rounds"]]
        valid = [sample for sample in samples if sample["status"] == "ok"]
        best = min(valid, key=lambda sample: sample["wall_ms"], default=None)
        model[side] = {
            "successful_rounds": len(valid),
            "total_ms": best["wall_ms"] if best else None,
            "min_round": best["round"] if best else None,
            "range_ms": [best["wall_ms"], max(sample["wall_ms"] for sample in valid)] if best else None,
            "peak_rss_mib": best["peak_rss_mib"] if best else None,
            "gcode_bytes": best["gcode"]["bytes"] if best else None,
            "layers": (best["gcode"]["layer_changes"] or len(best["gcode"]["layer_positions"])) if best else None,
        }
    complete = len(model["rounds"]) == repeats
    equivalents = [trial["comparison"] for trial in model["rounds"] if "comparison" in trial]
    eligible = (len(sides) == 2 and complete and len(equivalents) == repeats
                and all(evidence["eligible"] for evidence in equivalents))
    if eligible:
        # Independent repetitions must also produce a stable workload.
        signatures = {
            json.dumps([sample["effective_workload_sha256"],
                        *(sample["gcode"][key] for key in SEMANTIC_FIELDS)])
            for trial in model["rounds"] for sample in trial["samples"].values()
        }
        eligible = len(signatures) == 1
    model["status"] = "complete" if complete and all(
        model[side]["successful_rounds"] == repeats for side in sides
    ) else "failed"
    if len(sides) == 1:
        model["comparison_status"] = "single_cli"
    elif model["status"] != "complete":
        model["comparison_status"] = "incomplete"
    else:
        model["comparison_status"] = "equivalent" if eligible else "different_workloads"
    model["orca_over_owzx"] = (
        model["orca"]["total_ms"] / model["owzx"]["total_ms"]
        if eligible and model["owzx"]["total_ms"] > 0 else None
    )


def benchmark(owzx: Path, orca: Path | None, models: Path, output: Path,
              tiers: tuple[str, ...], repeats: int, timeout: float) -> dict:
    """Run the same fixed-plate 3MF and preserve all preparation and trial artifacts."""
    if not tiers or len(tiers) != len(set(tiers)) or set(tiers).difference(MODELS):
        raise ValueError("Select at least one known, unique CLI tier")
    if repeats < 1 or not math.isfinite(timeout) or timeout <= 0:
        raise ValueError("Repetitions and per-process timeout must be positive")
    binaries = {"owzx": owzx.resolve()}
    if orca is not None:
        binaries["orca"] = orca.resolve()
    for side, path in binaries.items():
        if not path.is_file() or not os.access(path, os.X_OK):
            raise ValueError(f"{side} CLI is not an executable file: {path}")
    output.mkdir(parents=True, exist_ok=True)
    artifact = Path(tempfile.mkdtemp(prefix="cli-slices-", dir=output.resolve()))
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen"}
    recorded_env = {key: value for key, value in env.items()
                    if key in {"QT_QPA_PLATFORM", "OMP_NUM_THREADS", "TBB_NUM_THREADS",
                               "OWZX_PERF_LOG", "OWZX_SLICE_THREADS"}}
    result = {
        "schema_version": SCHEMA_VERSION,
        "available": True,
        "artifact_root": str(artifact),
        "binaries": {side: binary_record(path) for side, path in binaries.items()},
        "repeats": repeats,
        "requested_tiers": list(tiers),
        "timeout_s": timeout,
        "timer": "monotonic process wall clock, spawn through exit after G-code export",
        "statistic": "minimum successful full-process observation per CLI",
        "cache": "fresh processes, no warm-up, OS file cache uncontrolled, no slicing cache requested",
        "rss": "macOS /usr/bin/time -l maximum resident set size in MiB, otherwise unavailable",
        "threads": {"policy": "binary defaults, shared environment", "logical_cpus": os.cpu_count(),
                    "environment": recorded_env},
        "models": {},
    }
    sides = tuple(binaries)
    for index, tier in enumerate(tiers):
        root = artifact / tier
        root.mkdir()
        src = (models / MODELS[tier]).resolve()
        model: dict = {"source": str(src), "rounds": []}
        result["models"][tier] = model
        try:
            model["source_file"] = file_record(src)
            profiles, expected = profile_files(root / "profiles", tier == "tower")
            model["profiles"] = profiles
            prepared = root / "on-bed" / src.name
            prepared.parent.mkdir()
            stl, mesh = on_bed_stl(src, prepared)
            model["preparation_mesh"] = {**file_record(stl), **mesh}
            project = root / f"{src.stem}.3mf"
            arranged = root / "arranged" / project.name
            arranged.parent.mkdir()
            preparation_cmd = [str(binaries["owzx"]), "--load", str(stl), "--load-settings",
                               profiles["owzx"]["path"], "--arrange", "--output-dir", str(root),
                               "--export-3mf", str(arranged)]
            model["preparation"] = run_trial(preparation_cmd, root / "prepare.log", timeout, env)
            if model["preparation"]["status"] != "ok":
                raise ValueError("Fixed-plate 3MF preparation failed")
            model["arranged_input"] = file_record(arranged)
            placement = prepare_fixed_plate(arranged, project)
            model["input"] = {**file_record(project), **placement}
        except (OSError, ValueError, KeyError, zipfile.BadZipFile, ET.ParseError) as exc:
            model.update(status="failed", comparison_status="incomplete", error=str(exc))
            continue
        for i in range(repeats):
            order = sides if (i + index) % 2 == 0 else sides[::-1]
            samples: dict = {}
            trial = {"round": i + 1, "order": order, "samples": samples}
            model["rounds"].append(trial)
            for side in order:
                out = root / f"round-{i + 1}" / side
                out.mkdir(parents=True)
                binary = str(binaries[side])
                if side == "owzx":
                    cmd = [binary, "--load", str(project), "--load-settings", profiles["owzx"]["path"],
                           "--slice", "--plate", "1", "--output-dir", str(out), "--quiet"]
                else:
                    settings = profiles["machine"]["path"] + ";" + profiles["process"]["path"]
                    cmd = [binary, "--arrange", "0", "--orient", "0", "--load-settings", settings,
                           "--load-filaments", profiles["filament"]["path"],
                           "--slice", "1", "--outputdir", str(out), str(project)]
                sample = run_trial(cmd, out / "command.log", timeout, env, measure_rss=True)
                sample["round"] = i + 1
                samples[side] = sample
        # Inspect exported paths after timing all trials for this model.
        for trial in model["rounds"]:
            samples = trial["samples"]
            configs = {side: {} for side in sides}
            for side, sample in samples.items():
                observe_output(sample, Path(sample["log"]).parent, expected, configs[side])
            if len(sides) == 2:
                trial["comparison"] = compare_records(samples["owzx"], samples["orca"], configs)
        assemble_totals(model, sides, repeats)
    result["status"] = ("complete" if all(model["status"] == "complete"
                                         for model in result["models"].values()) else "failed")
    return result


def markdown_rows(comparison: dict, labels: dict | None = None) -> list[str]:
    def timing(model: dict, side: str) -> str:
        value = model.get(side, {}).get("total_ms")
        return f"{value:.1f}" if value is not None else "—"

    rows = ["| Model | OWzx CLI wall (ms) | Orca CLI wall (ms) | Workload check | Orca / OWzx |",
            "|---|---:|---:|---|---:|"]
    for tier, model in comparison.get("models", {}).items():
        ratio = model.get("orca_over_owzx")
        status = model.get("comparison_status", "historical observations")
        ratio_text = f"{ratio:.2f}x" if ratio is not None and status == "equivalent" else "—"
        rows.append(f"| {(labels or {}).get(tier, tier)} | {timing(model, 'owzx')} | "
                    f"{timing(model, 'orca')} | {status.replace('_', ' ')} | {ratio_text} |")
    return rows
