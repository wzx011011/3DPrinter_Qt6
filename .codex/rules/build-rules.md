# Build Rules

The canonical release verification path runs on Windows. On macOS, use the
native development verification below with the same `build/` directory.

## Canonical Command

Run full verification with:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
```

## Canonical Build Directory

Use only:

```text
build/
```

## macOS Apple Silicon Development Verification

Configure the existing `build/` directory with the macOS dependencies documented
in the README. Build and run the behavioral suites.

```sh
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

The committed visual baselines were captured on Windows. macOS UI smoke and
interaction checks run through `QmlSmokeTests` and `QmlInteractiveUiTests`.
For changes that affect the stage benchmark, use the native `PerfBench` and
compare against measurements from the same Mac.

```sh
QT_QPA_PLATFORM=offscreen PERF_BENCH_MODELS_DIR="$PWD/build/perf_models" \
  PERF_BENCH_REPORT="$PWD/build/perf_out/macos_stage_report.json" ./build/PerfBench
```

Generate missing benchmark fixtures with
`python3 scripts/perf/gen_benchmark_models.py build/perf_models`.

## Verification by change

Use only the repository's `build/` and canonical platform entry points. Never share the directory across worktrees, create alternate build scripts, disable `BUILD_LIBSLIC3R`, remove required OpenCASCADE `TK*.dll` files, or clean/delete build outputs without explicit authorization. Preserve user work and unrelated modifications.

| Change | Required evidence |
|---|---|
| Documentation, skill instructions or agent routing only | Check relevant links, formats, scope and examples. State that no product rebuild ran. |
| C++, QML, tests or build scripts | Run targeted regressions and the full host gate on the final integrated state. Report each omitted or skipped case and reason. |
| Slice inputs, computation or outputs | Check the Windows slice regression gate below. Host-only checks cannot replace the release baseline. |
| Model load, meshData, scene expansion, picking, slicing, preview parsing or render submission | Additionally run the stage benchmark on the same machine. Use the macOS command above or the Windows command below. |
| UI, graphics, packaging or hardware claims | Verify the applicable real backend, installed artifact or device. State the untested boundaries separately. |

Windows stage benchmark after the canonical build:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/perf/run_stage_bench.ps1
```

Compare the same platform, configuration, model tier, cache state and measurement boundaries using [performance baselines](../../docs/perf-baseline.md). Investigate persistent regressions beyond the documented noise band (roughly 10% for stable stage metrics). Keep raw samples and reruns. The slice gate has its own thresholds. Run benchmarks without competing builds, tests or GPU workloads.

## Canonical Verify Pass Criteria

For a Windows release, require the canonical script to exit 0, successful configuration or validated reuse, compilation, deployment, launch liveness, every blocking test with zero failures, and all applicable conditional stages including RenderBench and the slice gate. Reconcile current script invocations with actual reports in `build/*.verify.txt` and native logs. A missing suite, unexplained skip, crash or timeout cannot establish coverage. Check the E2E prerequisite probe and distinguish absent prerequisites from failures after a successful probe.

The current Windows `Invoke-QtTestReport` groups are listed for review. Recheck them against `scripts/auto_verify_with_vcvars.ps1` whenever it changes. The Windows list and macOS CTest discovery are different.

- Scene and interaction: `PrepareSceneDataTests`, `PartPlateTests`, `ObjectPickingTests`, `GizmoGeometryTests`, `NavigatorCubeTests`, `CameraParityTests`, `ViewportContextMenuTests`.
- UI: `QmlUiAuditTests`, `QmlSmokeTests`, `QmlInteractiveUiTests`, `VisualRegressionTests`.
- Application and pipeline: `AppToolTests`, `ViewModelSmokeTests`, `ServiceSeamTests`, `PreviewToolpathGeometryTests`, `PreviewParserTests`, `CliTests`, `E2EWorkflowTests`.

If a report conflicts with a suite count in historical notes, check the current executable, registered tests, build identity and per-test log. See [diagnostics](debugging.md) for stale build triage.

## Slice Regression Gate (part of the canonical verify)

`auto_verify_with_vcvars.ps1` ends with a conditional slice regression gate
(`scripts/perf/run_slice_gate.ps1`). Check `$sliceGateSurface` in the canonical script for the exact file patterns. It checks uncommitted changes, changes since the last recorded green commit and missing or invalid gate state. A refactor can put slicing work outside those patterns. When relevant work is missed, use `OWZX_SLICE_GATE=force` for the canonical run and restore the prior environment afterwards. Record the actual trigger and report. A skipped or missing script is not a passing slice check.

- Correctness layer (hard fail, exit 1): headless `owzx-cli` slices of
  `bench_sphere_400k.stl` + `Block20XY.stl` with pinned config are normalized
  by `tools/gcode_compare.py` and compared field-exact against the committed
  golden baseline `tests/data/slice_gate_baseline.json`.
- Efficiency layer (hard fail, exit 2): PerfBench slice stage, min-of-N
  wall clock (default N=3, `OWZX_SLICE_GATE_REPEATS`), vs baseline thresholds
  (slice_ms +25%, preview_parse_ms +10%; one automatic re-measure round before
  failing — docs/perf-baseline.md noise rules).
- Step-profile layer (P4, hard fail, exit 2, added 2026-10-13): four
  representative models (sphere_400k / overhang_tower / grid_20x100k /
  block_20xy), one PerfBench profile round each, comparing per-step wall
  clock from `SliceService::sliceStepTimeline()` against
  `baseline.step_profiles` (`steps_ms` keyed by the §6d step keys). A step is
  a regression only when it exceeds +30% AND the baseline step is >= 20 ms
  (small steps are noise-exempt); one breaching round triggers an automatic
  profile re-measure, and only a breach in BOTH rounds exits 2 (same rule as
  the efficiency layer). A step KEY appearing or disappearing means the
  engine's `set_status` wording changed (upstream submodule bump) — that
  always fails and is re-golded only via `-UpdateBaseline` after human
  review. The tower tier enables `enable_support` inside PerfBench (support
  generation is its workload); per-step baseline numbers live in
  docs/perf-baseline.md.
- Exit codes: 0 pass / 1 correctness regression / 2 efficiency or step-profile
  regression / 3 infra error. Any nonzero exit fails the whole verify.
- `OWZX_SLICE_GATE=0` skips; `OWZX_SLICE_GATE=force` runs regardless of the diff.
- Re-golding after an INTENDED slice-output change (engine upgrade, config
  default change, engine step-text change): run
  `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/perf/run_slice_gate.ps1 -UpdateBaseline`
  on a green build and commit the rewritten `tests/data/slice_gate_baseline.json`
  together with the change. A missing baseline is auto-established (yellow)
  from the current build on the next gate run. That establishes a candidate only. Review the changes before treating it as a trusted reference.
- Gate state (last green commit) lives in `build/perf_out/slice_gate_state.json`;
  per-run details land in `build/perf_out/slice_gate_report.json`.

## Expected Environment

- Windows 10/11, Visual Studio 2022 MSVC, CMake, Ninja, C++17, Qt 6.12 and the OrcaSlicer dependency prefix. Check the actual kit selection in `scripts/auto_verify_with_vcvars.ps1`, `CMakeLists.txt` and `.github/workflows/tag-build.yml`.
- macOS Apple Silicon uses the dependency and configure instructions in [README](../../README.md#macos-apple-silicon-development--benchmarks). Check the existing CMake cache before changing any paths.
- Keep Qt tools, libraries and deployed plugins from the same kit. The [Qt upgrade notes](../../docs/qt612-upgrade-notes.md) record historical CMake overrides, installer constraints and stale runtime diagnostics. Revalidate them when changing kits.
- Git must be available during configure to apply the reviewed series in `patches/orcaslicer/`.

## RHI Rendering Backend Commitment

- The Windows release commitment is **Windows + D3D11**. The backend selector probes D3D11-first
  (`src/qml_gui/Renderer/RhiBackendSelector.cpp`); that is the product
  commitment, not an accident of the code.
- D3D12 is **not** part of the commitment: it crashes at QQuickWindow
  swapchain init (0xC0000005) on AMD Radeon APU (mainstream integrated)
  graphics — confirmed on a real machine in v5.7 Phase 211. It remains
  reachable only as an explicit debug opt-in via `OWZX_RHI_RENDERER=d3d12`
  (with `OWZX_D3D12_DEBUG` for the debug layer), not as a default candidate.
- macOS Apple Silicon development uses Metal. The macOS workflow in `.github/workflows/mac-release.yml` builds, tests and packages the app. Its existence does not establish signed distribution, notarization or a Windows pass. Expanding the supported backend matrix requires a product decision.

## OrcaSlicer Submodule

- The submodule stays a pristine upstream checkout; the gitlink pins the
  upstream baseline commit and carries no OWzx edits.
- All OWzx compatibility changes live in `patches/orcaslicer/*.patch` and are
  applied to the submodule working tree automatically at configure time.
  Configure is idempotent (fingerprint stamp `.owzx-patches-applied` plus a
  dirty-tree check); an out-of-sync submodule fails configure loudly instead
  of building an unknown tree.
- Before changing or replaying a series, compare the gitlink, checkout, diff, untracked files and the configure stamp. Preserve unrelated work. Never assume a dirty tree is disposable. If reconciliation requires destructive cleanup, obtain explicit authorization first. Reconfigure via the platform workflow and verify the new state with `PatchStateCheck` where available.

## Verification Reporting

When reporting verification, state:

- The exact command run.
- Whether configure/build/app smoke/E2E tests passed.
- Whether `ViewModelSmokeTests.exe` was built only or also executed.
- Any environment-dependent checks that were skipped or require manual validation.
