"""Local-only TripoSR inference. Run with isolated Python 3.12 (-I -S -B)."""
import hashlib
import math
import os
from pathlib import Path
import sys


def verify_model(home):
    expected = {
        "config.yaml": "74ca708ce086bf68e97709ea6b3d91f14717921c04691e84043f0eb8fcc68e62",
        "dino.json": "b87c0270b97db085fd82cf114a761fd0f62ae7914fbd407c752a2260646b689c",
        "model.ckpt": "429e2c6b22a0923967459de24d67f05962b235f79cde6b032aa7ed2ffcd970ee",
    }
    for name, digest in expected.items():
        with (home / "tripo" / name).open("rb") as data:
            if hashlib.file_digest(data, "sha256").hexdigest() != digest:
                raise ValueError("Model checksum mismatch: " + name)
    source = hashlib.sha256()
    for path in sorted((home / "TripoSR-main/tsr").rglob("*.py")):
        source.update(path.relative_to(home).as_posix().encode() + b"\0"
                      + hashlib.sha256(path.read_bytes()).digest())
    if source.hexdigest() != "a06dd6bad1493e6fa4b3b5b11fc2dd65c3fc188bd6bd31f1799880ab6557680b":
        raise ValueError("Offline TripoSR source checksum mismatch")


def prepare(path):
    import numpy as np
    from PIL import Image, ImageOps
    from scipy import ndimage

    with Image.open(path, formats=("PNG", "JPEG")) as pic:
        if pic.width * pic.height > 24_000_000 or getattr(pic, "is_animated", False):
            raise ValueError("Unsupported image size or animation")
        pic = ImageOps.exif_transpose(pic)
        pic.thumbnail((2048, 2048))
        rgb = pic.convert("RGB")
        mask = pic.convert("RGBA").getchannel("A")
    if mask.getextrema()[0] == 255:
        white = np.min(np.asarray(rgb), axis=2) >= 240
        edge = np.zeros_like(white)
        edge[[0, -1], :] = True
        edge[:, [0, -1]] = True
        if np.mean(white[edge]) < 0.9:
            raise ValueError("Expected a white or transparent background")
        bg = ndimage.binary_propagation(edge & white, mask=white)
        mask = Image.fromarray((~bg).astype(np.uint8) * 255)
    bounds = mask.point(lambda a: 255 if a >= 32 else 0).getbbox()
    if not bounds or min(bounds[2] - bounds[0], bounds[3] - bounds[1]) < 16:
        raise ValueError("No distinct foreground")
    pic = rgb.crop(bounds)
    size = round(max(pic.size) / 0.86)
    square = Image.new("RGB", (size, size), (128, 128, 128))
    square.paste(pic, ((size - pic.width) // 2, (size - pic.height) // 2), mask.crop(bounds))
    return square.resize((512, 512), Image.Resampling.LANCZOS)


def infer(image, home, fit):
    import numpy as np
    import torch
    import trimesh
    from skimage.measure import marching_cubes
    from tsr.system import TSR

    torch.set_num_threads(min(5, os.cpu_count() or 1))
    device = "mps" if torch.backends.mps.is_available() else "cpu"
    with torch.inference_mode():
        model = TSR.from_pretrained(str(home / "tripo"), "config.yaml", "model.ckpt").eval().to(device)
        code = model([image], device=device)[0]
        n = 192
        r = model.renderer.cfg.radius
        t = torch.linspace(-r, r, n)
        density = np.empty((n, n, n), np.float32)
        batch = 196608 // (n * n)
        for i in range(0, n, batch):
            q = torch.stack(torch.meshgrid(t[i:i + batch], t, t, indexing="ij"), dim=-1)
            result = model.renderer.query_triplane(model.decoder, q.to(device), code)
            density[i:i + batch] = result["density_act"][..., 0].cpu().numpy()
    if not np.isfinite(density).all():
        raise ValueError("Invalid density field")
    # Outside the sampled field is empty. The one-cell border closes boundary crossings.
    v, faces, _, _ = marching_cubes(np.pad(np.minimum(density, 1e4), 1), level=25,
                                    allow_degenerate=False)
    # TripoSR's camera looks along -X. Convert to slicer front (-Y), preserving +Z up.
    obj = trimesh.Trimesh(np.stack([v[:, 1], -v[:, 0], v[:, 2]], axis=-1), faces)
    shells = obj.split(only_watertight=False)
    if not shells:
        raise ValueError("No surface extracted")
    obj = max(shells, key=lambda m: abs(m.volume))
    if obj.volume < 0:
        obj.invert()
    if not obj.is_volume:
        raise ValueError("The surface is not a closed volume")
    obj.apply_translation([-obj.bounds.mean(axis=0)[0], -obj.bounds.mean(axis=0)[1], -obj.bounds[0, 2]])
    obj.apply_scale(fit / obj.extents.max())
    data = obj.export(file_type="stl")
    # Verify the actual float32 STL vertices, including coincident edges after rounding.
    from io import BytesIO
    check = trimesh.load_mesh(BytesIO(data), file_type="stl")
    if not check.is_volume or not math.isclose(check.extents.max(), fit, rel_tol=1e-5):
        raise ValueError("Invalid STL after serialization")
    return data


def main():
    home, source, output = map(Path, sys.argv[1:4])
    fit = float(sys.argv[4])
    if not all(p.is_absolute() for p in (home, source, output)) or not 0 < fit <= 100_000:
        raise ValueError("Invalid reconstruction parameters")
    if not sys.flags.isolated or not sys.flags.no_site:
        raise ValueError("Isolated Python (-IS) required")
    os.environ.update(HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1", HF_HUB_DISABLE_TELEMETRY="1",
                      PYTORCH_ENABLE_MPS_FALLBACK="1", TORCH_FORCE_WEIGHTS_ONLY_LOAD="1")
    os.chdir(home)  # The pinned tokenizer reads tripo/dino.json relative to its installation.
    sys.path.extend([str(home / "ai"), str(home / "TripoSR-main")])
    image = prepare(source)
    verify_model(home)
    data = infer(image, home, fit)
    with output.open("xb") as stream:
        stream.write(data)


if __name__ == "__main__":
    main()
