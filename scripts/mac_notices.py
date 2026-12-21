"""Collect notices for the actual Apple Silicon deployment before signing."""

from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


ROOT = Path(__file__).resolve().parents[1]
NOTICE = re.compile(r"(?:licen[cs]e|copying|copyright|notice|occt_lgpl_exception|patents)", re.I)
CAD = Path("scripts/cad/node_modules")
HEADER_PACKAGES = ("cereal", "cgal", "eigen", "nlohmann-json")


def arm64_ids(paths):
    """install_name_tool and codesign preserve LC_UUID. File names can change."""
    ids = {}
    for start in range(0, len(paths), 64):
        raw = subprocess.check_output(["dwarfdump", "--uuid", *paths[start:start+64]], text=True)
        for uid, name in re.findall(r"^UUID: (\S+) \(arm64\) (.+)$", raw, re.M):
            ids[Path(name)] = uid
    return ids


def runtime_sources(contents, files, replacements, cellar):
    # Match the packaged architecture, including Qt helpers, plug-ins and QML.
    originals = []
    for folder, _, names in os.walk(cellar):
        for name in names:
            if (name.endswith(".dylib") or name == "QtWebEngineProcess"
                    or (folder.endswith(".framework/Versions/A") and name.startswith("Qt") and "." not in name)):
                path = Path(folder) / name
                if not path.is_symlink() and path.is_file():
                    originals.append(path)
    owners = defaultdict(set)
    for path, uid in arm64_ids(originals).items():
        owners[uid].add("/".join(path.relative_to(cellar).parts[:2]))
    deployed = [p for p in files if p.parent != contents / "MacOS"]
    ids = arm64_ids(deployed)
    sources = {}
    for path in deployed:
        uid = ids[path]
        if path in replacements:
            # stage_compatible verified the pinned bottle and its export table.
            keg = replacements[path]
        else:
            if len(owners[uid]) != 1:
                raise ValueError(f"Cannot identify a unique Homebrew source for {path} ({uid})")
            keg, = owners[uid]
        sources[str(path.relative_to(contents))] = {"uuid": uid, "keg": keg}
    return sources


def copy_notices(source, dest):
    for report in (source / "share/qt/sbom").glob("*.spdx"):
        dest.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(report, dest / report.name)
    for folder in [source, *(source / "share/doc").glob("*")]:
        if not folder.is_dir():
            continue
        for file in folder.iterdir():
            if file.is_file() and NOTICE.match(file.name):
                target = dest / file.relative_to(source)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(file, target)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def collect(contents, files, replacements, bottles):
    resources = contents / "Resources"
    dest = resources / "Notices"
    dest.mkdir()
    cellar = Path(subprocess.check_output(["brew", "--cellar"], text=True).strip())
    binaries = runtime_sources(contents, files, replacements, cellar)
    kegs = {entry["keg"] for entry in binaries.values()}
    for name in HEADER_PACKAGES:
        prefix = Path(subprocess.check_output(["brew", "--prefix", name], text=True).strip())
        kegs.add(str(prefix.resolve(strict=True).relative_to(cellar)))
    components = {}
    for name in sorted(kegs):
        keg = cellar / name
        data = json.loads((keg / "sbom.spdx.json").read_bytes())["packages"][0]
        if data["name"] != keg.parent.name:
            raise ValueError(f"Unexpected source metadata for {name}")
        components[name] = {k: data[k] for k in (
            "name", "versionInfo", "licenseConcluded", "downloadLocation", "checksums")}
        if name in replacements.values():
            components[name]["arm64_tahoe_bottle_sha256"] = bottles[name]
        copy_notices(keg, dest / "Homebrew" / name)

    upstream = ROOT / "third_party/OrcaSlicer"
    paths = subprocess.run(["git", "-C", upstream, "ls-files", "-z", "deps_src"],
                           check=True, stdout=subprocess.PIPE).stdout
    for rel in os.fsdecode(paths).split("\0"):
        path = upstream / rel
        if path.is_file() and NOTICE.match(path.name):
            target = dest / "OrcaSlicer" / path.relative_to(upstream)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
    shutil.copyfile(ROOT / "vendor/meshoptimizer/LICENSE.md", dest / "meshoptimizer.md")
    shutil.copyfile(ROOT / "resources/licenses/HarmonyOS-Sans.txt", dest / "HarmonyOS-Sans.txt")
    shutil.copyfile(ROOT / "resources/licenses/FreeType.txt", dest / "FreeType.txt")
    shutil.copyfile(ROOT / "resources/licenses/THIRD-PARTY.md", dest / "README.md")
    node = {}
    for package in ("three", "manifold-3d"):
        folder = resources / CAD / package
        info = json.loads((folder / "package.json").read_bytes())
        node[package] = {"version": info["version"], "license": info["license"],
                         "license_sha256": digest(folder / "LICENSE")}

    manifest = {"homebrew": components, "binaries": binaries, "npm": node,
                "texts": {str(p.relative_to(dest)): digest(p)
                          for p in dest.rglob("*") if p.is_file()}}
    (dest / "components.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")


def verify(contents, files):
    resources = contents / "Resources"
    dest = resources / "Notices"
    index = json.loads((dest / "components.json").read_bytes())
    if not index["homebrew"] or not index["texts"]:
        raise ValueError("Empty third-party notices")
    for rel, src in (("README.md", "resources/licenses/THIRD-PARTY.md"),
                     ("HarmonyOS-Sans.txt", "resources/licenses/HarmonyOS-Sans.txt"),
                     ("FreeType.txt", "resources/licenses/FreeType.txt"),
                     ("meshoptimizer.md", "vendor/meshoptimizer/LICENSE.md")):
        if index["texts"][rel] != digest(ROOT / src):
            raise ValueError(f"Notice differs from source: {rel}")
    actual = {str(p.relative_to(dest)): digest(p) for p in dest.rglob("*")
              if p.is_file() and p != dest / "components.json"}
    if actual != index["texts"]:
        raise ValueError("Missing or changed third-party license files")
    for package in ("three", "manifold-3d"):
        folder = resources / CAD / package
        data = json.loads((folder / "package.json").read_bytes())
        license_file = folder / "LICENSE"
        if (not license_file.stat().st_size or data["name"] != package
                or index["npm"][package] != {"version": data["version"], "license": data["license"],
                                             "license_sha256": digest(license_file)}):
            raise ValueError(f"Missing or changed license metadata for {package}")
    deployed = [p for p in files if p.parent != contents / "MacOS"]
    ids = arm64_ids(deployed)
    if len(deployed) != len(index["binaries"]):
        raise ValueError("Incomplete runtime license inventory")
    for path in deployed:
        item = index["binaries"][str(path.relative_to(contents))]
        if item["keg"] not in index["homebrew"] or item["uuid"] != ids[path]:
            raise ValueError(f"Incorrect runtime license mapping for {path}")
    print(f"Verified {len(actual)} notices and {len(deployed)} runtime binaries")
