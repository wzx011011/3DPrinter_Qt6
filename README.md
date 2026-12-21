<div align="center">

<img src="resources/branding/EmberSlice_1024.png" width="120" height="120" alt="EmberSlice logo">

# EmberSlice（烬切）

**A native Qt 6.12 desktop slicer built on OrcaSlicer `libslic3r`, with Metal rendering and two AI-assisted CAD engines on macOS.**

[![Qt](https://img.shields.io/badge/Qt-6.12-D97757?logo=qt&logoColor=white)](#architecture)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11-475569)](#architecture)
[![Engine](https://img.shields.io/badge/Slicer%20Core-OrcaSlicer%20v2.5.3%20libslic3r-D97757)](#verified-performance)
[![License](https://img.shields.io/badge/License-AGPL--3.0-475569)](#license--acknowledgments)
[![Languages](https://img.shields.io/badge/Languages-6%20·%20zh%20en%20ja%20ko%20de%20fr-D97757)](#why-emberslice)

**English** | [简体中文](README.zh-CN.md)

[Why EmberSlice?](#why-emberslice) ·
[AI CAD](#dual-engine-ai-parametric-cad--in-process-slicer-agent) ·
[Showcase](#visual-showcase) ·
[Benchmarks](#verified-performance) ·
[Architecture](#architecture) ·
[Build & Run](#quick-start-build--run) ·
[License](#license--acknowledgments)

</div>

---

EmberSlice（烬切）pairs the battle-tested **OrcaSlicer `v2.5.3` (`libslic3r`)** slicing core — pinned at upstream `40c05129` and accelerated through our own patch series — with a **100% native Qt 6.12 / QML / QRhi** front end (**Metal** on macOS, **D3D11** on Windows), a **dual-engine AI parametric CAD sandbox** (build123d + Three.js/Manifold3D), and an **in-process C++ AI agent** with 125 WYSIWYG tools. The macOS CAD engines run in isolated Python and Node.js processes.

Every number in this README is traceable to a measurement recorded in the repository — see [Verified Performance](#verified-performance) for sources, hardware and methodology.

<a id="why-emberslice"></a>
## Why EmberSlice?

### Native speed & zero-stall 3D viewport

The viewport uses Qt 6.12 / QML / **QRhi** with **Metal** on macOS and a **D3D11** backend on Windows. Optional Creality Cloud panels use Qt WebEngine.

- **Hardware-instanced G-code preview**: an `mmap` toolpath parser streams directly into **32 B/segment** GPU instance buffers, with O(1) color-mode switching via a single UBO LUT update — zero VBO rebuilds.
- **Chunked GPU mesh cache** with frustum/backface culling, spatial LOD and Studio PBR + soft ground-contact shadows.
- **Parallel Binned-SAH BVH picking**, `mmap` + TBB 64-bucket binary STL/3MF import.
- **Big-model behavior** (5M-triangle STL, installed DMG, this machine & model only): import-to-geometry-ready **0.586 s** (median of 3), max GUI frame gap **25 ms** (median), final RSS **~1.6 GiB** — see [MAC-05](tests/README.md#mac-05-法线模型尺寸和安装版对照).
- **Ember theme**: terracotta `#D97757` accent across warm-charcoal (dark) and warm-parchment (light) themes, 246 re-themed toolbar/sidebar/active-state icons.
- **6 UI languages**: `zh_CN`, `en`, `ja`, `ko`, `de`, `fr`.
- **6-DOF FPV camera** with roll and wide-FOV control, verified with a 60 fps Metal screen capture.

### Dual-engine AI parametric CAD & in-process slicer agent

Model things that a slicer alone cannot, without leaving the app:

| | Engine A — precision | Engine B — organic |
|---|---|---|
| **Stack** | `build123d` 0.14 + OpenCASCADE (B-Rep) | `Three.js` + `Manifold3D` WASM CSG (isolated Node sandbox) |
| **Best for** | mechanical & functional parts — brackets, enclosures, jigs | figurines, mecha, lamps, organic sculptures |
| **Output** | exact `.step` + watertight `.stl` | 100% watertight `.stl` (`openEdges = 0`, `nonManifoldEdges = 0`) |
| **Safety** | AST allowlist sandbox (no FS/network/process access) | isolated Node `vm` sandbox |

The agent loop around both engines:

- **Closed-loop VLM self-check**: each modeling step is rendered as a deterministic 4-view offscreen image set and reviewed by the vision model before it is accepted; HTTP 400/422 endpoints automatically degrade to a text-only session.
- **Interactive `PARAMS` sliders**: scripts expose a slider schema; you retune dimensions live in the sidebar and the model rebuilds.
- **Step-by-step timeline HUD**: every modeling step replays in the central 3D viewport (`CadBuildTimelineBar`), with automatic restore of the final geometry before slicing or rebuilds.
- **`.3mf` persistence**: parametric scripts and parameters travel inside the project (`Metadata/owzx_parametric_cad.json`).
- **Bring your own model**: any **OpenAI-compatible or Anthropic-compatible HTTP endpoint** works, with one-click presets for Zhipu GLM, DeepSeek, Qwen, Claude, OpenAI, Gemini and local Ollama. A loopback-only **MCP HTTP server** (Bearer-token auth) lets external clients such as Claude Code or Cursor drive the same tool registry.
- **Local official CLI backends — zero API key**: instead of an HTTP key, the agent can drive your locally installed, already-authenticated official CLIs — **Codex CLI** (`codex exec --json`), **Claude Code CLI** (`claude -p --output-format stream-json --verbose`) and **Antigravity CLI** (`agy -p --output-format stream-json`) — using only their documented public streaming interfaces. CLI turns pass through a deterministic tool-call envelope, so they reach the exact same tool registry and permission gate as HTTP turns (`AiCliAdapter`).
- **4-layer live process UI, hardened for extreme load**: a collapsible streaming-thinking card, a live tool-script drafting card with KB progress and tail preview, and a bottom activity bar with an elapsed timer track every turn in real time. Streaming deltas coalesce on a 50 ms timer (~20 Hz ceiling, flushed losslessly at every turn boundary) to end O(N²) glyph reshaping, and `DelegateChooser` single-card rows instantiate 3–16 QML objects per transcript row instead of 50 (~83% fewer).
- **Modular AI stack**: SSE decoding (`AiSseParsers`), CLI transports (`AiCliAdapter`), the system prompt (`AiSystemPrompt`) and domain tool units (`AiSceneTools` / `AiPresetSliceTools` / `AiCadTools`) are separate units; `CadSandboxRunner` + `CadProjectPersistence` sit behind the CAD loop and five single-card components (`panels/chat/Ai*.qml`) behind the chat UI.
- **125 WYSIWYG in-process tools** (`AppToolRegistry`): selection, transforms, layout, presets, slicing, export — destructive operations require an in-chat confirmation card.

### Multi-brand LAN printing & honest Orca interop

- **12 of 17 upstream PrintHost protocols** have real asynchronous clients: Moonraker/Klipper, OctoPrint, PrusaLink, PrusaConnect, Duet (RRF + DSF), CrealityPrint, Repetier, Obico, AstroBox, MKS, ESP3D, FlashAir. The remaining 5 (UltiMaker, Flashforge, SimplyPrint, ElegooLink, 3DPrinterOS) are honestly listed as not yet implemented.
- **Generic Klipper/Moonraker discovery, on by default**: the Device Monitor starts in real-LAN `moonraker` mode — mDNS scan with `/server/info` fallback probing and webcam auto-discovery via `/server/webcams/list` — alongside the Creality LAN protocol.
- **Safe preset interchange**: importing official `.orca_bundle` / `.orca_printer` / JSON bundles strips executable `post_process` scripts (they never gain execution rights just by being loaded) while preserving `filament_colour` round-trips; exports strip print-host credentials.
- **Cross-volume atomic export**: fixes the macOS `renamex_np(RENAME_EXCL)` failure on SMB/exFAT/FAT32 volumes, verified against a real mounted SMB volume.
- **Honesty note**: every PrintHost client is verified against local loopback harnesses (real TCP servers, digest auth, WebSocket chains — `PrintHostServiceTests` 24/24). Real-hardware validation across community printers is **ongoing**, and physical-printer firmware testing is currently a deferred item — see [Status](#honest-status--roadmap).

<a id="visual-showcase"></a>
## Visual Showcase

Real captures from the Release build on QRhi **Metal** (Apple Silicon), in the Ember terracotta theme:

| ![AI parametric gear with PARAMS sliders on Metal](docs/assets/showcase/emberslice_ai_cad_gear_metal.png)<br>**AI parametric gear · live `PARAMS` sliders** | ![AI four-view self-check thumbnails on Metal](docs/assets/showcase/emberslice_ai_cad_quadview_metal.png)<br>**Closed-loop VLM self-check · 4-view thumbnails** |
|---|---|
| One prompt → OpenCASCADE B-Rep gear (watertight STL + exact STEP), rebuilt live from the sidebar sliders (teeth, module, bore…); the in-chat timeline HUD replays every modeling step (step 4/4 shown). | Every modeling step renders a deterministic 4-view offscreen image set that the vision model reviews before the step is accepted. |
| ![AI parametric headphone hook on Metal](docs/assets/showcase/emberslice_ai_cad_hook_metal.png)<br>**AI parametric hook · follow-up build (v2)** | ![Prepare workspace with the in-process AI assistant on Metal](docs/assets/showcase/emberslice_prepare_ai_metal.png)<br>**Prepare workspace · in-process AI assistant** |
| A follow-up prompt adds a desktop headphone hook; dragging the exposed slider schema (desk thickness, hook width, wall, arm) rebuilds it in real time. | Native QML workspace on the textured K1C PEI plate — the assistant proposes one-click slicing prompts backed by 125 WYSIWYG in-process tools. |

<a id="verified-performance"></a>
## Verified Performance

### Slicing engine · December 21, 2026

On one Apple M6, median `Print::process()` time fell by **45.39%** on a grid-supported tower, **15.64%** on 20 objects and **18.88%** on a folding fan versus upstream v2.5.3. Each was faster in all six alternating pairs after warm-up. The sphere took 2.32% less time at the median and was faster in four pairs. Executable instructions matched for all four models. Timing excludes import and export. See the [method](docs/performance-comparison.md) and [per-run data](docs/benchmarks/kernel-20261221.json).

### Historical CLI results · December 17, 2026

Same-machine dual-CLI comparison against **official OrcaSlicer 2.5.3** — three alternating serial rounds, no warm-up, both sides slicing the identical fixed-plate 3MF on the same machine (Apple M6, macOS 27.0, 16 GiB, Release builds, 2026-12-17, after engine patches `0028`/`0029`). Timings include process startup through export and exit. Raw JSON is archived locally.

| Scenario | EmberSlice CLI | OrcaSlicer 2.5.3 CLI | Speedup | Toolpath equivalence | Peak RSS (Ember / Orca) |
|---|---:|---:|---:|---|---|
| 400k-face sphere · 500 layers | **949.2 ms** (min of 3) | 1,924.7 ms | **2.03×** | Machine commands and M73 values match. M73 positions differ. | **421** / 576 MiB |
| Overhang tower · 500 layers + supports | **959.5 ms** (min of 3) | 1,749.3 ms | **1.82×** | ✅ `executable_sequence_equal=True` | **498** / 572 MiB |
| 2M-face grid · 20 islands · 90 layers | **2,959.6 ms** (median) | 3,608.6 ms (median) | — | 694,372 commands each, 24 unclassified differences | — |

Supplementary single-side scenarios (same machine, EmberSlice CLI):

- **20-shell split + supports** (`--split --enable_support 1`): 4,512.2 ms → **2,482.3 ms** (1.82× end-to-end).
- **5M-face precision + parametric CAD combo 3MF** (75.7 MB, 500 layers): 28.43 s → **17.81 s** (load 18.77 s → 10.54 s).

In-process stages (PerfBench, 3-round medians): 2M-face load **54 ms** · scene expand **10 ms** · BVH ray-pick parity **32/32** · 400k-face slice **497 ms** · preview parse **33 ms** · 250 layers. Re-measured at the release-QA gate with **zero regression** (slice 482 ms, load 53 ms, expand 9 ms).

### Methodology & honesty notes

- [Comparison methodology](docs/performance-comparison.md) and [same-machine baselines](docs/perf-baseline.md) describe the historical tests.
- Ratios require equivalent effective settings, matching machine command sequences and matching M73 progress values in order. M73 placement may differ.
- These figures describe the December 17 build on one Mac. They do not predict performance for other models or releases.
- [Four support fixtures and measurements for PR #18103](https://github.com/OrcaSlicer/OrcaSlicer/pull/18103#issuecomment-7890791797) isolate the support-grid changes in a local build.

<a id="architecture"></a>
## Architecture

```mermaid
flowchart LR
  subgraph UI["100% native Qt 6.12 QML UI"]
    PAGES["Prepare · Assemble · Preview · Monitor · Calibration"] --> VM["ViewModels (src/core/viewmodels)"]
  end
  subgraph RT["Dedicated QRhi render thread"]
    RHI["QRhi — Metal (macOS) / D3D11 (Windows)"] --> GPU["Chunked GPU cache · 32 B/seg instanced toolpaths · Studio PBR · Binned-SAH BVH picking"]
  end
  VM -->|"immutable scene snapshots"| RT
  subgraph CORE["Core services (src/core)"]
    ENGINE["libslic3r slicing engine — OrcaSlicer v2.5.3 + patch series 0021–0029"]
    CAD["Dual-engine CAD sandbox — build123d (B-Rep) · Three.js + Manifold3D (WASM CSG)"]
    AI["Native AI runtime — 125 in-process tools · HTTP + local official CLIs · loopback MCP server"]
    HOST["PrintHost & LAN — 12/17 protocols · mDNS · webcam probe"]
    SVC["Preset · project · export services"]
  end
  VM --> CORE
  AI --> CAD
  CAD -->|"STL / STEP / 3MF"| ENGINE
  ENGINE -->|"G-code"| GPU
  HOST -->|"upload · start print"| SVC
```

Key structural rules, enforced by guard tests at the release gate: `src/core` never includes `src/qml_gui` (zero reverse dependencies); heavy data crosses the QML boundary as immutable snapshots, never as live meshes in bindings; the render thread owns its QRhi context; the AI runtime, CAD sandboxes and print-host clients are separate subsystems with their own queues and cancellation paths. The full layering, threading and service-boundary map lives in [`docs/架构说明.md`](docs/架构说明.md).

<a id="quick-start-build--run"></a>
## Quick Start: Build & Run

The only build directory is `build/`. Do not create alternate build directories or hand-rolled CMake commands — the commands below are the canonical configure / build / test invocations.

### macOS (Apple Silicon)

The upstream pin (`OrcaSlicer v2.5.3` @ `40c05129`) is applied automatically from [`patches/orcaslicer/`](patches/orcaslicer) during CMake configure — keep `BUILD_LIBSLIC3R=ON`. Dependencies follow the release workflow ([`.github/workflows/mac-release.yml`](.github/workflows/mac-release.yml)):

```sh
git clone --recursive https://github.com/wzx011011/3DPrinter_Qt6.git
cd 3DPrinter_Qt6

brew install cmake ninja qt@6 boost gmp mpfr eigen nlohmann-json libomp opencv openvdb \
  cereal cgal nlopt assimp draco opencascade tbb libpaho-mqtt ffmpeg node
bash scripts/prepare_mac_libnoise.sh

cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_LIBSLIC3R=ON -DLIBSLIC3R_FROM_SOURCE=ON -DBUILD_CLI=ON \
  -DDEPS_PREFIX="$(brew --prefix)" -DVCPKG_INSTALLED_DIR="$PWD/build/mac-libnoise" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6);$(brew --prefix);$PWD/build/mac-libnoise"
cmake --build build --parallel

./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer   # internal target names stay compatible
```

Run the offscreen test gate on the same `build/`:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

Headless slicing with the CLI (defaults match the GUI first-run profile — Creality K1C 0.4 nozzle, 0.20 mm Standard, Generic PLA):

```sh
./build/owzx-cli --load model.stl --arrange --slice --output-dir out/
```

For a local ad-hoc trial, follow the [macOS packaging and verification guide](docs/macos-release.md). Gatekeeper may block this unnotarized image.

```sh
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh --adhoc build
```

### Windows

The canonical verify-and-build path (static OpenVDB/Blosc/IlmBase/TBB inside the deps prefix):

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

[Windows candidate checks](docs/windows-release.md) run separately. Host validation remains open.

### Optional macOS CAD sandbox setup

Engine B (Three.js + Manifold3D) runs in an isolated Node sandbox; Engine A needs `build123d` importable by the interpreter that launches the sandbox runner:

```sh
scripts/cad/setup_threejs_sandbox.sh          # installs `three` + `manifold-3d` into ~/.cache/owzx-threejs-sandbox
python3 -m pip install "build123d>=0.14"      # Engine A (OpenCASCADE B-Rep)

# smoke-check both sandboxes (5 + 6 cases):
python3 -m unittest discover -s tests/cad -v
```

Benchmark fixtures for the performance entry points:

```sh
python3 scripts/perf/gen_benchmark_models.py build/perf_models
```

<a id="honest-status--roadmap"></a>
## Honest Status & Roadmap

**macOS validation history** · [milestone evidence](docs/源码对照迁移任务追踪.md)

- Full offline slicing stack: multi-plate projects, supports, per-object settings, height ranges, calibration suites (retraction / pressure advance / flow / input shaping / temperature), undo/redo, crash recovery, project save/reopen, headless CLI.
- Dual-engine AI parametric CAD with VLM self-check, sliders, timeline HUD and `.3mf` persistence; local official CLI backends (Codex / Claude Code / Antigravity) and the coalesced live-streaming chat UI.
- 12/17 PrintHost protocols (loopback-verified), generic Klipper/Moonraker discovery + webcam probe, preset round-trip with OrcaSlicer, SMB/exFAT atomic export.
- RC-07 passed 54/54 offscreen CTest suites excluding Windows visual baselines. Its ad-hoc DMG passed isolated installation, project reopening and GUI/CLI G-code comparison for a 20 mm cube.

**Deferred / known limitations**:

- **Windows** · D3D11 and installation need Windows validation. CAD execution is blocked on Windows until OS-level isolation is available.
- **macOS distribution** · Trial images use ad-hoc signatures. Developer ID signing and Apple notarization are pending.
- **Real-printer hardware validation** — PrintHost clients are loopback-tested; firmware-level testing on physical community printers is pending hardware access.
- **Proprietary cloud channels** — Bambu cloud/device binding, OTA and SLA resin pipelines are out of scope; hidden stub entries have no backend and are not advertised as features.
- LAN protocol coverage beyond the 12 listed above; multi-machine fleet aggregation and batch sending.

<a id="docs"></a>
## Documentation

| Document | Scope |
|---|---|
| [docs/performance-comparison.md](docs/performance-comparison.md) | Measurement boundaries, dual-CLI methodology, raw-record locations |
| [docs/源码对照迁移任务追踪.md](docs/源码对照迁移任务追踪.md) | Per-domain status, milestone evidence (MAC-77 → MAC-81), deferred items |
| [docs/架构说明.md](docs/架构说明.md) | Layering, directory organization, service boundaries, threading model |
| [docs/ai-control.md](docs/ai-control.md) | Native AI runtime, 125-tool registry, HTTP + local CLI backends, MCP server, provider config |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) | LAN printer access (Moonraker/Creality protocols, discovery) |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | Upstream pin, engine patch list, module comparison matrix |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | Historical scenario measurements & stage timings |

<a id="license--acknowledgments"></a>
## License & Acknowledgments

EmberSlice is licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) for the full terms. If you distribute the software or modified binary installers, AGPL-3.0 requires you to provide the corresponding source and license notices.

### Upstream & third-party components

| Component | License | Role & source |
|---|---|---|
| **OrcaSlicer** (`v2.5.3`, pin `40c05129`) | AGPL-3.0 | Slicing engine (`libslic3r`), project format & preset baseline (carrying forward Bambu Studio / PrusaSlicer / Slic3r) — submodule `third_party/OrcaSlicer`, patched via [`patches/orcaslicer/`](patches/orcaslicer) |
| **Creality Print** | AGPL-3.0 | Reference for LAN device discovery & Creality Cloud protocol adaptation |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | Cross-platform desktop UI, QML, RHI/Metal graphics abstraction, networking |
| **OpenCASCADE (OCCT)** | LGPL-2.1 (with OCCT exception) | STEP CAD import & triangulation (behind Engine A's build123d) |
| **build123d** (`0.14`) | Apache-2.0 | Parametric B-Rep CAD engine (Engine A, out-of-process sandbox) |
| **Three.js** | MIT | Scene construction for Engine B (out-of-process Node sandbox) |
| **Manifold3D** | Apache-2.0 | WASM CSG booleans & watertight guarantees (Engine B) |
| **CGAL** | GPL-3.0 | 3D mesh booleans & geometry repair |
| **OpenVDB** | MPL-2.0 | Hollowing & voxel geometry processing |
| **meshoptimizer** | MIT | Vertex-cache & index optimization (`vendor/meshoptimizer`) |
| **FFmpeg** | LGPL-2.1 / GPL | Webcam video stream decoding |
