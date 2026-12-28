from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
import unittest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
RUNNER_PATH = os.path.join(REPO_ROOT, "scripts", "cad", "run_threejs_sandbox.mjs")
NODE_BIN = shutil.which("node") or "/opt/homebrew/bin/node"


def _threejs_packages_ready() -> bool:
    if not os.path.isfile(NODE_BIN):
        return False
    env_dir = os.environ.get("OWZX_THREEJS_NODE_MODULES", "").strip()
    candidates = []
    if env_dir:
        candidates.append(env_dir)
        candidates.append(os.path.join(env_dir, "node_modules"))
    candidates.append(os.path.expanduser("~/.cache/owzx-threejs-sandbox/node_modules"))
    for d in candidates:
        if os.path.isfile(os.path.join(d, "three", "build", "three.module.js")) and os.path.isfile(
            os.path.join(d, "manifold-3d", "manifold.js")
        ):
            return True
    return False


HAS_THREEJS_SANDBOX = _threejs_packages_ready()

# Stylized parametric Mecha Robot composed of 19 overlapping Three.js primitives
# (boxes, cylinders, spheres, cones, torus, icosahedron, and mirrored limbs).
# Authored in Z-up coordinates (Z = height): Y_UP must stay EXPLICITLY false,
# because an undeclared Y_UP now defaults to true in the runner.
MECHA_SCRIPT = """
const Y_UP = false;
const PARAMS = {
  torso_width: 34.0,   // min=24, max=60, step=1, unit=mm, label=Torso Width
  torso_height: 36.0,  // min=24, max=60, step=1, unit=mm, label=Torso Height
  leg_height: 34.0,    // min=20, max=60, step=1, unit=mm, label=Leg Height
  head_radius: 11.0,   // min=7, max=18, step=0.5, unit=mm, label=Head Radius
  arm_spread: 1.0,     // min=0.8, max=1.5, step=0.05, unit=x, label=Arm Spread
};

const robot = new THREE.Group();

// 1-2: Left & Right Feet (Box) + 3-4: Ankle Collars (Cylinder) + 5-6: Legs (Cylinder)
for (const side of [-1, 1]) {
  const foot = new THREE.Mesh(new THREE.BoxGeometry(11, 16, 6));
  foot.position.set(side * 10, 0, 3);
  robot.add(foot);

  const ankle = new THREE.Mesh(new THREE.CylinderGeometry(4.5, 5.5, 8, 20));
  ankle.rotation.x = Math.PI / 2;
  ankle.position.set(side * 10, 1, 8);
  robot.add(ankle);

  const leg = new THREE.Mesh(new THREE.CylinderGeometry(5.5, 5.0, PARAMS.leg_height, 24));
  leg.rotation.x = Math.PI / 2;
  leg.position.set(side * 10, 1, 6 + PARAMS.leg_height * 0.5);
  robot.add(leg);
}
STEP("搭建双足与腿甲", robot);

// 7: Pelvis block (Box) + 8: Torso core (Box) + 9: Chest reactor ring (Torus) + 10: Backpack (Box)
const pelvis = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.torso_width * 0.82, 18, 12));
pelvis.position.set(0, 0, PARAMS.leg_height + 4);
robot.add(pelvis);

const torsoZ = PARAMS.leg_height + 6 + PARAMS.torso_height * 0.5;
const torso = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.torso_width, 22, PARAMS.torso_height));
torso.position.set(0, 0, torsoZ);
robot.add(torso);

const reactor = new THREE.Mesh(new THREE.TorusGeometry(6.5, 2.2, 16, 28));
reactor.rotation.x = Math.PI / 2;
reactor.position.set(0, -10.5, torsoZ + 3);
robot.add(reactor);

const backpack = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.torso_width * 0.65, 11, PARAMS.torso_height * 0.72));
backpack.position.set(0, 12, torsoZ + 1);
robot.add(backpack);
STEP("装配躯干与反应堆", robot);

// 11-12: Shoulder Pauldrons (Sphere) + 13-14: Arms (Cylinder) + 15-16: Forearm Gauntlets (Box, mirrored scale)
for (const side of [-1, 1]) {
  const sx = side * (PARAMS.torso_width * 0.5 + 6.5) * PARAMS.arm_spread;
  const sz = torsoZ + PARAMS.torso_height * 0.32;

  const shoulder = new THREE.Mesh(new THREE.SphereGeometry(8.5, 20, 16));
  shoulder.position.set(sx, 0, sz);
  robot.add(shoulder);

  const arm = new THREE.Mesh(new THREE.CylinderGeometry(4.2, 3.8, 28, 20));
  arm.rotation.x = Math.PI / 2;
  arm.position.set(sx + side * 2, 0, sz - 14);
  robot.add(arm);

  const gauntlet = new THREE.Mesh(new THREE.BoxGeometry(8, 9, 14));
  gauntlet.scale.set(side, 1, 1); // exercises negative determinant winding handling
  gauntlet.position.set(sx + side * 2, -1, sz - 26);
  robot.add(gauntlet);
}
STEP("安装机械臂与护甲", robot);

// 17: Neck (Cylinder) + 18: Head (Icosahedron) + 19: Crest Antenna (Cone)
const neckZ = PARAMS.leg_height + 6 + PARAMS.torso_height + 2;
const neck = new THREE.Mesh(new THREE.CylinderGeometry(5, 6, 8, 20));
neck.rotation.x = Math.PI / 2;
neck.position.set(0, 0, neckZ);
robot.add(neck);

const head = new THREE.Mesh(new THREE.IcosahedronGeometry(PARAMS.head_radius, 1));
head.position.set(0, 0, neckZ + PARAMS.head_radius * 0.85);
robot.add(head);

const antenna = new THREE.Mesh(new THREE.ConeGeometry(2.8, 12, 16));
antenna.rotation.x = Math.PI / 2;
antenna.position.set(0, 0, neckZ + PARAMS.head_radius * 1.7 + 4);
robot.add(antenna);
STEP("加装机甲头部与天线", robot);

const RESULT = robot;
"""


def run_runner(
    script_text: str,
    out_dir: str,
    extra_args: list[str] | None = None,
    timeout: float = 60.0,
) -> dict:
    script_path = os.path.join(out_dir, "script.mjs")
    os.makedirs(out_dir, exist_ok=True)
    with open(script_path, "w", encoding="utf-8") as f:
        f.write(script_text)
    result_path = os.path.join(out_dir, "cad_result.json")
    cmd = [
        NODE_BIN,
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
        # The runner returns its result in the UTF-8 JSON file below. Keep its
        # console bytes independent of the Windows process locale (e.g. GBK).
        subprocess.run(cmd, capture_output=True, check=False, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        raise AssertionError(
            f"threejs sandbox runner timed out after {timeout}s"
        ) from exc
    with open(result_path, "r", encoding="utf-8") as f:
        return json.load(f)


class ThreejsSandboxTests(unittest.TestCase):
    def test_security_blocks_forbidden_apis_and_traversal(self) -> None:
        bad_scripts = [
            "const x = process.exit(1);\n",
            "const fsMod = require('fs');\n",
            "import fs from 'fs';\n",
            "const cp = require('child_process');\n",
            "const r = fetch('https://example.com');\n",
            "const e = eval('1+1');\n",
            "const fn = new Function('return 1');\n",
            "const g = globalThis;\n",
            "const p = ({}).constructor.constructor('return process')();\n",
            "const q = ({})['constructor']['constructor']('return 1')();\n",
            "const t = `${process.env.HOME}`;\n",
        ]
        for idx, code in enumerate(bad_scripts):
            with tempfile.TemporaryDirectory() as tmp:
                res = run_runner(code, os.path.join(tmp, f"sec_{idx}"))
                self.assertFalse(res["ok"], f"Script {idx} should be blocked: {code}")
                self.assertEqual(res["errorType"], "security_violation", res)
                self.assertGreaterEqual(len(res.get("securityViolations", [])), 1)

    def test_syntax_and_runtime_error_diagnostics(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            syn = run_runner(
                "const PARAMS = { w: 10 };\nfunction broken( {\n  return 1;\n}\n",
                os.path.join(tmp, "syn"),
            )
            self.assertFalse(syn["ok"])
            self.assertEqual(syn["errorType"], "syntax_error")
            self.assertGreaterEqual(syn["errorLine"], 1)
            self.assertIn("SyntaxError", syn["stderr"])

        if HAS_THREEJS_SANDBOX:
            with tempfile.TemporaryDirectory() as tmp:
                rt = run_runner(
                    "const x = null;\nconst y = x.boom;\n",
                    os.path.join(tmp, "rt"),
                )
                self.assertFalse(rt["ok"])
                self.assertEqual(rt["errorType"], "runtime_error")
                self.assertEqual(rt["errorLine"], 2)
                self.assertTrue(len(rt["stderr"]) > 0)

            with tempfile.TemporaryDirectory() as tmp:
                to = run_runner(
                    "while (true) {}\n",
                    os.path.join(tmp, "timeout"),
                    ["--timeout-ms", "200"],
                    timeout=10.0,
                )
                self.assertFalse(to["ok"])
                self.assertEqual(to["errorType"], "timeout")

    def test_check_only_extracts_params_and_schema(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(MECHA_SCRIPT, tmp, ["--check-only", "--name", "Mecha_Unit"])
            self.assertTrue(res["ok"], res)
            self.assertEqual(res["engine"], "threejs")
            self.assertEqual(res["params"]["torso_width"], 34.0)
            schema_map = {p["name"]: p for p in res["paramSchema"]}
            self.assertEqual(schema_map["torso_width"]["min"], 24)
            self.assertEqual(schema_map["torso_width"]["max"], 60)
            self.assertEqual(schema_map["torso_width"]["step"], 1)
            self.assertEqual(schema_map["torso_width"]["unit"], "mm")
            self.assertEqual(schema_map["torso_width"]["label"], "Torso Width")
            self.assertFalse(schema_map["torso_width"]["inferredBounds"])

    @unittest.skipUnless(HAS_THREEJS_SANDBOX, "three / manifold-3d not installed in ~/.cache/owzx-threejs-sandbox")
    def test_mecha_watertight_manifold_solidification_steps_and_params_override(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            res1 = run_runner(MECHA_SCRIPT, os.path.join(tmp, "m1"), ["--name", "StylizedMecha"])
            self.assertTrue(res1["ok"], res1)
            self.assertEqual(res1["engine"], "threejs")
            self.assertEqual(res1["stepPath"], "")
            self.assertTrue(os.path.isfile(res1["stlPath"]))

            geo1 = res1["geometry"]
            self.assertTrue(geo1["watertight"], geo1)
            self.assertTrue(geo1["meshWatertight"], geo1)
            self.assertEqual(geo1["openEdges"], 0, geo1)
            self.assertEqual(geo1["nonManifoldEdges"], 0, geo1)
            self.assertEqual(geo1["solidCount"], 1, geo1)
            self.assertGreater(geo1["triangleCount"], 500)
            self.assertGreater(geo1["volumeMm3"], 5000.0)
            # Grounded on Z=0 and centered on XY origin.
            self.assertAlmostEqual(geo1["bboxMinMm"][2], 0.0, places=3)
            self.assertAlmostEqual(geo1["bboxMinMm"][0] + geo1["bboxMaxMm"][0], 0.0, places=3)
            self.assertAlmostEqual(geo1["bboxMinMm"][1] + geo1["bboxMaxMm"][1], 0.0, places=3)

            steps = res1.get("buildSteps", [])
            self.assertEqual(
                [s["title"] for s in steps],
                ["搭建双足与腿甲", "装配躯干与反应堆", "安装机械臂与护甲", "加装机甲头部与天线"],
            )
            self.assertEqual(steps[-1]["stlPath"], res1["stlPath"])
            for idx, st in enumerate(steps):
                self.assertEqual(st["index"], idx)
                self.assertTrue(os.path.isfile(st["stlPath"]))
                self.assertGreater(st["triangleCount"], 0)
                self.assertGreater(st["volumeCm3"], 0.0)
            self.assertLess(steps[0]["volumeCm3"], steps[1]["volumeCm3"])

            # Live parameter deformation via --params-json must shift bbox and volume accurately.
            res2 = run_runner(
                MECHA_SCRIPT,
                os.path.join(tmp, "m2"),
                [
                    "--name",
                    "StylizedMecha",
                    "--params-json",
                    json.dumps({"torso_width": 52.0, "leg_height": 48.0}),
                ],
            )
            self.assertTrue(res2["ok"], res2)
            geo2 = res2["geometry"]
            self.assertTrue(geo2["watertight"])
            self.assertEqual(geo2["openEdges"], 0)
            self.assertEqual(geo2["nonManifoldEdges"], 0)
            self.assertGreater(geo2["sizeMm"]["x"], geo1["sizeMm"]["x"] + 15.0)
            self.assertGreater(geo2["sizeMm"]["z"], geo1["sizeMm"]["z"] + 12.0)
            self.assertGreater(geo2["volumeCm3"], geo1["volumeCm3"])

    @unittest.skipUnless(HAS_THREEJS_SANDBOX, "three / manifold-3d not installed in ~/.cache/owzx-threejs-sandbox")
    def test_yup_rotation_and_open_cylinder_autocap(self) -> None:
        yup_and_open_script = """
const Y_UP = true;
const PARAMS = { radius: 12, height: 40 };
const g = new THREE.Group();
// openEnded=true cylinder would normally have open top/bottom rims; runner auto-caps to watertight!
const body = new THREE.Mesh(new THREE.CylinderGeometry(PARAMS.radius, PARAMS.radius, PARAMS.height, 24, 1, true));
g.add(body);
const RESULT = g;
"""
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(yup_and_open_script, tmp, ["--name", "OpenCylYUp"])
            self.assertTrue(res["ok"], res)
            geo = res["geometry"]
            self.assertTrue(geo["watertight"], geo)
            self.assertEqual(geo["openEdges"], 0, geo)
            self.assertEqual(geo["nonManifoldEdges"], 0, geo)
            # Y-up cylinder of height 40 rotated to Z-up -> sizeMm.z == 40
            self.assertAlmostEqual(geo["sizeMm"]["z"], 40.0, places=1)
            self.assertAlmostEqual(geo["sizeMm"]["x"], 24.0, places=0)
            self.assertAlmostEqual(geo["bboxMinMm"][2], 0.0, places=3)

    @unittest.skipUnless(HAS_THREEJS_SANDBOX, "three / manifold-3d not installed in ~/.cache/owzx-threejs-sandbox")
    def test_yup_defaults_to_true_when_undeclared(self) -> None:
        # Regression: an LLM script with NO Y_UP declaration is standard Y-up
        # Three.js. The runner must default to Y-up and export the part
        # upright: a cylinder authored tall along Y (height 40, diameter 10)
        # exports with sizeMm.z ~= 40 and its base grounded on Z=0.
        undeclared_yup_script = """
const PARAMS = { radius: 5, height: 40 }; // min=2, max=10, step=0.5, unit=mm, label=Radius
const g = new THREE.Group();
const body = new THREE.Mesh(new THREE.CylinderGeometry(PARAMS.radius, PARAMS.radius, PARAMS.height, 24));
body.position.set(0, PARAMS.height / 2, 0); // Y-up: Y is the height axis
g.add(body);
const RESULT = g;
"""
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(undeclared_yup_script, tmp, ["--name", "DefaultYUpCylinder"])
            self.assertTrue(res["ok"], res)
            geo = res["geometry"]
            self.assertTrue(geo["watertight"], geo)
            self.assertEqual(geo["openEdges"], 0, geo)
            self.assertEqual(geo["nonManifoldEdges"], 0, geo)
            self.assertAlmostEqual(geo["sizeMm"]["z"], 40.0, places=1, msg=res)
            self.assertAlmostEqual(geo["sizeMm"]["x"], 10.0, places=0, msg=res)
            self.assertAlmostEqual(geo["sizeMm"]["y"], 10.0, places=0, msg=res)
            self.assertAlmostEqual(geo["bboxMinMm"][2], 0.0, places=3, msg=res)

    @unittest.skipUnless(HAS_THREEJS_SANDBOX, "three / manifold-3d not installed in ~/.cache/owzx-threejs-sandbox")
    def test_yup_false_preserves_zup_coordinates(self) -> None:
        # An explicit `const Y_UP = false;` must keep Z-up coordinates
        # unchanged: the same Y-tall cylinder now exports tall along Y
        # (sizeMm.y ~= 40, sizeMm.z ~= 10 after grounding).
        zup_script = """
const Y_UP = false;
const PARAMS = { radius: 5, height: 40 }; // min=2, max=10, step=0.5, unit=mm, label=Radius
const g = new THREE.Group();
const body = new THREE.Mesh(new THREE.CylinderGeometry(PARAMS.radius, PARAMS.radius, PARAMS.height, 24));
body.position.set(0, PARAMS.height / 2, 0);
g.add(body);
const RESULT = g;
"""
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(zup_script, tmp, ["--name", "ExplicitZUpCylinder"])
            self.assertTrue(res["ok"], res)
            geo = res["geometry"]
            self.assertTrue(geo["watertight"], geo)
            self.assertEqual(geo["openEdges"], 0, geo)
            self.assertAlmostEqual(geo["sizeMm"]["y"], 40.0, places=1, msg=res)
            self.assertAlmostEqual(geo["sizeMm"]["x"], 10.0, places=0, msg=res)
            self.assertAlmostEqual(geo["sizeMm"]["z"], 10.0, places=0, msg=res)
            self.assertAlmostEqual(geo["bboxMinMm"][2], 0.0, places=3, msg=res)

    @unittest.skipUnless(HAS_THREEJS_SANDBOX, "three / manifold-3d not installed in ~/.cache/owzx-threejs-sandbox")
    def test_manifold_union_compat_helper_with_lowercase_result(self) -> None:
        # LLMs hallucinate a `manifoldUnion(parts)` CSG helper and sometimes
        # assign the result to lowercase `result`. The sandbox injects a
        # compatibility shim that flattens arrays / Object3D arguments into a
        # fresh THREE.Group (real Manifold3D union runs downstream), so the
        # script must still produce one watertight, grounded solid.
        compat_script = """
const PARAMS = { w: 10, h: 20 }; // min=5, max=40, step=1, unit=mm, label=宽度
const base = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.w, PARAMS.w, PARAMS.w));
const riser = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.w, PARAMS.h, PARAMS.w));
riser.position.set(0, PARAMS.h / 2, 0); // overlaps base: base spans y=-5..5, riser y=0..20
const parts = [base, riser];
const result = manifoldUnion(parts);
"""
        with tempfile.TemporaryDirectory() as tmp:
            res = run_runner(compat_script, tmp, ["--name", "ManifoldUnionCompat"])
            self.assertTrue(res["ok"], res)
            geo = res["geometry"]
            self.assertTrue(geo["watertight"], geo)
            self.assertEqual(geo["openEdges"], 0, geo)
            self.assertEqual(geo["nonManifoldEdges"], 0, geo)
            self.assertEqual(geo["solidCount"], 1, geo)
            # Default Y-up: base z=-5..5, riser z=0..20 -> union height 25.
            self.assertAlmostEqual(geo["sizeMm"]["z"], 25.0, places=1, msg=res)
            self.assertAlmostEqual(geo["bboxMinMm"][2], 0.0, places=3, msg=res)


if __name__ == "__main__":
    unittest.main()
