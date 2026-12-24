#!/usr/bin/env node
/**
 * Standalone verification suite for the Three.js + Manifold3D CAD kernel
 * (CAD curve/surface/CSG namespace + disjoint multi-color STL part export).
 */

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const RUNNER = path.join(__dirname, "run_threejs_sandbox.mjs");

function inspectBinaryStl(stlPath) {
  const data = fs.readFileSync(stlPath);
  assert.ok(data.length >= 84, `STL too small: ${stlPath}`);
  const triCount = data.readUInt32LE(80);
  assert.ok(triCount > 0, `STL has 0 triangles: ${stlPath}`);
  assert.ok(data.length >= 84 + triCount * 50, `STL truncated: ${stlPath}`);

  const halfEdges = new Map();
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  let signedVol6 = 0;
  let offset = 84;
  for (let t = 0; t < triCount; t++) {
    const v0 = data.subarray(offset + 12, offset + 24).toString("latin1");
    const v1 = data.subarray(offset + 24, offset + 36).toString("latin1");
    const v2 = data.subarray(offset + 36, offset + 48).toString("latin1");
    const ax = data.readFloatLE(offset + 12), ay = data.readFloatLE(offset + 16), az = data.readFloatLE(offset + 20);
    const bx = data.readFloatLE(offset + 24), by = data.readFloatLE(offset + 28), bz = data.readFloatLE(offset + 32);
    const cx = data.readFloatLE(offset + 36), cy = data.readFloatLE(offset + 40), cz = data.readFloatLE(offset + 44);
    offset += 50;

    for (const [x, y, z] of [[ax, ay, az], [bx, by, bz], [cx, cy, cz]]) {
      if (x < minX) minX = x;
      if (y < minY) minY = y;
      if (z < minZ) minZ = z;
      if (x > maxX) maxX = x;
      if (y > maxY) maxY = y;
      if (z > maxZ) maxZ = z;
    }
    signedVol6 += ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) + az * (bx * cy - by * cx);

    for (const [a, b] of [[v0, v1], [v1, v2], [v2, v0]]) {
      if (a === b) continue;
      const key = a + "|" + b;
      halfEdges.set(key, (halfEdges.get(key) || 0) + 1);
    }
  }

  let openEdges = 0;
  let nonManifoldEdges = 0;
  for (const [key, count] of halfEdges.entries()) {
    const a = key.slice(0, 12);
    const b = key.slice(13);
    const revCount = halfEdges.get(b + "|" + a) || 0;
    if (count !== 1 || revCount !== 1) {
      if (revCount === 0) openEdges += count;
      else nonManifoldEdges += 1;
    }
  }

  return {
    triCount,
    openEdges,
    nonManifoldEdges,
    bboxMin: [minX, minY, minZ],
    bboxMax: [maxX, maxY, maxZ],
    volumeMm3: Math.abs(signedVol6) / 6.0,
  };
}

function runSandbox(testName, scriptSource, extraArgs = []) {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), `owzx_cad_test_${testName}_`));
  const scriptPath = path.join(tmpDir, "script.mjs");
  const outDir = path.join(tmpDir, "out");
  fs.writeFileSync(scriptPath, scriptSource, "utf8");

  const t0 = Date.now();
  const stdout = execFileSync(
    process.execPath,
    [RUNNER, "--script", scriptPath, "--out-dir", outDir, "--name", testName, ...extraArgs],
    { encoding: "utf8", maxBuffer: 16 * 1024 * 1024 }
  );
  const elapsedMs = Date.now() - t0;
  const result = JSON.parse(fs.readFileSync(path.join(outDir, "cad_result.json"), "utf8"));
  return { result, tmpDir, outDir, elapsedMs, stdout };
}

function cleanup(dir) {
  try { fs.rmSync(dir, { recursive: true, force: true }); } catch {}
}

let passed = 0;
function test(name, fn) {
  process.stdout.write(`Running: ${name} ... `);
  const t0 = Date.now();
  fn();
  const dt = Date.now() - t0;
  console.log(`PASS (${dt} ms)`);
  passed++;
}

// Test 1: CAD.spline, CAD.catmullRom, CAD.loft, CAD.sweep, CAD.smooth
test("1. CAD.spline + catmullRom + loft + sweep + smooth", () => {
  const script = `
    const PARAMS = { length: 80 }; // min=40, max=160, step=1, unit=mm, label=Length
    const group = new THREE.Group();

    // Monotone cubic Hermite 2D spline for width profile along Z
    const widthFn = CAD.spline([[0, 8], [20, 18], [50, 22], [80, 10]]);
    // 3D spline returning [y, z]
    const profile3d = CAD.spline([[0, 4, 2], [40, 14, 5], [80, 6, 3]]);
    const sampleMid = profile3d(40);
    if (Math.abs(sampleMid[0] - 14) > 1e-6 || Math.abs(sampleMid[1] - 5) > 1e-6) {
      throw new Error("3D spline interpolation mismatch: " + JSON.stringify(sampleMid));
    }

    // Lofted aerodynamic body with smoothAngle
    const sections = [];
    const ringN = 20;
    for (let s = 0; s <= 8; s++) {
      const z = (s / 8) * PARAMS.length;
      const rx = widthFn(z);
      const [ry] = profile3d(z);
      const ring = [];
      for (let i = 0; i < ringN; i++) {
        const a = (i / ringN) * Math.PI * 2;
        ring.push([Math.cos(a) * rx, Math.sin(a) * ry + 16, z]);
      }
      sections.push(ring);
    }
    const body = CAD.loft(sections, { smoothAngle: 35, tolerance: 0.25, name: "LoftedBody" });
    group.add(body);

    // Swept handle along Catmull-Rom spine
    const spine = CAD.catmullRom([[0, 26, 15], [0, 38, 35], [0, 38, 55], [0, 26, 65]], 24, false);
    const tube = CAD.sweep(spine, (t) => {
      const r = 3.5 + 1.0 * Math.sin(t * Math.PI);
      const pts = [];
      for (let i = 0; i < 12; i++) {
        const a = (i / 12) * Math.PI * 2;
        pts.push([Math.cos(a) * r, Math.sin(a) * r]);
      }
      return pts;
    }, { name: "SweptArch" });
    const smoothTube = CAD.smooth(tube, { angle: 40, tolerance: 0.2 });
    group.add(smoothTube);

    STEP("主体放样", group);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("curves_loft_sweep_smooth", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.equal(result.geometry.openEdges, 0);
    assert.equal(result.geometry.nonManifoldEdges, 0);
    assert.ok(result.geometry.triangleCount > 500, "Expected smooth refined mesh");
    assert.ok(result.geometry.volumeCm3 > 10, "Expected realistic solid volume");
    const stlCheck = inspectBinaryStl(result.stlPath);
    assert.equal(stlCheck.openEdges, 0);
    assert.equal(stlCheck.nonManifoldEdges, 0);
  } finally {
    cleanup(tmpDir);
  }
});

// Test 2: CAD.subtract carves a real cavity (volume strictly reduced, watertight)
test("2. CAD.subtract real CSG cavity", () => {
  const script = `
    const PARAMS = { size: 40, holeRadius: 10 }; // min=10, max=80, step=1, unit=mm
    const box = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(PARAMS.size, PARAMS.size, PARAMS.size)), "Block", 0x336699);
    box.position.set(0, PARAMS.size / 2, 0);

    const bore = new THREE.Mesh(new THREE.CylinderGeometry(PARAMS.holeRadius, PARAMS.holeRadius, PARAMS.size + 10, 32));
    bore.position.set(0, PARAMS.size / 2, 0);

    const sideSlot = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.size + 10, 10, 10));
    sideSlot.position.set(0, PARAMS.size / 2, 0);

    const carved = CAD.subtract(box, bore, sideSlot);
    const group = new THREE.Group();
    group.add(carved);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("csg_subtract", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.equal(result.geometry.openEdges, 0);
    assert.equal(result.geometry.nonManifoldEdges, 0);
    // Original box volume = 40^3 = 64000 mm^3 = 64 cm^3.
    // Vertical bore alone removes pi * 10^2 * 40 ≈ 12.566 cm^3 -> result must be < 51 cm^3 and > 35 cm^3.
    assert.ok(result.geometry.volumeCm3 < 51.0, `Expected cavity volume reduction, got ${result.geometry.volumeCm3} cm3`);
    assert.ok(result.geometry.volumeCm3 > 35.0, `Volume unexpectedly too small: ${result.geometry.volumeCm3} cm3`);
  } finally {
    cleanup(tmpDir);
  }
});

// Test 3: CAD.intersect, CAD.union, CAD.hull, CAD.mirrorX, CAD.warp
test("3. CAD.intersect + union + hull + mirrorX + warp", () => {
  const script = `
    const PARAMS = { r: 16 };
    const group = new THREE.Group();

    // Intersect sphere and box (rounded cube)
    const sph = new THREE.Mesh(new THREE.SphereGeometry(PARAMS.r, 24, 16));
    const bx = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.r * 1.5, PARAMS.r * 1.5, PARAMS.r * 1.5));
    const core = CAD.intersect(sph, bx);
    core.position.set(0, 15, 0);

    // Hull of two offset spheres
    const s1 = new THREE.Mesh(new THREE.SphereGeometry(6, 16, 12));
    s1.position.set(14, 12, 0);
    const s2 = new THREE.Mesh(new THREE.SphereGeometry(5, 16, 12));
    s2.position.set(22, 18, 6);
    const leftPod = CAD.hull(s1, s2);
    const rightPod = CAD.mirrorX(leftPod);

    // Union core + pods
    const assembled = CAD.union(core, leftPod, rightPod);

    // Warp with subtle arch bulge
    const warped = CAD.warp(assembled, (v) => {
      v[1] += 2.0 * Math.cos(v[0] * 0.05);
    });
    group.add(warped);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("csg_ops_mirror_warp", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.equal(result.geometry.openEdges, 0);
    assert.equal(result.geometry.nonManifoldEdges, 0);
    // Symmetry check from mirrorX: X size should be symmetric around 0 after alignment
    assert.ok(Math.abs(result.geometry.bboxMinMm[0] + result.geometry.bboxMaxMm[0]) < 0.05, "Expected symmetric X bounds");
    assert.ok(result.geometry.sizeMm.x > 48, `Expected mirrored span > 48mm, got ${result.geometry.sizeMm.x}`);
  } finally {
    cleanup(tmpDir);
  }
});

// Test 4: Multi-color script produces disjoint colorParts with zero overlap, matching bbox & volume
test("4. Multi-color disjoint part export + clustering", () => {
  const script = `
    const PARAMS = { len: 100 };
    const group = new THREE.Group();

    // Main dark body + near-identical dark shade (should merge because dist < 22)
    const body1 = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(40, 20, PARAMS.len)), "BodyMain", 0x1E222A);
    body1.position.set(0, 15, 0);
    group.add(body1);

    const body2 = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(36, 12, 48)), "BodyCabin", 0x151920);
    body2.position.set(0, 28, -5);
    group.add(body2);

    // Vivid yellow splitter & wing trim (overlapping body!)
    const splitter = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(44, 4, 16)), "YellowTrim", 0xF0C91C);
    splitter.position.set(0, 7, 46);
    group.add(splitter);

    // Vivid red taillight bar (overlapping rear body!)
    const taillight = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(38, 4, 6)), "Taillight", 0xE02439);
    taillight.position.set(0, 18, -49);
    group.add(taillight);

    // White headlights (overlapping front body!)
    const headlight = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(10, 4, 8)), "Headlight", 0xE5F7FF);
    headlight.position.set(14, 18, 48);
    group.add(headlight);
    group.add(CAD.mirrorX(headlight));

    // Metallic silver wheels (overlapping body sides!)
    const wheel = CAD.part(new THREE.Mesh(new THREE.CylinderGeometry(11, 11, 8, 24)), "Wheel", 0x8B959F);
    wheel.rotation.z = Math.PI / 2;
    wheel.position.set(20, 11, 28);
    group.add(wheel);
    group.add(CAD.mirrorX(wheel));

    STEP("整车", group);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("multicolor_car", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.ok(Array.isArray(result.colorParts), "colorParts should be an array");
    // Expect 5 clusters: YellowTrim, Taillight, Headlight, Wheel, DarkBody (merged 0x1E222A + 0x151920)
    assert.equal(result.colorParts.length, 5, `Expected 5 clustered colorParts, got ${result.colorParts.length}: ${JSON.stringify(result.colorParts.map(p => [p.name, p.color]))}`);

    const colors = new Set(result.colorParts.map((p) => p.color));
    assert.ok(colors.has("#F0C91C"), "Missing yellow accent #F0C91C");
    assert.ok(colors.has("#E02439"), "Missing red accent #E02439");
    assert.ok(colors.has("#E5F7FF"), "Missing white accent #E5F7FF");
    assert.ok(colors.has("#8B959F"), "Missing silver wheels #8B959F");

    let sumPartVolMm3 = 0;
    let uMin = [Infinity, Infinity, Infinity];
    let uMax = [-Infinity, -Infinity, -Infinity];

    for (let i = 0; i < result.colorParts.length; i++) {
      const part = result.colorParts[i];
      assert.equal(part.index, i);
      assert.ok(fs.existsSync(part.stlPath), `Missing part STL: ${part.stlPath}`);
      const st = inspectBinaryStl(part.stlPath);
      assert.equal(st.openEdges, 0, `Part ${part.name} has ${st.openEdges} open edges`);
      assert.equal(st.nonManifoldEdges, 0, `Part ${part.name} has ${st.nonManifoldEdges} non-manifold edges`);
      sumPartVolMm3 += st.volumeMm3;
      for (let k = 0; k < 3; k++) {
        uMin[k] = Math.min(uMin[k], st.bboxMin[k]);
        uMax[k] = Math.max(uMax[k], st.bboxMax[k]);
      }
    }

    // Zero overlap proof: sum(part volumes) === combined volume (within 0.2%)
    const combinedVolMm3 = result.geometry.volumeMm3;
    const relErr = Math.abs(sumPartVolMm3 - combinedVolMm3) / combinedVolMm3;
    assert.ok(
      relErr < 0.002,
      `Volume mismatch (overlap or gap!): sum(parts)=${sumPartVolMm3.toFixed(2)} vs combined=${combinedVolMm3.toFixed(2)} (relErr=${relErr})`
    );

    // Exact shared coordinate frame proof: union of part bboxes === combined bbox
    for (let k = 0; k < 3; k++) {
      assert.ok(Math.abs(uMin[k] - result.geometry.bboxMinMm[k]) < 1e-3, `bboxMin[${k}] mismatch`);
      assert.ok(Math.abs(uMax[k] - result.geometry.bboxMaxMm[k]) < 1e-3, `bboxMax[${k}] mismatch`);
    }
  } finally {
    cleanup(tmpDir);
  }
});

// Test 5: Single-color legacy script produces colorParts: [] and identical part.stl behavior
test("5. Single-color legacy script -> colorParts: []", () => {
  const script = `
    const PARAMS = { width: 30, height: 20, depth: 15 };
    const group = new THREE.Group();
    const m = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.width, PARAMS.height, PARAMS.depth));
    m.position.set(0, PARAMS.height / 2, 0);
    group.add(m);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("single_color_legacy", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.deepEqual(result.colorParts, []);
    assert.ok(Math.abs(result.geometry.volumeCm3 - 9.0) < 0.05);
    assert.ok(Math.abs(result.geometry.bboxMinMm[2]) < 1e-4, "Should be grounded on Z=0");
  } finally {
    cleanup(tmpDir);
  }
});

// Test 6: VM security — CAD namespace must not leak host prototypes or wasm
test("6. VM security (CAD is frozen, null-prototype, no host leak)", () => {
  const script = `
    const group = new THREE.Group();
    if (!Object.isFrozen(CAD)) throw new Error("CAD must be frozen");
    if (Object.getPrototypeOf(CAD) !== null) throw new Error("CAD must have null prototype");
    if ("wasm" in CAD || "fs" in CAD || "process" in CAD) throw new Error("CAD leaked host internals");
    const m = new THREE.Mesh(new THREE.BoxGeometry(10, 10, 10));
    m.position.set(0, 5, 0);
    group.add(m);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("security_check", script);
  try {
    assert.equal(result.ok, true, result.error);
  } finally {
    cleanup(tmpDir);
  }
});

// Test 7: Closed sweep + MAX_COLOR_PARTS=8 cap + STEP post-transform delta
test("7. Closed sweep + MAX_COLOR_PARTS=8 cap + STEP post-transform delta", () => {
  const script = `
    const PARAMS = { radius: 20 };
    const group = new THREE.Group();

    // Closed ring spine via catmullRom + sweep(closed: true)
    const ringPts = CAD.catmullRom(
      [[20, 10, 0], [0, 10, 20], [-20, 10, 0], [0, 10, -20]],
      24,
      true
    );
    const torus = CAD.sweep(
      ringPts,
      () => {
        const pts = [];
        for (let i = 0; i < 10; i++) {
          const a = (i / 10) * Math.PI * 2;
          pts.push([Math.cos(a) * 3, Math.sin(a) * 3]);
        }
        return pts;
      },
      { closed: true, color: 0x1E222A, name: "Ring" }
    );
    group.add(torus);

    STEP("环形基座", group);

    // Add 10 distinct colors to verify MAX_COLOR_PARTS = 8 cap
    const palette = [
      0xE02439, 0xF0C91C, 0x22AA44, 0x2266EE, 0xAA22CC,
      0xFF7700, 0x00CCCC, 0xEE55AA, 0x8B959F, 0xE5F7FF
    ];
    for (let i = 0; i < palette.length; i++) {
      const a = (i / palette.length) * Math.PI * 2;
      const gem = CAD.part(new THREE.Mesh(new THREE.BoxGeometry(4, 4, 4)), "Gem_" + i, palette[i]);
      gem.position.set(Math.cos(a) * 20, 13, Math.sin(a) * 20);
      group.add(gem);
    }

    // Post-STEP root transform to verify STEP delta stays consistent
    group.scale.set(1.5, 1.5, 1.5);
    const RESULT = group;
  `;
  const { result, tmpDir } = runSandbox("closed_sweep_cap_step", script);
  try {
    assert.equal(result.ok, true, result.error);
    assert.equal(result.geometry.watertight, true);
    assert.ok(result.colorParts.length <= 8 && result.colorParts.length >= 2, `Expected 2..8 colorParts, got ${result.colorParts.length}`);
    for (const part of result.colorParts) {
      const st = inspectBinaryStl(part.stlPath);
      assert.equal(st.openEdges, 0);
      assert.equal(st.nonManifoldEdges, 0);
    }
    assert.ok(result.buildSteps.length >= 2, "Expected STEP timeline snapshots");
    const step0 = inspectBinaryStl(result.buildSteps[0].stlPath);
    assert.equal(step0.openEdges, 0);
    // Scaled by 1.5x -> outer diameter should be ~69mm (not unscaled 46mm)
    const step0SpanX = step0.bboxMax[0] - step0.bboxMin[0];
    assert.ok(step0SpanX > 60, `Expected post-STEP 1.5x scale applied, got X span ${step0SpanX}`);
  } finally {
    cleanup(tmpDir);
  }
});

console.log(`\nAll ${passed} tests passed!`);
