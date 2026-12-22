# Contributing to EmberSlice

Thank you for your interest in contributing to **EmberSlice（烬切）**!

## Development Setup

1. Clone with submodules:
   ```sh
   git clone --recursive https://github.com/wzx011011/3DPrinter_Qt6.git
   cd 3DPrinter_Qt6
   ```
2. Follow the platform build instructions in [README.md](README.md#quick-start) (use `build/` as the single CMake build directory).
3. Install the optional pre-commit hook if desired (`githooks/pre-commit`).

## Architectural Boundaries

Before making structural changes, please review [`docs/架构说明.md`](docs/架构说明.md):

- **Strict one-way dependencies**: `src/core/` must never include headers from `src/qml_gui/`.
- **Immutable render snapshots**: heavy mesh and toolpath buffers cross from services to the QRhi render thread as immutable snapshots — never expose raw `Slic3r::Model` pointers to QML bindings.
- **Upstream engine hygiene**: keep `third_party/OrcaSlicer` cleanly pinned at the upstream commit; any `libslic3r` changes belong in numbered patches under `patches/orcaslicer/` (checked by `PatchStateCheck`).
- **Sandbox & safety**: CAD scripts execute only in isolated out-of-process sandboxes; destructive AI tools require user confirmation; imported presets must not auto-execute post-processing scripts.

## Testing & Verification

Run the offscreen CTest suite before opening a pull request:

```sh
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

If you change user-visible strings across QML or C++, check all 6 locales (`zh_CN`, `en`, `ja`, `ko`, `de`, `fr`) with:

```sh
for locale in zh_CN en ja ko de fr; do
  python3 scripts/i18n_audit.py --locale "$locale" --strict
done
```

For CAD sandbox changes:

```sh
python3 -m unittest discover -s tests/cad -v
```

## Pull Request Checklist

- [ ] Changes are scoped cleanly with no stray build logs or temporary artifacts.
- [ ] Affected unit / interactive tests pass (and new behavior or bug fixes include regression tests).
- [ ] Translations pass `scripts/i18n_audit.py --strict` when UI text changes.
- [ ] Benchmarks or performance claims include hardware, fixture, and G-code equivalence details.
- [ ] New dependencies are documented in build scripts and `resources/licenses/THIRD-PARTY.md`.

## License

By contributing, you agree that your contributions will be licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE).
