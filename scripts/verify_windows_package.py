"""Check the staged, portable and installed Windows payloads before launch."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
from zipfile import ZipFile

REQUIRED = (
    "OWzxSlicer.exe", "owzx-cli.exe", "Qt6Core.dll", "Qt6Quick.dll", "Qt6Qml.dll",
    "platforms/qwindows.dll", "tls/qschannelbackend.dll",
    "qml/QtQuick/qtquick2plugin.dll", "qml/QtQuick/Controls/qtquickcontrols2plugin.dll",
    "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll",
    "libgmp-10.dll", "libmpfr-4.dll", "TKernel.dll",
    "QtWebEngineProcess.exe", "resources/icudtl.dat", "resources/qtwebengine_resources.pak",
    "translations/qtwebengine_locales/en-US.pak",
    "resources/profiles/Creality.json", "resources/info/nozzle_info.json",
    "resources/filament_mixing/standard_color_recipes.json",
    "resources/filament_mixing/base_color_spectra.json",
    "resources/filament_mixing/cie_d65_1931_2deg.csv",
    "resources/filament_mixing/SOURCES.md",
    "resources/scripts/cad/vibe_reconstruct.py", "LICENSE",
    *(f"{lang}.qm" for lang in ("en", "zh_CN", "ja", "ko", "de", "fr")),
)


def digest(path: Path) -> bytes:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


def verify_staging(root: Path, repo: Path, occt: Path) -> None:
    for name in REQUIRED:
        path = root / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing or empty runtime file: {name}")
    for folder in ("profiles/Creality/machine", "textures/displacement", "handy_models"):
        if not any(p.is_file() and p.stat().st_size for p in (root / "resources" / folder).rglob("*")):
            raise ValueError(f"Missing resource tree: {folder}")
    libraries = list(occt.glob("TK*.dll"))
    if not libraries:
        raise ValueError(f"Missing OCCT dependencies: {occt}")
    for dll in libraries:
        if not dll.stat().st_size or digest(dll) != digest(root / dll.name):
            raise ValueError(f"Wrong OCCT library: {dll.name}")
    for name in REQUIRED:
        if name.startswith("resources/filament_mixing/"):
            source = repo / name
            if name.endswith("/standard_color_recipes.json"):
                source = repo / "third_party/OrcaSlicer" / name
        elif name.startswith("resources/scripts/"):
            source = repo / name.removeprefix("resources/")
        else:
            continue
        if digest(root / name) != digest(source):
            raise ValueError(f"Stale resource: {name}")


def verify_copies(root: Path, archive: Path, installed: Path) -> None:
    # Check the entire file inventory, including delay-loaded libraries and
    # presets that the smoke test never opens. Inno adds its own uninstaller.
    files = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}
    with ZipFile(archive) as portable:
        names = [i.filename for i in portable.infolist() if not i.is_dir()]
        if len(names) != len(files) or set(names) != files.keys():
            raise ValueError(f"Portable file inventory mismatch: {sorted(set(names) ^ files.keys())[:5]}")
        for name, path in files.items():
            expected = digest(path)
            with portable.open(name) as member:
                if hashlib.file_digest(member, "sha256").digest() != expected:
                    raise ValueError(f"Portable content mismatch: {name}")
            if digest(installed / name) != expected:
                raise ValueError(f"Installed content mismatch: {name}")
    print(f"Verified {len(files)} files in ZIP and installation")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("payload", type=Path)
    parser.add_argument("--occt", type=Path)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--installed", type=Path)
    args = parser.parse_args()
    if args.occt:
        verify_staging(args.payload, Path(__file__).resolve().parents[1], args.occt)
    elif args.archive and args.installed:
        verify_copies(args.payload, args.archive, args.installed)
    else:
        parser.error("supply --occt or both --archive and --installed")
