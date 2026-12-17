# Build Rules

The canonical release verification path runs on Windows. On macOS, use the
native development verification below with the same `build/` directory.

## Canonical Command

For the full Windows gate, run

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
```

## Canonical Build Directory

Use only:

```text
build/
```

## macOS Apple Silicon Development Verification

Use the macOS dependencies documented in the README. For the full host gate,
build and run the behavioral suites in the existing `build/` directory. For
iteration follow [verification by change](#verification-by-change).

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

Use only the repository's `build/` and canonical platform entry points. Never share the directory across worktrees, create alternate build scripts, disable `BUILD_LIBSLIC3R`, remove required OpenCASCADE `TK*.dll` files, or clean/delete build outputs without explicit authorization. Preserve unrelated work. Respect the user's current platform scope. Record deferred gates separately and leave existing CI, thresholds and baseline approvals intact.

### Development

Choose checks by observable impact, including shared callers and failure paths. Combine applicable rows. Search registered tests and their assertions first. Reuse an existing case that detects the failure, extend it with data or an assertion if coverage is missing, and add a new scenario only for a distinct risk. See [test maintenance](../../tests/README.md#回归用例).

| Impact | Evidence during iteration |
|---|---|
| Documentation, rules, skills or routing only | Check links, formats, instructions and examples. No product rebuild. |
| Copy, translations, styling or layout only | Check affected locales, loading and the affected view as applicable. Check clipping, focus or accessibility when at risk. No unrelated suites. |
| Local feature, interaction, test or build change | Build affected targets and run relevant cases. Exercise the real entry for changed routing. For registration, fixture or build changes verify discovery, affected consumers and runtime dependencies. |
| QML input and navigation | Default to isolated Qt offscreen window events and assert the user-visible outcome. Follow the [interaction boundaries](../../tests/README.md#交互验证边界). Batch desktop checks at integration unless a native or GPU issue needs earlier reproduction or the user requests it. |
| Slice inputs or outputs, persistence, recovery, undo, concurrency | Require a real behavioral regression using the production path and a discriminating input. Verify the resulting artifact or state, including applicable failure, cancellation, stale completion and preservation cases. Use real slicing, save/reopen or controlled event ordering as relevant. |
| Performance or rendering | Exercise affected stages and representative data. Measure on the same machine for performance claims. Verify real backend frames for visual claims. |
| Packaging, startup or deployment | Test the affected artifact and path. Rebuild and install when the change can only be verified in the installed environment. |

Example for a configured macOS build, from the repository root. Select an existing Qt Test slot or run its owning suite when setup, ordering or shared state matters. Check CTest environment and fixture requirements before invoking a binary directly.

```sh
cmake --build build --target E2EWorkflowTests --parallel &&
  QT_QPA_PLATFORM=offscreen ./build/E2EWorkflowTests retractionTowerSlicesWithIsolatedOverrides
```

For suite selection use `ctest --test-dir build -N` to check registration and, for example, `QT_QPA_PLATFORM=offscreen ctest --test-dir build --no-tests=error -R '^E2EWorkflowTests$' --output-on-failure`. Verify the named cases actually ran, with no unexpected skips. Widen to all affected suites for shared contracts, order-dependent failures or changes to common fixtures. Run the full host gate early if the impact cannot be bounded or the user requests it.

### Integration and release

- Group related work sharing a workflow, dependency or acceptance scenario. Identify the batch boundary and outstanding checks before starting. Verify each changed behavior as it is developed. A worker return, local checkpoint or individual fix does not by itself close a batch.
- At a stage handoff, before merging for delivery, or when the agreed implementation scope ends, run the full applicable host gate once on the final combined product, tests and build inputs. A standalone implementation delivered as a finished stage also closes a batch. A progress update alone does not. Use the macOS build and offscreen CTest above or the canonical Windows script for Windows. Documentation-only batches retain the lightweight checks. Do not indefinitely defer integration by extending a batch.
- Combine the batch's affected paths. For model loading, meshData, scene expansion, picking, slicing, preview parsing or render submission, include the same-machine stage benchmark once on the integrated state. Use the applicable [performance protocol](../../.agents/skills/benchmarking-performance/SKILL.md). Check the Windows slice gate for slicing changes when Windows is in scope. Exercise affected native interactions and GPU paths. Packaging changes require isolated install and launch.
- For release candidates verify the full host gate, applicable slice and performance checks, real graphics backend and isolated installation of the exact candidate. Exercise first run, import, slice, preview, export and reopen via the installed GUI. Verify signing and distribution requirements within scope. A CLI check alone cannot certify the GUI. Keep any unverified platform or distribution requirement open.
- Reuse a completed check across stages only when its tested inputs, binary or package identity, environment, scenarios and required depth match. Verify the diff including uncommitted files. Documentation-only edits outside the build inputs do not invalidate product checks. Rebuild changed targets and rerun affected checks after fixes. A change to integrated build or test inputs requires a fresh full gate at handoff. A failed gate remains failed until the required gate passes. Diagnose with focused reruns first.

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

Keep full logs under `build/` per run. Use the [evidence format](../../.agents/skills/evidence.md) for the command, version, scope, exit status, counts, skips, missing checks and first useful failure. For full gates reconcile configuration, compilation, deployment, smoke and E2E with actual reports. Distinguish targets built from tests executed, including `ViewModelSmokeTests`.
