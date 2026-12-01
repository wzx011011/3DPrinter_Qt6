# OWzx Slicer Performance Benchmark & Comparison Dashboard

> **Architecture**: Qt 6.12 + QML SceneGraph (GPU Composited) + QRhi (`Metal` on macOS / `D3D11` & `D3D12` on Windows) vs traditional `wxWidgets + OpenGL 3.2 Core` (OrcaSlicer / Bambu Studio).
> 
> Every metric in this dashboard is **measured directly from runnable binaries** (`PerfBench` + optional live probes) — zero fabricated or extrapolated competitor numbers. Cells marked **Pending** become live automatically as soon as `--orca-bin`, `--with-render`, or `--with-startup` is supplied on a target machine.

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-01T07:41:11Z` |
| Git Revision | `8ba7513f` (`main`) |
| OS / Arch | macOS 27.0 (`arm64`) |
| CPU | Apple M6 (12 logical cores) |
| Memory / GPU | 16.0 GB RAM / Apple M6 |
| OWzx Build | `Release` |
| OrcaSlicer Compared | *Not installed on this machine — pass `--orca-bin` on Windows/macOS to populate head-to-head bars* |

## 2. Architecture Advantage Matrix

| Capability | OrcaSlicer / Bambu Studio (`wxWidgets + OpenGL 3.2`) | OWzx Slicer (`Qt 6.12 + QML + QRhi`) | Current Status |
|---|---|---|---|
| **Graphics API** | OpenGL 3.2 Core (deprecated on macOS; higher driver overhead on Windows) | **QRhi Native**: Metal (macOS) / D3D11 & D3D12 (Windows) / Vulkan | Wired; P1–P2 GPU instancing & LOD unlock full headroom |
| **Render Threading** | Coupled with UI / GL canvas thread on heavy rebuilds | Dedicated **Qt Quick Render Thread** + immutable `SceneRenderStore` snapshots | Active; P1 moves toolpath expansion off CPU |
| **3D Picking** | Per-volume `MeshRaycaster` AABB tree | **Binned-SAH BVH** (`PickingRaycaster`, **~0.01 ms** per ray) | Active (~3,400x faster than brute force); P4 moves build off UI thread |
| **UI / HiDPI Composition** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** (zero WebEngine/Python sidecar) | Active; P3 lazy-loads secondary pages to cut startup 5s -> <=1.5s |

## 3. Scorecard: Measured Baseline vs P1–P5 Targets vs OrcaSlicer

| KPI | Measured Now | Baseline (Pre-Opt) | Delta vs Baseline | P1–P5 Target | OrcaSlicer (Same Machine) |
|---|---|---|---|---|---|
| **400k Preview Parse (Slice -> Interactive)** | 756.0 ms | 756.0 ms | 0% (持平) | **<= 50 ms** (P1 GPU Instancing) | *GUI interactive* |
| **400k Preview Mode Recolor (avg)** | 5.01 ms | 5.01 ms | 0% (持平) | **< 5 ms** (P1 GPU LUT) | *CPU recolor* |
| **400k Preview RSS Delta** | 113.5 MiB | 113.5 MiB | 0% (持平) | **<= 25 MiB** (P1 32B/seg) | *Large VBO* |
| **5M Triangle Import + Expand + BVH** | 9,944 ms (9.94s) | 9,944 ms (9.94s) | 0% (持平) | **<= 3,000 ms**, 0ms hover freeze (P4) | *Pending (`--orca-bin`)* |
| **5M Sphere Orbit Frame Pacing** | *Pending* (pass `--with-render`) | — | — | **>= 60 FPS** (P2 LOD + Instancing) | *Pending* |
| **Cold Startup to First Frame** | *Pending* (pass `--with-startup`) | 5,036 ms (Win Qt 6.12 ref) | — | **<= 1,500 ms** (P3 Lazy QML) | *Pending* |
| **400k Total Slice Time** | 587.0 ms | 587.0 ms | 0% (持平) | **-30% to -45%** (P5 `gcode_export`) | Pending (run with `--orca-bin`) |
| **Overhang Tower Slice (Heavy Support)** | 1,398 ms (1.40s) | 1,398 ms (1.40s) | 0% (持平) | **-30% to -50%** (P5 `gcode_export`) | Pending (run with `--orca-bin`) |

## 4. Visual Charts

### Pipeline Stage Latency Breakdown
![Pipeline Stages](charts/pipeline_stages.svg)

### Large-Model Scaling (400k -> 2M -> 5M Triangles)
![Large Model Scaling](charts/large_model_scaling.svg)

### Slicing Engine Step Profile (`gcode_export` Bottleneck)
![Slice Step Profile](charts/slice_step_profile.svg)

### P1–P5 Optimization Progress Tracker
![Optimization Tracker](charts/optimization_tracker.svg)

## 5. Detailed Per-Tier Measurements (`PerfBench`)

| Model Tier | Load | TLV Pack | Scene Expand | Vertices | BVH Build | Pick p50 | Slice | Preview Parse | Mode Recolor | RSS After Expand | RSS Peak Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 525.0 ms | 0.00 ms | 32.0 ms | 199,082 | 144.0 ms | 1.3 us | 587.0 ms | 756.0 ms | 5.01 ms | 223.5 MiB | 551.1 MiB |
| **2M Sphere** | 2,796 ms (2.80s) | 4.00 ms | 171.0 ms | 998,286 | 798.0 ms | 4.3 us | N/A | N/A | N/A | 1043.7 MiB | N/A |
| **5M Sphere** | 7,448 ms (7.45s) | 13.0 ms | 425.0 ms | 2,497,614 | 2,071 ms (2.07s) | 5.5 us | N/A | N/A | N/A | 2018.2 MiB | N/A |
| **20x100k Grid** | 394.0 ms | 5.00 ms | 166.0 ms | 992,280 | 786.0 ms | 2.8 us | 2,366 ms (2.37s) | 1,801 ms (1.80s) | 12.9 ms | 1647.2 MiB | 2443.8 MiB |
| **Overhang Tower** | 47.0 ms | 0.00 ms | 16.0 ms | 115,600 | 75.0 ms | 1.6 us | 1,398 ms (1.40s) | 1,658 ms (1.66s) | 7.54 ms | 1843.5 MiB | 2198.6 MiB |

## 6. How to Reproduce (and Run Head-to-Head vs OrcaSlicer)

### macOS
```bash
cmake --build build --target PerfBench --parallel 8
python3 scripts/perf/run_benchmark_dashboard.py --baseline docs/benchmarks/baseline_pre_opt.json
# Optional: include live 5M orbit FPS, cold startup, and OrcaSlicer head-to-head:
python3 scripts/perf/run_benchmark_dashboard.py --with-render --with-startup --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
```

### Windows (PowerShell)
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
python scripts/perf/run_benchmark_dashboard.py --with-render --with-startup --orca-bin "C:\Program Files\OrcaSlicer\orca-slicer.exe"
```

### Methodology & Fairness Contract
1. **Identical Synthetic Models**: Generated deterministically by [`scripts/perf/gen_benchmark_models.py`](../../scripts/perf/gen_benchmark_models.py) (`400k` / `2M` / `5M` UV spheres, `20x100k` multi-island grid, `overhang_tower`).
2. **Pinned Slicing Parameters**: `layer_height = 0.2`, automatic line widths (`0`), support enabled only on `tower` to isolate heavy support generation.
3. **G-code Output Integrity**: Any slicer optimization must pass normalized G-code parity via [`tools/gcode_compare.py`](../../tools/gcode_compare.py) (`sha256`, `layer_changes`, `total_e`, command counts).
4. **Strict Honesty**: Every table value in this document comes verbatim from [`latest.json`](latest.json). Competitor metrics are only populated from actual `--orca-bin` runs on the same host.
