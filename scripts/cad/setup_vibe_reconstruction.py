"""Install a trusted, unpacked offline TripoSR bundle without running its code."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import tarfile
import tempfile

from vibe_reconstruct import verify_model


def install_source(archive, root):
    # Adapt only this pinned snapshot. Inference uses skimage and supplied masks,
    # so torchmcubes and rembg are deliberately absent from the runtime.
    with archive.open("rb") as data:
        digest = hashlib.file_digest(data, "sha256").hexdigest()
    if digest != "2e601bcf7c8e0dd74c8f1d4f84a1d250a83f5a7f735ee8cfc947e8b6d48d5469":
        raise ValueError("TripoSR source archive checksum mismatch")
    with tarfile.open(archive) as src:
        for item in src:
            if item.isfile() and (item.name == "TripoSR-main/LICENSE"
                                  or item.name.startswith("TripoSR-main/tsr/")):
                src.extract(item, root, filter="data")
    tsr = root / "TripoSR-main/tsr"

    def patch(name, before, after):
        path = tsr / name
        path.write_text(path.read_text().replace(before, after))

    patch("system.py", 'map_location="cpu")', 'map_location="cpu", weights_only=True, mmap=True)')
    patch("models/isosurface.py", "from torchmcubes import marching_cubes\n", "")
    patch("models/isosurface.py", "Callable = marching_cubes", "Callable = None")
    patch("utils.py", "\nimport rembg\n", "\n# Not needed for premasked inputs\n")
    patch("utils.py", "        image = rembg.remove", "        import rembg\n        image = rembg.remove")
    patch("models/tokenizers/image.py", """hf_hub_download(
                    repo_id=self.cfg.pretrained_model_name_or_path,
                    filename="config.json",
                )""", '"tripo/dino.json"')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--ai-dir", type=Path, help="separately staged Python packages")
    parser.add_argument("--trimesh-dir", type=Path, help="directory containing trimesh 5.2.5")
    parser.add_argument("--destination", type=Path, default=Path.home() / ".cache/owzx-triposr")
    args = parser.parse_args()
    dest = args.destination.absolute()
    if dest.exists() or dest.is_symlink():
        parser.error("Choose an unused destination. Existing installations are preserved.")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as stage:
        root = Path(stage) / "runtime"
        root.mkdir(mode=0o700)
        ignore = shutil.ignore_patterns("__pycache__", "*.pyc", ".lock")
        install_source(args.bundle / "tripo/source.tar.gz", root)
        shutil.copytree(args.ai_dir or args.bundle / "ai", root / "ai", ignore=ignore)
        if args.trimesh_dir:
            for folder in ("trimesh", "trimesh-5.2.5.dist-info"):
                shutil.copytree(args.trimesh_dir / folder, root / "ai" / folder, ignore=ignore)
        if not (root / "ai/trimesh/__init__.py").is_file():
            parser.error("Missing trimesh in ai/. Supply --trimesh-dir.")
        (root / "tripo").mkdir()
        for name in ("config.yaml", "dino.json", "model.ckpt"):
            shutil.copyfile(args.bundle / "tripo" / name, root / "tripo" / name)
        verify_model(root)
        os.rename(root, dest)
    print(dest)


if __name__ == "__main__":
    main()
