"""Exercise Windows packaging checks without executing product binaries."""
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from zipfile import ZipFile

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
from verify_windows_package import REQUIRED, verify_copies, verify_staging


class PackageTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.payload = self.root / "release"
        self.occt = self.root / "occt"
        self.occt.mkdir()
        for name in (*REQUIRED, "resources/profiles/Creality/machine/k1c.json",
                     "resources/textures/displacement/wood.png", "resources/handy_models/sample.3mf",
                     "TKDESTEP.dll"):
            dest = self.payload / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(b"fixture")
        for name in ("TKernel.dll", "TKDESTEP.dll"):
            shutil.copy(self.payload / name, self.occt)
        for name in ("base_color_spectra.json", "cie_d65_1931_2deg.csv", "SOURCES.md"):
            relative = Path("resources/filament_mixing", name)
            shutil.copy(REPO / relative, self.payload / relative)
        recipes = "resources/filament_mixing/standard_color_recipes.json"
        shutil.copy(REPO / "third_party/OrcaSlicer" / recipes, self.payload / recipes)
        runner = "scripts/cad/vibe_reconstruct.py"
        shutil.copy(REPO / runner, self.payload / "resources" / runner)

    def test_required_files(self):
        verify_staging(self.payload, REPO, self.occt)
        for name in ("fr.qm", "platforms/qwindows.dll", "msvcp140.dll", "TKDESTEP.dll",
                     "resources/handy_models/sample.3mf", "resources/filament_mixing/SOURCES.md"):
            with self.subTest(name=name):
                target = self.payload / name
                old = target.read_bytes()
                target.write_bytes(b"")
                with self.assertRaises(ValueError):
                    verify_staging(self.payload, REPO, self.occt)
                target.write_bytes(old)

    def test_stale_resources(self):
        for name in ("scripts/cad/vibe_reconstruct.py", "filament_mixing/standard_color_recipes.json",
                     "filament_mixing/base_color_spectra.json", "filament_mixing/cie_d65_1931_2deg.csv"):
            with self.subTest(name=name):
                target = self.payload / "resources" / name
                old = target.read_bytes()
                target.write_bytes(b"outdated")
                with self.assertRaisesRegex(ValueError, "Stale resource"):
                    verify_staging(self.payload, REPO, self.occt)
                target.write_bytes(old)

    def test_archive_and_installation(self):
        installed = shutil.copytree(self.payload, self.root / "installed copy")
        (installed / "unins000.exe").write_bytes(b"uninstaller")
        archive = Path(shutil.make_archive(str(self.root / "portable"), "zip", self.payload))
        verify_copies(self.payload, archive, installed)
        target = installed / "Qt6Core.dll"
        target.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Installed content"):
            verify_copies(self.payload, archive, installed)
        shutil.copy(self.payload / target.name, target)
        with ZipFile(archive, "a") as stream:
            stream.writestr("unexpected.exe", b"extra")
        with self.assertRaisesRegex(ValueError, "inventory mismatch"):
            verify_copies(self.payload, archive, installed)
        (self.payload / "Qt6Core.dll").write_bytes(b"changed")
        archive = Path(shutil.make_archive(str(self.root / "changed"), "zip", self.payload))
        shutil.copy(target, self.payload / target.name)
        with self.assertRaisesRegex(ValueError, "Portable content"):
            verify_copies(self.payload, archive, installed)


if __name__ == "__main__":
    unittest.main(verbosity=2)
