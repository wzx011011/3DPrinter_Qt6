<div align="center">

<img src="resources/branding/EmberSlice_1024.png" width="112" height="112" alt="EmberSlice logo">

# EmberSlice（烬切）

**A native Qt 6.12 desktop 3D slicer powered by OrcaSlicer `libslic3r`, with Apple Metal / D3D11 rendering, dual-engine AI parametric CAD, and Vibe 3D direct mesh editing.**

[![Qt 6.12](https://img.shields.io/badge/Qt-6.12-D97757?logo=qt&logoColor=white)](#architecture)
[![QRhi](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11-475569)](#architecture)
[![Core](https://img.shields.io/badge/Core-OrcaSlicer%20v2.5.3%20libslic3r-D97757)](#verified-performance)
[![License](https://img.shields.io/badge/License-AGPL--3.0-475569)](#license--acknowledgments)
[![Languages](https://img.shields.io/badge/i18n-6%20Languages-D97757)](#highlights)

**English** | [简体中文](README.zh-CN.md)

[Highlights](#highlights) ·
[Showcase](#visual-showcase) ·
[Benchmarks](#verified-performance) ·
[Architecture](#architecture) ·
[Build & Run](#quick-start) ·
[Contributing](CONTRIBUTING.md) ·
[License](#license--acknowledgments)

</div>

---

EmberSlice combines the proven **OrcaSlicer `v2.5.3` (`libslic3r`)** slicing engine with a native **Qt 6.12 / QML / QRhi** desktop frontend (**Metal** on macOS, **D3D11** on Windows). Beyond fast multi-plate slicing, it brings **parametric CAD modeling** (`build123d` B-Rep + `Three.js` / `Manifold3D` WASM CSG), **Vibe 3D direct mesh editing** (4-joint arm posing, local lasso sculpting, and part replacement), and an **in-process C++ AI agent** with 125+ WYSIWYG tools directly into your slicing workspace.

Every benchmark figure in this README is backed by recorded same-machine measurements and reproducible scripts in the repository.

<a id="highlights"></a>
## Highlights

### 1. Native Qt 6 + Metal / D3D11 Viewport
- **Hardware-instanced G-code preview**: `mmap` toolpath parser streams directly into **32 B/segment** GPU instance buffers; switching preview color modes updates a single UBO LUT (`O(1)`, zero VBO rebuilds).
- **Smooth large-mesh workflow**: `mmap` + TBB parallel STL/3MF import, chunked GPU mesh caching with frustum/backface culling, spatial LOD, Studio PBR lighting, and Binned-SAH BVH ray picking. On Apple Silicon (5M-triangle STL, installed DMG), import-to-ready median is **0.586 s**, max GUI frame stall **25 ms**, RSS **~1.6 GiB**.
- **Complete offline slicing toolkit**: multi-plate projects, painting (supports, seams, fuzzy skin, multi-material), variable layer height, SVG surface embossing, texture displacement, full calibration suite, headless CLI (`owzx-cli`), 6 UI languages (`zh_CN`, `en`, `ja`, `ko`, `de`, `fr`), and Ember dark/light themes.

### 2. Dual-Engine AI Parametric CAD & Flexible Model Backends
| | Precision CAD (Engine A) | Organic Sculpt (Engine B) |
|---|---|---|
| **Runtime** | `build123d` 0.14 + OpenCASCADE B-Rep | `Three.js` + `Manifold3D` WASM CSG |
| **Best for** | Brackets, enclosures, gears, articulated assemblies | Figurines, organic forms, decorative parts |
| **Outputs** | Exact `.step` + watertight `.stl` | 100% watertight `.stl` (`openEdges = 0`) |
| **Isolation** | Out-of-process Python AST-allowlist sandbox | Out-of-process isolated Node `vm` sandbox |

- **Interactive `PARAMS` sliders & `.3mf` persistence**: exposed parameters rebuild B-Rep geometry locally with zero extra AI calls, replay step-by-step in the 3D viewport (`CadBuildTimelineBar`), and travel inside `.3mf` projects (`Metadata/owzx_parametric_cad.json`).
- **Closed-loop 4-view self-check**: deterministic orthographic + isometric views are rendered offscreen for vision-model review before accepting generated geometry.
- **One chat entry point** lets you request a model, change dimensions, move objects or slice a plate. Select an ordinary mesh and ask to pose an arm, reshape a surface, replace a part or reconstruct it from a photo. Vibe 3D opens with the description. Choose the region or file and review the preview before applying. Local Qwen uses text only. Mark joints manually or use a compatible vision model with explicit view sharing.
- **Optional on-demand local AI (Apple Silicon)**: installers ship **zero model weights**. Enable in **Preferences → AI Assistant → Model source → Local model (on demand)** to download Qwen2.5-Coder 1.5B (986 MB) or 7B (4.68 GB), or connect any **OpenAI / Anthropic-compatible endpoint**, **Ollama**, local official CLIs (**Codex**, **Claude Code**, **Antigravity**), or drive the app externally via the loopback-only **MCP HTTP server** ([MCP Quickstart](docs/mcp-quickstart.md)).

### 3. Vibe 3D Direct Mesh Editing (for Plain STLs)
Already have an ordinary `.stl` or `.3mf` with no parametric script? Open **Vibe 3D** from the AI sidebar:
- **4-joint Arm Pose**: click shoulder, elbow, wrist, and target on a limb to bend arms or articulated mechanical claws cleanly — validated by single-contour root isolation, adaptive joint subdivision, and exact CGAL manifold / non-self-intersection checks.
- **Local Lasso Sculpt**: circle any visible surface region to raise, indent, pull, smooth, twist, or bend only the selected patch while leaving the rest of the mesh byte-for-byte untouched.
- **Part / Segment Replacement**: replace an entire volume or a lassoed region with a local STL or generated part, with side-by-side comparison and one-step undo/redo.

### 4. OrcaSlicer Interop & Multi-Brand LAN Printing
- **Safe preset interchange**: imports official `.orca_bundle` / `.orca_printer` / JSON bundles (stripping executable `post_process` scripts on import and host credentials on export).
- **12 of 17 upstream PrintHost protocols** with real async clients (Moonraker/Klipper, OctoPrint, PrusaLink, PrusaConnect, Duet RRF/DSF, CrealityPrint, Repetier, Obico, AstroBox, MKS, ESP3D, FlashAir) plus default Klipper/Moonraker mDNS + webcam discovery.
- **Cross-volume atomic export**: handles macOS SMB/exFAT/FAT32 saves cleanly without rename-exclusive failures.

<a id="visual-showcase"></a>
## Visual Showcase

Real Release captures on Apple Silicon (QRhi **Metal**):

| ![Complex parametric tracked robot with 6 live sliders and 4-view check](docs/assets/showcase/emberslice_robot_parametric_metal.png)<br>**Parametric CAD · live sliders & 4-view check** | ![Precision parametric gear with build timeline](docs/assets/showcase/emberslice_ai_cad_gear_metal.png)<br>**Precision B-Rep gear · step timeline HUD** |
|---|---|
| Five-step parametric tracked robot (59,290 tris, watertight B-Rep) with 6 live sliders (`Scale`, `Head Tilt`, `Head Turn`, `Eye Angle`, `Arm Raise`, `Base Radius`), 4-View Check, Step Replay, and STEP export. | One prompt generates an OpenCASCADE B-Rep gear (STL + STEP) with interactive `PARAMS` sliders and a step-by-step modeling timeline in the 3D viewport. |
| ![Vibe 3D 4-joint arm pose comparison](docs/assets/showcase/emberslice_vibe3d_pose_metal.png)<br>**Vibe 3D · 4-joint arm posing on plain STL** | ![Vibe 3D local lasso sculpt comparison](docs/assets/showcase/emberslice_vibe3d_sculpt_metal.png)<br>**Vibe 3D · local lasso surface sculpt** |
| Pin shoulder, elbow, wrist, and target on a plain STL to pose the mechanical arm and claw cleanly, verified manifold with zero self-intersections. | Lasso a visible region (85 faces) to raise a 2.5 mm chest relief while keeping the rest of the mesh byte-for-byte untouched, with one-step undo. |
| ![Metal 456-layer sliced toolpath preview](docs/assets/showcase/emberslice_sliced_preview_metal.png)<br>**Hardware-instanced Metal toolpath preview** | ![Prepare workspace with native AI assistant](docs/assets/showcase/emberslice_prepare_ai_metal.png)<br>**Prepare workspace · 125+ WYSIWYG AI tools** |
| Applied back onto the Creality K1C plate and sliced in real time (456 layers, 213,691 moves) with 32 B/seg instanced Metal rendering. | Native QML workspace on a textured PEI plate with the in-process C++ AI sidebar and permission-gated destructive actions. |

<a id="verified-performance"></a>
## Verified Performance

### Slicing Core · Same-Machine A/B vs. Upstream OrcaSlicer v2.5.3 (2026-12-21)

Measured on Apple M6 (macOS 27.0, 16 GiB, Release), 6 alternating warm-up pairs per model, timing `Print::process()` with **100% identical executable G-code instructions** on all four fixtures ([methodology](docs/performance-comparison.md), [raw per-run JSON](docs/benchmarks/kernel-20261221.json)):

| Fixture | Median `Print::process()` change | Alternating pairs faster | Executable G-code parity |
|---|---:|---:|---|
| Grid-supported overhang tower | **-45.39%** | 6 / 6 | Identical |
| Folding fan (high surface detail) | **-18.88%** | 6 / 6 | Identical |
| 20-object multi-part plate | **-15.64%** | 6 / 6 | Identical |
| 400k-triangle sphere | **-2.32%** | 4 / 6 | Identical |

### End-to-End CLI & Viewport Stages

- **Dual-CLI comparison** (2026-12-17, same Apple M6, 3 alternating cold rounds, startup-to-export): 400k-face sphere **949.2 ms** vs. 1,924.7 ms (**2.03×**, 421 vs. 576 MiB RSS); 500-layer overhang tower with supports **959.5 ms** vs. 1,749.3 ms (**1.82×**, `executable_sequence_equal=True`, 498 vs. 572 MiB RSS). See [performance-comparison.md](docs/performance-comparison.md) for full caveats and reproducibility scripts.
- **In-process `PerfBench` medians**: 2M-face STL load **53 ms** · scene expand **9 ms** · BVH ray-pick parity **32/32** · 400k-face slice **482 ms** · 250-layer preview parse **33 ms**.

<a id="architecture"></a>
## Architecture

```mermaid
flowchart LR
  subgraph UI["Native Qt 6.12 / QML UI (src/qml_gui)"]
    PAGES["Prepare · Assemble · Preview · Monitor · Calibration"] --> VM["ViewModels (src/core/viewmodels)"]
  end
  subgraph RT["Dedicated QRhi Render Thread"]
    RHI["Metal (macOS) / D3D11 (Windows)"] --> GPU["Chunked GPU Cache · 32 B/seg Toolpaths · Studio PBR · SAH BVH"]
  end
  VM -->|"immutable snapshots"| RT
  subgraph CORE["Core Services (src/core)"]
    ENGINE["libslic3r (OrcaSlicer v2.5.3 + patches/)"]
    CAD["CAD Sandboxes (build123d · Three.js/Manifold3D)"]
    VIBE["Vibe 3D (Pose · Sculpt · Segment · CGAL Repair)"]
    AI["Native C++ AI Runtime · 125+ Tools · MCP Server"]
    HOST["PrintHost & LAN (12/17 Protocols · mDNS)"]
  end
  VM --> CORE
  AI --> CAD
  CAD -->|"STL / STEP / 3MF"| ENGINE
  VIBE -->|"watertight mesh"| ENGINE
  ENGINE -->|"G-code"| GPU
```

`src/core` has zero reverse dependencies on `src/qml_gui`; live meshes never cross the QML binding layer (render data travels as immutable snapshots to the dedicated QRhi thread); and `third_party/OrcaSlicer` stays pinned cleanly at upstream `40c05129` with all kernel patches maintained in [`patches/orcaslicer/`](patches/orcaslicer). See [`docs/架构说明.md`](docs/架构说明.md) for the complete architecture guide.

### Repository Layout

```text
├── src/
│   ├── core/          # Services, ViewModels, libslic3r bridge, AI runtime, Vibe 3D, CAD sandboxes
│   ├── qml_gui/       # Native Qt 6.12 QML pages, panels, dialogs, QRhi/Metal/D3D11 renderer & shaders
│   └── cli/           # Headless owzx-cli runner
├── patches/orcaslicer/ # Numbered, auditable patch series applied on top of OrcaSlicer v2.5.3
├── third_party/       # OrcaSlicer submodule (pinned at v2.5.3 / 40c05129)
├── tests/             # 55+ CTest / QtTest suites (slicing, CAD, Vibe 3D, AI safety, interactive UI)
├── scripts/           # Packaging, CAD sandbox runners, i18n audit, reproducible benchmarks
├── tools/             # G-code comparator, qmllint & style-literal gates, render micro-bench
├── packaging/         # Windows Inno Setup & release scripts
├── i18n/              # 6-locale Qt translation sources & workflow
├── resources/         # Branding, filament color spectra, third-party license notices
└── docs/              # Architecture, AI/MCP, benchmarks, release guides, showcase assets
```

<a id="quick-start"></a>
## Quick Start: Build & Run

### macOS (Apple Silicon)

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

./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer
```

Run the offscreen test suite or headless CLI:

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
./build/owzx-cli --load model.stl --arrange --slice --output-dir out/
```

Build a local ad-hoc macOS `.app` / `.dmg` (see [docs/macos-release.md](docs/macos-release.md)):

```sh
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh --adhoc build
```

### Windows

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

### Optional CAD Sandboxes (Manual Dev Setup)

On Apple Silicon, enter a modeling request in chat. When needed, confirm the download of Python and build123d, Node.js and the Three.js stack, or [TripoSR](docs/vibe-reconstruction.md). The app checks the installation and resumes the task. Developers can also prepare the sandboxes manually.

```sh
scripts/cad/setup_threejs_sandbox.sh          # Three.js + Manifold3D sandbox (~/.cache/owzx-threejs-sandbox)
python3 -m pip install "build123d>=0.14"      # OpenCASCADE B-Rep sandbox
python3 -m unittest discover -s tests/cad -v  # Sandbox smoke tests
```

### Optional four-view vehicle fitting

Open File → Import → Multi-view reconstruction → Local car model. **Build from views** measures four transparent elevations and constructs a 120 mm car without loading a vehicle template. Use matching front, left, rear and right images with visible rims, wheels and a transparent background. This mode approximates low passenger cars with symmetric bodywork. You can still select the Zeekr 001 Plus template explicitly. Both modes compare projected silhouettes and produce a color GLB for viewing and a single solid STL for the plate. See the [input and verification guide](docs/Pixal3D多视角重建.md).

**Refine with Max…** is optional after **Build from views**. Enable the AI assistant and select a signed-in Codex CLI with `gpt-6.3-astra`. **Send and refine** authorizes one request using your account quota. It sends four photo comparisons, two model previews and measurements. The app checks the returned numeric adjustments, rebuilds locally and keeps the original available. Use the version selector to decide which STL goes on the plate. Building from views alone stays offline.

The app embeds the fitting code. Install the optional Python 3.12 runtime once per user from the repository root.

```sh
python3.12 -m venv "$HOME/.cache/owzx-vehicle-fit"
"$HOME/.cache/owzx-vehicle-fit/bin/python" -m pip install --only-binary=:all: -r scripts/cad/vehicle_fit/requirements.txt
```

```powershell
py -3.12 -m venv "$HOME/.cache/owzx-vehicle-fit"
& "$HOME/.cache/owzx-vehicle-fit/Scripts/python.exe" -m pip install --only-binary=:all: -r scripts/cad/vehicle_fit/requirements.txt
```

Alternatively set `OWZX_VEHICLE_PYTHON` to the absolute path of a trusted interpreter with these dependencies. Configure CMake with the runtime present to register the additional `VehicleFitTests` and `VehiclePanelTests` suites (and `ThreejsSandboxTests` is registered alongside `CadSandboxTests` when Python 3 is available). The application does not install these packages or require them for ordinary slicing.

## Project Status & Scope

- **Ready on macOS (Apple Silicon)**: complete offline slicing workflow, multi-plate preview caching, dual-engine AI parametric CAD, Vibe 3D posing/sculpting/part replacement, optional on-demand local Qwen 1.5B/7B, 6 languages, headless CLI, and full offscreen CTest suite coverage (including `ThreejsSandboxTests`, plus `VehicleFitTests` and `VehiclePanelTests` when the optional vehicle runtime is present).
- **In progress / deferred**:
  - **Windows host validation**: D3D11 visual verification and Windows installer testing remain open; Windows CAD script execution stays disabled until OS-level sandboxing is implemented ([docs/windows-release.md](docs/windows-release.md)).
  - **Apple notarization**: current macOS trial DMGs use ad-hoc signing (`Right-Click → Open` on first launch).
  - **Physical printer testing**: PrintHost clients are verified against loopback protocol harnesses; community real-hardware testing is ongoing.
  - **Proprietary clouds**: Bambu cloud binding, OTA, and SLA resin workflows are out of scope.

## Documentation

| Guide | Topic |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | Build guidelines, coding boundaries, testing, and PR checklist |
| [docs/架构说明.md](docs/架构说明.md) | Layering, threading model, QRhi renderer, and service boundaries |
| [docs/ai-control.md](docs/ai-control.md) | Native AI runtime, local models, 125+ tools, and CAD sandboxes |
| [docs/mcp-quickstart.md](docs/mcp-quickstart.md) | Connecting Claude Code, Cursor, or external MCP clients |
| [docs/vibe-reconstruction.md](docs/vibe-reconstruction.md) | Optional local image-to-mesh reconstruction setup for Vibe 3D |
| [docs/performance-comparison.md](docs/performance-comparison.md) | Reproducible benchmark methodology and per-run datasets |
| [docs/macos-release.md](docs/macos-release.md) · [docs/windows-release.md](docs/windows-release.md) | Platform packaging, verification, and release workflows |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) | Moonraker / Klipper and Creality LAN printer integration |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | Upstream OrcaSlicer v2.5.3 pin, patch list, and feature parity |

<a id="license--acknowledgments"></a>
## License & Acknowledgments

EmberSlice is free and open-source software licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) and [resources/licenses/THIRD-PARTY.md](resources/licenses/THIRD-PARTY.md).

| Component | License | Role |
|---|---|---|
| **OrcaSlicer** (`v2.5.3`, pin `40c05129`) | AGPL-3.0 | Slicing core (`libslic3r`), 3MF format & presets (building on Bambu Studio / PrusaSlicer / Slic3r) |
| **Creality Print** | AGPL-3.0 | LAN discovery & Creality Cloud protocol reference |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | Desktop UI, QML, QRhi (Metal / D3D11), networking |
| **OpenCASCADE (OCCT)** | LGPL-2.1 (OCCT exception) | STEP import & B-Rep geometry kernel |
| **build123d** (`0.14`) | Apache-2.0 | Parametric B-Rep CAD engine (out-of-process sandbox) |
| **Three.js** & **Manifold3D** | MIT / Apache-2.0 | Organic CSG sandbox & watertight booleans |
| **CGAL** & **OpenVDB** | GPL-3.0 / MPL-2.0 | Mesh booleans, Vibe 3D manifold verification & voxel ops |
| **meshoptimizer** & **FFmpeg** | MIT / LGPL-2.1 | Mesh index optimization & webcam stream decoding |
