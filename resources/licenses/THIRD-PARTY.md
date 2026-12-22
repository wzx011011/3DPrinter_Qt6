# EmberSlice · Third-party software and data

EmberSlice uses the OrcaSlicer engine, with contributions from the Slic3r, PrusaSlicer,
Bambu Studio and OrcaSlicer communities. EmberSlice is distributed under GNU AGPL v3.
See `../LICENSE` and the corresponding EmberSlice source archive supplied alongside
the disk image. That archive includes the OrcaSlicer source, local patches, build
instructions and the original source headers. Authors retain their respective rights.

## Application and engine

- [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) and bundled libraries.
  See `OrcaSlicer/deps_src` for the notices preserved from the source distribution
  and the archive for individual component headers including Clipper2, Qhull,
  libigl, miniz, MCUT, libnest2d and NanoSVG. Some notices cover optional components.
- [meshoptimizer](https://github.com/zeux/meshoptimizer) by Arseny Kapoulkine.
  See `meshoptimizer.md` for the MIT license.
- [libnoise](https://github.com/SoftFever/Orca-deps-libnoise/tree/1.0),
  copyright 2003–2004 Jason Bevins. LGPL v2.1 or later.
- [Qt](https://www.qt.io/) and its modules, copyright The Qt Company Ltd and
  contributors. The Homebrew inventory includes Qt WebEngine and its
  `LICENSE.Chromium`. For Chromium's built-in credits see `chrome://credits`
  in a supported Qt WebEngine view. Qt's module build number may differ from the
  source package version, particularly for Qt WebEngine.
- Open CASCADE Technology includes an exception. See the OCCT license and exception
  under `Homebrew/opencascade`. Boost's license is also reproduced as `LICENSE.BSL`
  under `Homebrew/cgal`. The GPL and LGPL texts are included under `Homebrew/ffmpeg`.
- This software uses portions of the FreeType Project (https://freetype.org/).
  All rights reserved. See `FreeType.txt`.
- CAD includes three.js and manifold-3d. Their original licenses are next to their
  code in `../scripts/cad/node_modules/{three,manifold-3d}/LICENSE`.

## Fonts and data

This software uses HarmonyOS Sans Fonts. Copyright 2021 Huawei Device Co., Ltd.
The fonts are included unmodified. See [the license](HarmonyOS-Sans.txt)
and its [OpenHarmony source](https://github.com/openharmony/global_system_resources/blob/master/LICENSE_Fonts).
See `../filament_mixing/SOURCES.md` for colour data and the OrcaSlicer source
archive for printer profiles, textures and sample models.

## Inventory

`components.json` maps the deployed Apple Silicon libraries, helpers and plugins
to Homebrew packages using Mach-O UUIDs and pinned compatibility bottles. It also
lists selected header dependencies and CAD package versions. The license identifiers
and source locations are Homebrew SPDX metadata for the packages. They do not
override the original license texts, or imply that every optional module is used.

## Optional local modeling components

The Apple Silicon installer can fetch these components on request. The app
keeps them in its local data directory. See the packages for individual notices.

- [Node.js](https://nodejs.org/), [Three.js](https://threejs.org/) and
  [Manifold](https://github.com/elalish/manifold) for sculptural modeling.
- [uv](https://github.com/astral-sh/uv), [Python](https://www.python.org/)
  and [build123d](https://github.com/gumyr/build123d) for precision modeling.
- [TripoSR](https://github.com/VAST-AI-Research/TripoSR),
  [model weights](https://huggingface.co/stabilityai/TripoSR),
  [DINO configuration](https://huggingface.co/facebook/dino-vitb16)
  and the dependencies listed in `scripts/cad/triposr-requirements.txt`
  for local image reconstruction.
