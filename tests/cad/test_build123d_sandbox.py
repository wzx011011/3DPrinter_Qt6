from __future__ import annotations

import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
RUNNER_PATH = os.path.join(REPO_ROOT, "scripts", "cad", "run_build123d_sandbox.py")

HAS_BUILD123D = importlib.util.find_spec("build123d") is not None


L_BRACKET_SCRIPT = """from build123d import *

PARAMS = {
    "arm_length": 50.0,    # min=20, max=150, step=1, unit=mm, label=Horizontal Arm
    "arm_height": 40.0,    # min=20, max=150, step=1, unit=mm, label=Vertical Arm
    "width": 25.0,         # min=10, max=100, step=1, unit=mm
    "thickness": 5.0,      # min=2, max=20, step=0.5, unit=mm
    "hole_diameter": 4.5,  # min=2, max=12, step=0.5, unit=mm
    "fillet_radius": 2.0,  # min=0.5, max=6, step=0.5, unit=mm
}

with BuildPart() as part:
    Box(
        PARAMS["arm_length"],
        PARAMS["width"],
        PARAMS["thickness"],
        align=(Align.MIN, Align.CENTER, Align.MIN),
    )
    Box(
        PARAMS["thickness"],
        PARAMS["width"],
        PARAMS["arm_height"],
        align=(Align.MIN, Align.CENTER, Align.MIN),
    )
    fillet(part.edges().filter_by(Axis.Y), radius=PARAMS["fillet_radius"])
    with Locations((PARAMS["arm_length"] * 0.65, 0, PARAMS["thickness"])):
        Hole(radius=PARAMS["hole_diameter"] / 2.0)
    with BuildSketch(Plane.YZ.offset(PARAMS["thickness"])):
        with Locations((0, PARAMS["arm_height"] * 0.65)):
            Circle(radius=PARAMS["hole_diameter"] / 2.0)
    extrude(amount=-PARAMS["thickness"], mode=Mode.SUBTRACT)

RESULT = part.part
"""


def run_runner(
    script_text: str,
    out_dir: str,
    extra_args: list[str] | None = None,
    timeout: float = 60.0,
) -> dict:
    script_path = os.path.join(out_dir, "script.py")
    os.makedirs(out_dir, exist_ok=True)
    with open(script_path, "w", encoding="utf-8") as f:
        f.write(script_text)
    result_path = os.path.join(out_dir, "cad_result.json")
    cmd = [
        sys.executable,
        RUNNER_PATH,
        "--script",
        script_path,
        "--out-dir",
        out_dir,
        "--result-json",
        result_path,
    ]
    if extra_args:
        cmd.extend(extra_args)
    try:
        subprocess.run(cmd, capture_output=True, text=True, check=False, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        raise AssertionError(
            f"build123d sandbox runner timed out after {timeout}s"
        ) from exc
    with open(result_path, "r", encoding="utf-8") as f:
        return json.load(f)


class Build123dSandboxTests(unittest.TestCase):
    def test_ast_blocks_forbidden_imports_and_builtins(self) -> None:
        bad_scripts = [
            "import os\nprint(os.getcwd())\n",
            "from subprocess import Popen\n",
            "import sys\n",
            "from . import foo\n",
            "x = open('/etc/passwd')\n",
            "y = eval('1+1')\n",
            "z = exec('pass')\n",
            "w = __import__('os')\n",
            "g = ().__class__.__mro__[1].__subclasses__()\n",
        ]
        for idx, code in enumerate(bad_scripts):
            with tempfile.TemporaryDirectory() as tmp:
                res = run_runner(code, os.path.join(tmp, f"case_{idx}"))
                self.assertFalse(res["ok"], f"Script {idx} should be rejected: {code}")
                self.assertEqual(res["errorType"], "security_violation")
                self.assertTrue(len(res["securityViolations"]) >= 1)

    def test_syntax_error_reports_line_and_stderr(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner("from build123d import *\ndef broken(:\n  pass\n", tmp)
            self.assertFalse(res["ok"])
            self.assertEqual(res["errorType"], "syntax_error")
            self.assertGreaterEqual(res["errorLine"], 1)
            self.assertIn("SyntaxError", res["stderr"])

    def test_check_only_extracts_params_and_schema(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(L_BRACKET_SCRIPT, tmp, ["--check-only", "--name", "L_Bracket"])
            self.assertTrue(res["ok"])
            self.assertEqual(res["params"]["arm_length"], 50.0)
            schema_map = {p["name"]: p for p in res["paramSchema"]}
            self.assertEqual(schema_map["arm_length"]["min"], 20)
            self.assertEqual(schema_map["arm_length"]["max"], 150)
            self.assertEqual(schema_map["arm_length"]["step"], 1)
            self.assertEqual(schema_map["arm_length"]["unit"], "mm")
            self.assertEqual(schema_map["arm_length"]["label"], "Horizontal Arm")
            self.assertFalse(schema_map["arm_length"]["inferredBounds"])

    @unittest.skipUnless(HAS_BUILD123D, "build123d is not installed in this Python interpreter")
    def test_l_bracket_step_stl_watertight_and_param_override(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res1 = run_runner(
                L_BRACKET_SCRIPT,
                os.path.join(tmp, "r1"),
                ["--name", "L_Bracket"],
            )
            self.assertTrue(res1["ok"], res1)
            self.assertTrue(os.path.isfile(res1["stepPath"]))
            self.assertTrue(os.path.isfile(res1["stlPath"]))
            geo1 = res1["geometry"]
            self.assertTrue(geo1["watertight"])
            self.assertTrue(geo1["brepValid"])
            self.assertTrue(geo1["brepManifold"])
            self.assertEqual(geo1["openEdges"], 0)
            self.assertGreater(geo1["triangleCount"], 100)
            self.assertAlmostEqual(geo1["sizeMm"]["x"], 50.0, places=2)
            self.assertAlmostEqual(geo1["sizeMm"]["y"], 25.0, places=2)
            self.assertAlmostEqual(geo1["sizeMm"]["z"], 40.0, places=2)

            res2 = run_runner(
                L_BRACKET_SCRIPT,
                os.path.join(tmp, "r2"),
                ["--name", "L_Bracket", "--params-json", json.dumps({"arm_length": 80.0})],
            )
            self.assertTrue(res2["ok"], res2)
            self.assertAlmostEqual(res2["geometry"]["sizeMm"]["x"], 80.0, places=2)
            self.assertGreater(res2["geometry"]["volumeCm3"], geo1["volumeCm3"])

    @unittest.skipUnless(HAS_BUILD123D, "build123d is not installed in this Python interpreter")
    def test_topology_error_returns_structured_traceback(self) -> None:
        bad_topo = (
            "from build123d import *\n"
            "with BuildPart() as p:\n"
            "    Box(10, 10, 10)\n"
            "    fillet(p.edges(), radius=50.0)\n"
            "RESULT = p.part\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(bad_topo, tmp)
            self.assertFalse(res["ok"])
            self.assertEqual(res["errorType"], "runtime_error")
            self.assertGreater(res["errorLine"], 0)
            self.assertIn("fillet", res["stderr"])

    @unittest.skipUnless(HAS_BUILD123D, "build123d is not installed in this Python interpreter")
    def test_build_steps_capture_auto_and_explicit_step_snapshots(self) -> None:
        # 1) Multi-feature script without explicit STEP() calls -> automatic step capture.
        with tempfile.TemporaryDirectory() as tmp:
            res_auto = run_runner(
                L_BRACKET_SCRIPT,
                os.path.join(tmp, "auto"),
                ["--name", "L_Bracket_Auto"],
            )
            self.assertTrue(res_auto["ok"], res_auto)
            steps = res_auto.get("buildSteps", [])
            self.assertGreaterEqual(len(steps), 3, f"Expected >=3 auto buildSteps, got {steps}")
            self.assertEqual(steps[-1]["stlPath"], res_auto["stlPath"])
            for idx, st in enumerate(steps):
                self.assertEqual(st["index"], idx)
                self.assertTrue(st["title"])
                self.assertTrue(os.path.isfile(st["stlPath"]), f"Missing step STL: {st}")
                self.assertGreater(st["triangleCount"], 0)
                self.assertGreater(st["volumeCm3"], 0.0)
            # First Box has less volume than the union of both Boxes (step 1).
            self.assertLess(steps[0]["volumeCm3"], steps[1]["volumeCm3"])

        # 2) Multi-feature script with explicit STEP("...") calls -> preserves human titles.
        explicit_script = """from build123d import *

PARAMS = {
    "radius": 20.0,
    "height": 8.0,
    "bore": 8.0,
}

with BuildPart() as part:
    Cylinder(radius=PARAMS["radius"], height=PARAMS["height"], align=(Align.CENTER, Align.CENTER, Align.MIN))
    STEP("拉伸圆柱主体")
    with Locations((0, 0, PARAMS["height"])):
        Cylinder(radius=PARAMS["radius"] * 0.5, height=5.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
    STEP("长出中心凸台")
    Cylinder(radius=PARAMS["bore"] / 2.0, height=PARAMS["height"] + 10.0, align=(Align.CENTER, Align.CENTER, Align.MIN), mode=Mode.SUBTRACT)
    STEP("切除中心轴孔")

RESULT = part.part
"""
        with tempfile.TemporaryDirectory() as tmp:
            res_exp = run_runner(
                explicit_script,
                os.path.join(tmp, "explicit"),
                ["--name", "Explicit_Part"],
            )
            self.assertTrue(res_exp["ok"], res_exp)
            steps = res_exp.get("buildSteps", [])
            self.assertEqual(
                [s["title"] for s in steps],
                ["拉伸圆柱主体", "长出中心凸台", "切除中心轴孔"],
            )
            self.assertEqual(steps[-1]["stlPath"], res_exp["stlPath"])
            for st in steps:
                self.assertTrue(os.path.isfile(st["stlPath"]))
                self.assertGreater(st["triangleCount"], 0)


if __name__ == "__main__":
    unittest.main()
