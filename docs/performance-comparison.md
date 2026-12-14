# OWzxSlicer — Public Performance Comparison

OWzxSlicer's headline advantage is a **native Qt 6 / QRhi renderer plus a C++
slicing engine** — no Electron/JS wrapper, no interpreted UI layer. This
document presents real, reproducible numbers measured on Apple Silicon and
gives the exact commands anyone can run to verify them on their own machine.

All numbers below are **min-of-N** wall-clock samples from the project's native
`PerfBench` harness (see `docs/perf-baseline.md` for the full methodology,
regression rules and historical anchors). The harness reports stage timings as
JSON; `scripts/perf/run_public_benchmark.py` wraps it, runs N iterations, takes
the minimum of each metric, and emits a Markdown comparison table with
hardware, OS and commit metadata.

## Test environment

- Machine: Apple M6 (12 cores), macOS 27.0 (26A425), Apple Silicon arm64
- Build: Qt 6.12.0, Release, canonical single build directory `build/`
- Model generation: `scripts/perf/gen_benchmark_models.py` (binary STL UV
  spheres and an overhang tower; deterministic geometry)
- Timing: `PerfBench` with `OWZX_PERF_LOG=1`, `PERF_BENCH_TIERS=400k,2m`,
  `PERF_BENCH_REPORT=build/perf_out/stage_report.json`

## Verified macOS Apple Silicon numbers (2026-12-08 / 2026-12-14 anchors)

Source: `docs/perf-baseline.md` sections "macOS 同机锚点", "macOS 启动耗时基线",
"macOS 预览首帧基线" and the 2026-12-14 load_ms regression fix. The 2026-12-14
row reflects the qhull re-anchoring fix (`get_convex_hull_shared_ptr_if_ready`
+ shared-mesh `add_volume`), which restored load/arrange after the 2026-12-08
layout refactor.

### Stage timings (ms, lower is better)

| Stage / metric | 400k sphere | 2m sphere | Notes |
|---|---:|---:|---|
| Model load (`load_ms`) | **21** | **106** | 2026-12-14 re-anchor; wall-clock, naturally variable |
| Async plate arrange (`arrange_async_ms`) | **104** | **210** | dispatch on GUI thread ~0 ms; worker total shown |
| Slice (`slice_ms`) | **481–490** | not sliced in anchor tier | libslic3r full slice |
| G-code preview parse (`preview_parse_ms`) | **32** | — | pure CPU parse, stable anchor |
| MeshData serialization (`meshdata_ms`) | 0 | 2 | stable anchor; bytes 7.17 MB / 35.94 MB |
| Scene expand (`scene_expand_ms`) | 2 | 9–12 | verts 199,082 / 998,286 |
| BVH pick build (`pick_build_ms`) | 21 | 94–96 | nodes 136,503 / 679,913 |
| BVH ray pick p50 (`pick_ray_p50_ms`) | ~0.0053 | ~0.0084 | 32/32 hits, parity ok |

### Cold launch and peak memory

| Metric | Value | Methodology |
|---|---:|---|
| Cold start to ready (`cold_start_ms`) | **~591** | fresh isolated HOME; process spawn → first-frame proxy line in `startup_diagnostics.log` |
| Warm start (`cold_start_ms`) | **583–607** (avg ~596) | 5 serial runs, same HOME; ±4% spread |
| Peak RSS at +2.5 s | **~392–395 MiB** | `ps` RSS sample (macOS has no PeakWorkingSet equivalent) |

These are genuine desktop Cocoa/Metal numbers (not offscreen). The proxy point
is the "Startup open-page handled" line emitted after `QQuickWindow::frameSwapped`
and a `QueuedConnection` flush, i.e. the first frame is already on screen.

## Reproducing on your machine

Build the canonical targets first (macOS, single build dir), then generate the
models and run the harness:

```bash
cmake --build build --parallel
python3 scripts/perf/gen_benchmark_models.py build/perf_models
python3 scripts/perf/run_public_benchmark.py \
  --owzx-perfbench build/PerfBench \
  --owzx-cli build/owzx-cli \
  --owzx-app build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer \
  --models build/perf_models --runs 3 \
  --out-json build/perf_out/public_benchmark.json \
  --out-md build/perf_out/public_comparison.md
```

For a direct side-by-side against an installed official OrcaSlicer on the same
machine and same models, add its binaries:

```bash
python3 scripts/perf/run_public_benchmark.py \
  --owzx-perfbench build/PerfBench \
  --owzx-app build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer \
  --orca-cli /Applications/OrcaSlicer.app/Contents/MacOS/owzx-cli \
  --orca-app /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
  --models build/perf_models --runs 3 \
  --out-json build/perf_out/public_benchmark.json \
  --out-md docs/performance-comparison.md
```

The generated Markdown table includes the exact OS, CPU, RAM, commit SHA and
per-metric min-of-N samples, so any published figure can be traced back to a
specific build and host.

## Honesty notes / limitations

- `load_ms` and `slice_ms` are **volatile wall-clock** metrics (disk cache,
  antivirus, background load). The harness takes min-of-N; for regression
  decisions the project uses the stable anchors (`meshdata_ms`,
  `scene_expand_ms`, BVH metrics, `preview_parse_ms`) documented in
  `docs/perf-baseline.md`.
- Cross-machine comparison is only meaningful on identical hardware/OS and
  with the same generated models. The numbers above are from a specific Apple
  M6 host and are provided as a reproducible reference, not a universal claim.
- The official OrcaSlicer comparison is **optional**: the harness never
  fabricates competitor numbers. If `--orca-*` tools are not supplied, no
  competitor figures are emitted.
- macOS `peak_rss_mb` is a sampled RSS value, not a true peak working-set
  metric; Windows uses `PeakWorkingSet64` and the two are not directly
  comparable.
