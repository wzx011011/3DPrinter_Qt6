"""Exercise the benchmark commands and reports with controlled subprocesses."""
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[2]
PUBLIC = ROOT / "scripts" / "perf" / "run_public_benchmark.py"
DASHBOARD = PUBLIC.with_name("run_benchmark_dashboard.py")

FAKE_PROGRAM = r'''
import json
import os
from pathlib import Path
import sys
import time
import zipfile

args = sys.argv[1:]
cmd = Path(sys.argv[0]).name

def argument(flag):
    return args[args.index(flag) + 1]

if args == ["--version"]:
    print(cmd + " 1.0")
elif cmd == "PerfBench":
    assert os.environ["QT_QPA_PLATFORM"] == "offscreen"
    if os.environ.get("FAKE_MODE") != "no_stage_report":
        Path(os.environ["PERF_BENCH_REPORT"]).write_text(json.dumps({"models": {"400k": {
            "load_ms": 11, "arrange_async_ms": 999, "arrange_total_ms": 37,
            "arrange_dispatch_ms": 1, "arrange_first_total_ms": 69, "mem_after_load_mib": 123,
            "mem_after_slice_mib": 141, "preview_parse_ms": 5,
        }}}))
elif cmd == "OWzxSlicer":
    assert args == ["--open-page", "home", "--skip-first-run"]
    startup = Path(os.environ["OWZX_DIAGNOSTIC_DIR"])
    assert not list(startup.iterdir())
    assert os.environ["OWZX_ALLOW_MULTIPLE_INSTANCES"] == "1"
    if sys.platform == "darwin":
        for key in ("HOME", "CFFIXED_USER_HOME", "OWZX_ISOLATED_HOME"):
            assert Path(os.environ[key]) == startup.parent
    (startup / "startup_diagnostics.log").write_text("Startup open-page handled: home")
    time.sleep(10)
elif "--export-3mf" in args:
    assert cmd == "owzx-cli" and "--arrange" in args
    assert Path(argument("--load")).suffix == ".stl"
    with zipfile.ZipFile(argument("--export-3mf"), "w") as archive:
        archive.writestr("3D/3dmodel.model",
                         '<model unit="millimeter"><build><item objectid="2" '
                         'transform="1 0 0 0 1 0 0 0 1 128 128 0"/></build></model>')
        archive.writestr("Metadata/model_settings.config",
                         '<config><plate><model_instance/><metadata key="bed_type" '
                         'value="Default Plate"/></plate></config>')
elif "--slice" not in args:
    assert args[0] == {"owzx-cli": "--load", "OrcaSlicer": "--info"}[cmd]
    assert Path(args[1]).is_file()
    print(f"{cmd} inspected a model")
else:
    assert os.environ["QT_QPA_PLATFORM"] == "offscreen"
    assert "--slice" in args
    if cmd == "owzx-cli":
        assert argument("--plate") == "1"
        assert "--arrange" not in args and "--orient" not in args
        output = Path(argument("--output-dir"))
        model = Path(argument("--load"))
        settings = json.loads(Path(argument("--load-settings")).read_text())
    else:
        assert cmd == "OrcaSlicer"
        assert argument("--arrange") == argument("--orient") == "0"
        assert argument("--slice") == "1"
        output = Path(argument("--outputdir"))
        model = Path(args[-1])
        settings = {}
        for path in [*argument("--load-settings").split(";"), argument("--load-filaments")]:
            settings.update(json.loads(Path(path).read_text()))
        assert settings["type"] == "filament"
        for preset_key in ("type", "name", "from", "filament_id"):
            settings.pop(preset_key)
    with zipfile.ZipFile(model) as archive:
        metadata = archive.read("Metadata/model_settings.config")
        assert b'key="bed_type" value="Cool Plate"' in metadata
        assert b'key="locked" value="true"' in metadata
    assert settings["filament_flow_ratio"] == ["1"]
    assert settings["support_interface_top_layers"] == "2"
    assert settings["change_filament_gcode"] == "; benchmark filament change"
    assert settings["thumbnails"] == "96x96/PNG, 300x300/PNG"
    assert settings["enable_support"] == ("1" if "tower" in model.name else "0")
    assert not list(output.glob("*.gcode"))
    mode = os.environ.get("FAKE_MODE", "")
    second_orca_trial = cmd == "OrcaSlicer" and output.parent.name == "round-2"
    if second_orca_trial and mode == "error":
        print("deliberate CLI error")
        sys.exit(7)
    if second_orca_trial and mode == "timeout":
        time.sleep(10)
    if second_orca_trial and mode == "no_gcode":
        sys.exit(0)
    if second_orca_trial and mode == "empty":
        (output / "slice.gcode").touch()
        sys.exit(0)
    if second_orca_trial and mode == "ambiguous":
        (output / "extra.gcode").touch()
    if cmd == "OrcaSlicer" and mode == "config_mismatch":
        settings["filament_flow_ratio"] = ["0.92"]
    if cmd == "OrcaSlicer" and mode == "retraction_mismatch":
        settings["filament_retraction_length"] = ["1"]
    path_x = 132 if cmd == "OrcaSlicer" and mode == "path_mismatch" else 130
    progress = "M73 P10 R3" if mode == "progress_value" and cmd == "OrcaSlicer" else "M73 P10 R2"
    move = f"G1 X{path_x} Y131 E0.2"
    extrusion = [progress, move] if cmd == "owzx-cli" else [move, progress]
    gcode = ["; generated by " + cmd, ";LAYER_CHANGE", ";Z:0.2", "M83",
             *extrusion, "; filament used [mm] = 0.20", "; CONFIG_BLOCK_START",
             "; wipe_tower_x = 15.000", "; wipe_tower_x = 15"]
    if cmd == "owzx-cli":
        settings.pop("filament_retract_lift_above")
    else:
        settings["printer_agent"] = "crealityprint"
        settings["thumbnails_format"] = "PNG"
    for key, val in settings.items():
        if isinstance(val, list):
            val = ",".join(val)
        gcode.append(f"; {key} = {val}")
    gcode.append("; CONFIG_BLOCK_END")
    (output / "slice.gcode").write_text("\n".join(gcode) + "\n")
'''


@unittest.skipUnless(os.name == "posix", "fixture executables use Unix shebangs")
class CliBenchmarkTests(unittest.TestCase):
    def setUp(self):
        out = ROOT / "build" / "perf_out"
        out.mkdir(parents=True, exist_ok=True)
        directory = tempfile.TemporaryDirectory(prefix="cli-benchmark-tests-", dir=out)
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.models = self.work / "models"
        self.models.mkdir()
        triangle = struct.pack("<12fH", 0, 0, 1, 0, 0, -1, 0, 1, -1, 1, 0, -1, 0)
        for stem in ("bench_sphere_400k", "bench_overhang_tower"):
            (self.models / (stem + ".stl")).write_bytes(b"fixture".ljust(80, b"\0")
                                                       + struct.pack("<I", 1) + triangle)
        for executable in ("owzx-cli", "OrcaSlicer", "PerfBench", "OWzxSlicer"):
            path = self.work / executable
            path.write_text(f"#!{sys.executable}\n" + FAKE_PROGRAM)
            path.chmod(0o755)

    def execute(self, script, args, mode=""):
        env = {**os.environ, "PYTHONDONTWRITEBYTECODE": "1", "FAKE_MODE": mode}
        return subprocess.run([sys.executable, str(script), *map(str, args)], env=env,
                              text=True, capture_output=True, timeout=30, check=False)

    def run_public(self, mode="", *extra):
        json_file, md_file = self.work / "public.json", self.work / "public.md"
        run = self.execute(PUBLIC, [
            "--owzx-cli", self.work / "owzx-cli", "--orca-cli", self.work / "OrcaSlicer",
            "--models", self.models, "--runs", "2", "--cli-tiers", "400k",
            "--out-json", json_file, "--out-md", md_file, *extra,
        ], mode)
        return run, json.loads(json_file.read_text()), md_file.read_text()

    def test_public_runs_both_commands_with_equal_inputs_and_reports_native_stages(self):
        run, report, markdown = self.run_public("", "--owzx-perfbench", self.work / "PerfBench")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn(report["metadata"]["captured_utc"], markdown)
        stage = report["implementations"]["OWzxSlicer"]["stages"]["models"]["400k"]
        self.assertEqual(stage["arrange_total_ms_samples"], [37, 37])
        self.assertEqual(stage["max_sampled_rss_mib"], 141)
        self.assertEqual(stage["arrange_dispatch_ms"], 1)
        self.assertEqual(stage["arrange_first_total_ms"], 69)
        self.assertNotIn("arrange_async_ms", stage)
        self.assertIn("| 400k | 11 | 37 | n/a | 5 | 141 |", markdown)
        model = report["unified_cli"]["models"]["400k"]
        self.assertEqual(model["input"]["instances"], 1)
        self.assertEqual(model["input"]["bed_type"], "Cool Plate")
        self.assertEqual(model["preparation_mesh"]["translation_z_mm"], 1)
        self.assertEqual([trial["order"] for trial in model["rounds"]],
                         [["owzx", "orca"], ["orca", "owzx"]])
        for trial in model["rounds"]:
            samples = trial["samples"]
            self.assertEqual(samples["owzx"]["command"][2], samples["orca"]["command"][-1])
            self.assertEqual(samples["orca"]["command"][-1], model["input"]["path"])
            self.assertEqual(samples["owzx"]["gcode"]["machine_commands_sha256"],
                             samples["orca"]["gcode"]["machine_commands_sha256"])
            self.assertFalse(trial["comparison"]["executable_sequence_equal"])
            self.assertEqual(trial["comparison"]["metadata_differences"].get("printer_agent"),
                             {"owzx": None, "orca": "crealityprint"})
            self.assertNotIn("printer_agent", trial["comparison"]["effective_config_differences"])
            self.assertIn("thumbnails_format", trial["comparison"]["explained_readback_differences"])
            self.assertTrue(trial["comparison"]["eligible"])
            self.assertTrue(all(Path(sample["effective_config"]).exists()
                                for sample in samples.values()))
        self.assertEqual(model["comparison_status"], "equivalent")
        self.assertAlmostEqual(model["orca_over_owzx"],
                               model["orca"]["total_ms"] / model["owzx"]["total_ms"])
        self.assertIn(f"{model['orca_over_owzx']:.2f}x", markdown)

    def test_failed_round_cannot_establish_equivalence(self):
        for mode, status, exit_code in (
            ("error", "exit_error", 7),
            ("no_gcode", "missing_or_ambiguous_gcode", 0),
            ("empty", "missing_or_ambiguous_gcode", 0),
            ("ambiguous", "missing_or_ambiguous_gcode", 0),
            ("timeout", "timeout", None),
        ):
            with self.subTest(mode=mode):
                run, report, md = self.run_public(mode, "--timeout", "1")
                self.assertEqual(run.returncode, 1, run.stdout + run.stderr)
                model = report["unified_cli"]["models"]["400k"]
                self.assertEqual(model["orca"]["successful_rounds"], 1)
                second = model["rounds"][1]["samples"]["orca"]
                self.assertEqual((second["status"], second["exit_code"]), (status, exit_code))
                self.assertIsNone(model["orca_over_owzx"])
                self.assertIn("| incomplete | — |", md)

    def test_output_settings_and_path_differences_gate_ratio(self):
        for mode, difference in (("config_mismatch", "effective_config_differences"),
                                 ("retraction_mismatch", "effective_config_differences"),
                                 ("path_mismatch", "semantic_differences"),
                                 ("progress_value", "semantic_differences")):
            with self.subTest(mode=mode):
                run, report, md = self.run_public(mode)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                model = report["unified_cli"]["models"]["400k"]
                pair = model["rounds"][0]["comparison"]
                self.assertTrue(pair[difference])
                self.assertFalse(pair["eligible"])
                if mode == "retraction_mismatch":
                    self.assertEqual(pair["effective_config_differences"]["filament_retraction_length"],
                                     {"owzx": None, "orca": "1"})
                    self.assertNotIn("filament_retraction_length", pair["metadata_differences"])
                    self.assertNotIn("filament_retraction_length", pair["explained_readback_differences"])
                if mode == "path_mismatch":
                    self.assertIn("X130", pair["first_machine_difference"]["owzx"]["command"])
                if mode == "progress_value":
                    self.assertIn("m73_values_sha256", pair["semantic_differences"])
                self.assertIsNone(model["orca_over_owzx"])
                self.assertIn("| different workloads | — |", md)

    def test_missing_stage_report_is_a_failure_with_retained_rounds(self):
        run, report, md = self.run_public("no_stage_report", "--owzx-perfbench",
                                          self.work / "PerfBench")
        self.assertEqual(run.returncode, 1)
        stage = report["implementations"]["OWzxSlicer"]["stages"]
        self.assertEqual(stage["models"], {})
        self.assertEqual([r["status"] for r in stage["rounds"]],
                         ["invalid_or_missing_report"] * 2)
        self.assertIn("Native run status: failed", md)

    def test_dashboard_preserves_real_pair_observations_and_gates_old_render(self):
        out = self.work / "dashboard"
        result = self.execute(DASHBOARD, [
            "--perfbench", self.work / "PerfBench", "--owzx-cli", self.work / "owzx-cli",
            "--orca-bin", self.work / "OrcaSlicer", "--models-dir", self.models,
            "--tiers", "400k", "--cli-tiers", "tower", "--cli-repeats", "2", "--out-dir", out,
        ], "path_mismatch")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        report = json.loads((out / "latest.json").read_text())
        self.assertEqual(report["models"]["400k"]["arrange_total_ms"], 37)
        pin = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD:third_party/OrcaSlicer"],
                             text=True, capture_output=True, check=True).stdout.strip()
        self.assertEqual(report["environment"]["upstream_gitlink"], pin)
        model = report["unified_cli"]["models"]["tower"]
        self.assertEqual(model["comparison_status"], "different_workloads")
        probes = report["unified_cli"]["import_probes"]
        self.assertEqual(probes["status"], "complete")
        for trial in probes["models"]["400k"]["rounds"]:
            commands = {side: sample["command"][1] for side, sample in trial["samples"].items()}
            self.assertEqual(commands, {"owzx": "--load", "orca": "--info"})
        md = (out / "README.md").read_text()
        self.assertIn(pin, md)
        self.assertIn(report["perfbench"]["sha256"], md)
        self.assertIn("| **400k Sphere** | 11.0 ms | 37.0 ms |", md)
        self.assertIn("| different workloads | — |", md)
        svg = out / "charts" / "owzx_vs_orca_unified.svg"
        self.assertIn("different workloads", svg.read_text())
        html = (out / "index.html").read_text()
        self.assertEqual(json.loads(re.search(r"const REPORT_DATA = (\{.*\});", html)[1]), report)

        old = ROOT / "docs" / "benchmarks" / "latest.json"
        result = self.execute(DASHBOARD, ["--render-only", old, "--out-dir", self.work / "old"])
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        old_md = (self.work / "old" / "README.md").read_text()
        self.assertIn("| historical observations | — |", old_md)
        self.assertNotIn("1.20x–2.35x", old_md)


    def test_dashboard_distinguishes_native_layers_cli_workloads_and_missing_metrics(self):
        report = {
            "environment": {"os": "Fixture", "cpu": "test", "upstream_gitlink": "abcdef123456"},
            "models": {"400k": {"slice_ms": 545, "preview_parse_ms": 36,
                                "mem_after_preview_mib": 401.7, "mem_after_slice_mib": 350,
                                "slice_steps_ms": {"support": 10, "perimeters": 0}},
                       "tower": {"preview_layer_count": 697},
                       "5m": {"load_ms": 300}},
            "unified_cli": {"models": {"tower": {
                "comparison_status": "different_workloads",
                "rounds": [{"samples": {side: {"status": "ok", "gcode": {"layer_changes": 500}}
                                        for side in ("owzx", "orca")}}],
            }}},
        }
        source = self.work / "input.json"
        out = self.work / "render"
        source.write_text(json.dumps(report))
        cmd = ["--render-only", source, "--out-dir", out]
        run = self.execute(DASHBOARD, cmd)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        md = (out / "README.md").read_text()
        html = (out / "index.html").read_text()
        svg = out / "charts" / "optimization_tracker.svg"
        chart = " ".join(ET.parse(svg).getroot().itertext())
        for text in (md, html, chart):
            for stale in ("40ecc66f", "1,372", "5,036 ms", "0 QML warnings",
                          "Zero QML warnings", "zero startup warnings", "354 ms", "Pre-Opt"):
                self.assertNotIn(stale, text)
        self.assertIn("abcdef123456", md)
        self.assertIn("| Overhang Tower | 697 | 500 | 500 |", md)
        self.assertIn("Not measured", md)
        self.assertIn("Current", chart)
        self.assertNotIn("Baseline", chart)
        self.assertIn("545.0 ms", chart)
        self.assertIn("51.7 MiB", chart)
        self.assertNotIn("300.0 ms", chart)  # incomplete 5m stage sum
        self.assertIn("| **400k Sphere** | — | 0 ms (0.0%)", md)
        for file in (out / "charts").glob("*.svg"):
            ET.parse(file)
        kpis = json.loads(re.search(r"const KPI_ROWS = (\[.*\]);", html)[1])
        self.assertTrue(all(row["baseline"] is None for row in kpis))
        self.assertTrue(any(row["current"] == 545 and row["target"] is None for row in kpis))

        baseline = self.work / "base.json"
        baseline.write_text(json.dumps({"environment": report["environment"],
                                        "models": {"400k": {"slice_ms": 800}}}))
        report["startup"] = {"status": "ok", "startup_ms": 417.5, "idle_rss_mib": 132.8}
        report["models"]["400k"]["mem_after_preview_mib"] = 348
        source.write_text(json.dumps(report))
        run = self.execute(DASHBOARD, [*cmd, "--baseline", baseline])
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        md = (out / "README.md").read_text()
        chart = " ".join(ET.parse(svg).getroot().itertext())
        self.assertIn("Baseline", chart)
        self.assertIn("800.0 ms", chart)
        self.assertIn("-2.0 MiB", chart)
        self.assertIn("417.5 ms", md)
        self.assertIn("132.8 MiB", md)
        self.assertNotIn("First Frame", md)
        self.assertNotIn("520 ms", chart)  # no guessed 65% slice target

        report["startup"] = {"status": "timeout", "startup_ms": None}
        report["unified_cli"]["models"]["tower"]["rounds"].append({"samples": {
            "owzx": {"status": "ok", "gcode": {"layer_changes": 499}},
            "orca": {"status": "timeout"},
        }})
        source.write_text(json.dumps(report))
        run = self.execute(DASHBOARD, cmd)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        md = (out / "README.md").read_text()
        self.assertIn("| Overhang Tower | 697 | 500, 499 | 500, — |", md)
        self.assertIn("timeout", md)
        self.assertNotIn("417.5 ms", md)
        self.assertNotIn("Baseline", svg.read_text())

    def test_startup_diagnostics_use_a_fresh_writable_directory(self):
        old_log = self.work / "startup_diagnostics.log"
        old_log.write_text("old marker")
        result, report, _ = self.run_public("", "--owzx-app", self.work / "OWzxSlicer")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        startup = report["implementations"]["OWzxSlicer"]["cold_start"]
        dirs = {sample["diagnostics_dir"] for sample in startup["rounds"]}
        self.assertEqual(len(dirs), 2)
        self.assertTrue(all(Path(sample["log"]).is_file() for sample in startup["rounds"]))
        self.assertEqual(old_log.read_text(), "old marker")


if __name__ == "__main__":
    unittest.main()
