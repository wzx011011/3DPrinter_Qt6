"""Select compatible Homebrew arm64 libraries in an unsigned staging bundle only."""

import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
from tempfile import TemporaryDirectory

# Public Homebrew/core OCI index, sh.brew.bottle.digest for arm64_tahoe.
# Match the exact keg (including revision), never a rolling formula version.
BOTTLES = {
    "opencv/5.1.0": "3ce8326191d1c3aeeb03d36d61a42257f1c8df273445f7de4d6132ad8b6538d6",
    "openexr/3.5.3_1": "aaa393713c18c01cd3aad38ec469026c279bf22e255413b816f227167db1abf0",
    "libomp/23.1.5": "166d601c6e9629e404ac0301b498bdb02e418619e1697c6e98efe9c9a6f18f0c",
    "harfbuzz/15.1.0": "dc5fa4caeb130a4c1ef318533049b3c86b49dd5a7c9639a50a658c518cea8d1d",
    "freetype/2.15.0": "75125d33e1fa0ea106b138e0458aba3054abd86ad7fbadd86ee4ed81fc8a2174",
    "svt-av1/4.3.0": "8e980b08d0073e24fcd7ce255745020719396cc96f6ce83dee146722e210a5e2",
}


def bottle(keg, cache):
    digest = BOTTLES[keg]
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / (digest + ".tar.gz")
    if archive.is_file() and hashlib.sha256(archive.read_bytes()).hexdigest() == digest:
        return archive

    with TemporaryDirectory(dir=cache) as tmp:
        path = Path(tmp) / "download"
        url = f"https://ghcr.io/v2/homebrew/core/{keg.split('/')[0]}/blobs/sha256:{digest}"
        subprocess.run(["curl", "-q", "-fsSL", "--proto", "=https", "--retry", "3", "--retry-all-errors",
                        "--max-time", "240", "-H", "Authorization: Bearer QQ==",
                        "-o", path, url], check=True)
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Invalid Homebrew bottle SHA-256 for {keg}: {path}")
        path.replace(archive)
    return archive


def uuid(output):
    match = re.search(r"(?m)^\s*uuid\s+([0-9A-Fa-f-]{36})$", output)
    if not match:
        raise ValueError("Missing Mach-O UUID")
    return match[1]


def exports(path):
    return set(subprocess.check_output(["nm", "-arch", "arm64", "-gjU", path],
                                       text=True).splitlines())


def stage_compatible(frameworks, cache, minimum, inspect, target):
    """Only replace libraries that exceed the app minimum and match a known build."""
    replacements = {}
    pending = {}
    for path in frameworks.glob("*.dylib"):
        if path.is_symlink():
            continue
        commands = inspect(path)
        if target(commands) > minimum:
            pending[path.name] = uuid(commands)
    if not pending:
        return replacements
    cellar = Path(subprocess.check_output(["brew", "--cellar"], text=True).strip())
    for keg in BOTTLES:
        names = [name for name, original in pending.items()
                 if (cellar / keg / "lib" / name).is_file()
                 and uuid(inspect(cellar / keg / "lib" / name)) == original]
        if not names:
            continue
        with tarfile.open(bottle(keg, cache)) as archive, TemporaryDirectory(dir=cache) as tmp:
            for name in names:
                # Read only the requested library, following links inside the
                # verified tar stream without extracting archive paths to disk.
                candidate = Path(tmp) / name
                with archive.extractfile(f"{keg}/lib/{name}") as src, candidate.open("wb") as dst:
                    shutil.copyfileobj(src, dst)
                staged = frameworks / name
                if target(inspect(candidate)) > minimum or exports(staged) != exports(candidate):
                    raise ValueError(f"Incompatible arm64 runtime for {name} from {keg}")
                print(f"Deploy {keg} arm64_tahoe {name}")
                candidate.replace(staged)
                replacements[staged] = keg
                del pending[name]
    if pending:
        raise ValueError(f"No matching compatible bottles for {sorted(pending)}")
    return replacements
