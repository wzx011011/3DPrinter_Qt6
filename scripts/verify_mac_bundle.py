"""Resolve and audit the deployed arm64 Mach-O closure inside a staging bundle."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import plistlib
from pathlib import Path
import re
import shutil
import subprocess

try:
    from mac_runtime import stage_compatible
    from verify_installed_gcode import verify_installed_gcode_dir
except ImportError:
    from scripts.mac_runtime import stage_compatible
    from scripts.verify_installed_gcode import verify_installed_gcode_dir


def read_macho(path):
    result = subprocess.run(["otool", "-arch", "arm64", "-l", path],
                            check=True, capture_output=True, text=True)
    if "LC_SEGMENT_64" not in result.stdout:
        raise ValueError(f"Missing arm64 slice in {path}")
    return result.stdout


def load_commands(output):
    pattern = r"^\s*cmd (LC_\w+)\n\s*cmdsize \d+\n\s*(?:name|path) (.*?) \(offset \d+\)"
    return re.findall(pattern, output, re.MULTILINE)


def version_tuple(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", value):
        raise ValueError(f"Invalid macOS minimum {value!r}")
    parts = tuple(map(int, value.split(".")))
    return parts + (0,) * (3 - len(parts))


def deployment_target(output):
    blocks = re.split(r"(?m)^[ \t]*cmd[ \t]+", output)[1:]
    targets = [block for block in blocks if block.startswith(("LC_BUILD_VERSION", "LC_VERSION_MIN_"))]
    if len(targets) != 1:
        raise ValueError(f"Expected one deployment command, found {len(targets)}")
    block = targets[0]
    kind = block.split()[0]

    def field(name):
        values = re.findall(rf"(?m)^[ \t]*{name}[ \t]+(.+)$", block)
        if len(values) != 1:
            raise ValueError(f"Invalid {kind} {name}: {values}")
        return values[0].strip()

    if kind == "LC_BUILD_VERSION":
        value = field("minos")
        platform = field("platform")
        if platform.upper() not in {"1", "MACOS"}:
            raise ValueError(f"Unexpected platform {platform}, minos {value}")
    elif kind == "LC_VERSION_MIN_MACOSX":
        value = field("version")
    else:
        raise ValueError(f"Unexpected {kind}, version {field('version')}")
    version_tuple(value)
    return value


def binaries(contents, *, exhaustive=False):
    magic = {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"}
    for file in contents.rglob("*"):
        if file.is_symlink():
            if not file.resolve().is_relative_to(contents) or not file.exists():
                raise ValueError(f"Broken or external symlink: {file}")
            continue
        if not file.is_file():
            continue
        if not (exhaustive or os.access(file, os.X_OK) or file.suffix in {".dylib", ".so"}
                or file.parent.parent.name == "Versions"):
            continue
        with file.open("rb") as stream:
            if stream.read(4) in magic:
                yield file


def populate(contents, library_dir):
    # macdeployqt can leave indirect @rpath imports of QML plug-ins unresolved
    # on split Homebrew Qt installations. Follow the actual load graph.
    frameworks = contents / "Frameworks"
    visited = set()
    while True:
        pending = set(binaries(contents)) - visited
        if not pending:
            break
        visited.update(pending)
        with ThreadPoolExecutor(max_workers=4) as pool:
            for commands in pool.map(read_macho, sorted(pending)):
                for kind, ref in load_commands(commands):
                    if ("DYLIB" not in kind or kind == "LC_ID_DYLIB" or
                            ref.startswith(("/System/", "/usr/lib/", "@loader_path/", "@executable_path/"))):
                        continue
                    source = Path(ref.replace("@rpath/", str(library_dir) + "/", 1))
                    if ".framework/" in ref:
                        bundle = next(p for p in source.parents if p.suffix == ".framework")
                        if not (frameworks / bundle.name).exists():
                            print(f"Deploy {bundle.name}")
                            shutil.copytree(bundle, frameworks / bundle.name, symlinks=True,
                                            ignore=shutil.ignore_patterns("Headers", "Modules", "_CodeSignature"))
                    elif not (frameworks / source.name).exists():
                        print(f"Deploy {source.name}")
                        shutil.copy2(source, frameworks / source.name)


def audit(contents, file, repair, output):
    frameworks = contents / "Frameworks"
    edits = []
    for kind, ref in load_commands(output):
        if kind == "LC_RPATH":
            if not ref.startswith(("@loader_path", "@executable_path", "/usr/lib", "/System/")):
                edits.extend(["-delete_rpath", ref])
            continue
        if "DYLIB" not in kind:
            continue
        if ref.startswith(("/usr/lib/", "/System/Library/")):
            continue
        if kind == "LC_ID_DYLIB":
            if ref.startswith(("/", "@@HOMEBREW_")):
                edits.extend(["-id", "@rpath/" + file.name])
            continue

        if ref.startswith("@loader_path/"):
            target = file.parent / ref.removeprefix("@loader_path/")
        elif ref.startswith("@executable_path/"):
            target = contents / "MacOS" / ref.removeprefix("@executable_path/")
        elif ref.startswith("@rpath/"):
            target = frameworks / ref.removeprefix("@rpath/")
        elif ".framework/" in ref:
            target = frameworks / re.search(r"([^/]+\.framework/.*)$", ref).group(1)
        else:
            target = frameworks / Path(ref).name
        if not target.is_file() or not target.resolve().is_relative_to(contents):
            raise ValueError(f"Unresolved dependency in {file}: {ref}")
        # Resolve @rpath explicitly, including for the CLI and QML plug-ins
        # where the host application may have a different search path.
        if ref.startswith(("/", "@rpath/", "@@HOMEBREW_")):
            new = "@loader_path/" + os.path.relpath(target, file.parent)
            edits.extend(["-change", ref, new])
    if edits:
        if not repair:
            raise ValueError(f"Non-portable load commands in {file}: {edits}")
        file.chmod(file.stat().st_mode | 0o200)
        subprocess.run(["install_name_tool", *edits, file], check=True)
        audit(contents, file, False, read_macho(file))


def verify_metadata(contents, repair, target):
    path = contents / "Info.plist"
    info = plistlib.loads(path.read_bytes())
    if repair:
        info["LSMinimumSystemVersion"] = target
        path.chmod(path.stat().st_mode | 0o200)
        path.write_bytes(plistlib.dumps(info))
        info = plistlib.loads(path.read_bytes())
    if version_tuple(info.get("LSMinimumSystemVersion")) != version_tuple(target):
        raise ValueError("Bundle and executable deployment targets differ")
    version = info.get("CFBundleShortVersionString", "")
    if not re.fullmatch(r"[0-9]+[.][0-9]+[.][0-9]+", version) or info.get("CFBundleVersion") != version:
        raise ValueError("Invalid macOS bundle version")
    formats = [ext for entry in info.get("CFBundleDocumentTypes", [])
               if entry.get("CFBundleTypeRole") == "Viewer"
               for ext in entry.get("CFBundleTypeExtensions", [])]
    if sorted(formats) != ["3mf", "gcode", "obj", "step", "stl", "stp"]:
        raise ValueError(f"Invalid document associations: {formats}")
    print(f"Verified version {version}, macOS {target} and extensions {formats}")


def verify_cad_scripts(contents):
    """The Three.js AI CAD engine must work zero-setup out of the box."""
    cad = contents / "Resources/scripts/cad"
    required = [
        "run_build123d_sandbox.py",
        "run_threejs_sandbox.mjs",
        "node_modules/three/build/three.module.js",
        "node_modules/manifold-3d/manifold.js",
        "node_modules/manifold-3d/manifold.wasm",
    ]
    for rel in required:
        if not (cad / rel).is_file():
            raise ValueError(f"Missing CAD sandbox runtime file: Resources/scripts/cad/{rel}")
    print(f"Verified CAD sandbox runtime files in {cad}")


def verify_bundle(contents, repair=False, qt_libs=None, runtime_cache=None):
    for name in ("OWzxSlicer", "owzx-cli"):
        if not os.access(contents / "MacOS" / name, os.X_OK):
            raise ValueError(f"Missing executable {name}")
    if repair and qt_libs:
        populate(contents, qt_libs)
    main = contents / "MacOS/OWzxSlicer"
    if repair and runtime_cache:
        def minimum_version(commands):
            return version_tuple(deployment_target(commands))

        stage_compatible(contents / "Frameworks", runtime_cache,
                         minimum_version(read_macho(main)), read_macho, minimum_version)
    files = sorted(binaries(contents, exhaustive=not repair))
    if len(files) < 2 or main not in files:
        raise ValueError("Missing main Mach-O or bundled libraries")

    def inspect(file):
        try:
            output = read_macho(file)
        except (ValueError, subprocess.CalledProcessError) as error:
            return None, [str(error)]
        errors = []
        target = None
        if not repair or file == main:
            try:
                target = deployment_target(output)
            except ValueError as error:
                errors.append(str(error))
        try:
            audit(contents, file, repair, output)
        except ValueError as error:
            errors.append(str(error))
        return target, errors

    with ThreadPoolExecutor(max_workers=4) as pool:
        results = dict(zip(files, pool.map(inspect, files)))
    minimum = results[main][0]
    failures = []
    for file, (target, errors) in results.items():
        if minimum and target and version_tuple(target) > version_tuple(minimum):
            errors.append(f"macOS {target} exceeds OWzxSlicer {minimum}")
        if errors:
            failures.append(f"{file}: " + ", ".join(errors))
    if failures:
        raise ValueError("arm64 audit failed:\n" + "\n".join(failures))
    verify_metadata(contents, repair, minimum)
    verify_cad_scripts(contents)
    print(f"Verified {len(files)} arm64 Mach-O files in {contents.parent}")


def verify_installation(image, root):
    """Install from a mounted image and exercise both serializers in a fresh home."""
    root.mkdir(parents=True, exist_ok=False)
    mount, jobs, home, temp, logs = (root / name for name in ("mount", "jobs", "home", "tmp", "logs"))
    for folder in (mount, jobs, home, temp, logs, root / "Applications"):
        folder.mkdir()
    app = root / "Applications/EmberSlice.app"
    subprocess.run(["hdiutil", "attach", "-readonly", "-noautoopen", "-nobrowse",
                    "-mountpoint", mount, image], check=True)
    try:
        if (mount / "Applications").readlink() != Path("/Applications"):
            raise ValueError("Invalid Applications link in disk image")
        subprocess.run(["ditto", mount / app.name, app], check=True)
    finally:
        subprocess.run(["hdiutil", "detach", mount], check=True)
    verify_signature = ["codesign", "--verify", "--deep", "--strict", app]
    subprocess.run(verify_signature, check=True)
    contents = app / "Contents"
    verify_bundle(contents)
    if {p.name for p in (contents / "MacOS").iterdir()} != {"OWzxSlicer", "owzx-cli"}:
        raise ValueError("Unexpected payload in Contents/MacOS")
    samples = contents / "Resources/handy_models"
    pinned = Path(__file__).resolve().parents[1] / "third_party/OrcaSlicer/resources/handy_models"
    for sample in pinned.iterdir():
        if sample.is_file() and not sample.name.startswith("."):
            packaged = samples / sample.name
            if not packaged.is_file() or packaged.read_bytes() != sample.read_bytes():
                raise ValueError(f"Missing or changed handy model: {sample.name}")
    fixture = Path(__file__).resolve().parents[1] / "tests/test_models/Block20XY.stl"
    model = jobs / "input.stl"
    shutil.copyfile(fixture, model)
    project = jobs / "sample.3mf"
    cli = contents / "MacOS/owzx-cli"
    env = {"HOME": str(home), "CFFIXED_USER_HOME": str(home), "TMPDIR": str(temp) + "/",
           "PATH": "/usr/bin:/bin", "LANG": "en_US.UTF-8"}
    for name, command in (("create", ["--load", model, "--arrange", "--export-3mf", project]),
                          ("reopen", ["--load", project, "--slice"])):
        with (logs / (name + ".log")).open("wb") as log:
            subprocess.run([cli, *command, "--output-dir", jobs], env=env, cwd=jobs, stdout=log,
                           stderr=subprocess.STDOUT, check=True, timeout=180)
    if not project.is_file() or not project.stat().st_size:
        raise ValueError("Expected one saved project")
    gcode = verify_installed_gcode_dir(jobs)
    subprocess.run(verify_signature, check=True)
    print(f"Verified isolated installation, project round trip and {gcode.stat().st_size} bytes of G-code")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path, help="Application bundle, or DMG with --install-to")
    parser.add_argument("--install-to", type=Path, help="New isolated test directory for DMG validation")
    parser.add_argument("--repair", action="store_true", help="Relocate staged libraries before signing")
    parser.add_argument("--qt-libs", type=Path)
    parser.add_argument("--runtime-cache", type=Path, help="Verified Homebrew bottles for staged deployment")
    args = parser.parse_args()
    if args.runtime_cache and not args.repair:
        parser.error("--runtime-cache requires --repair")
    if args.install_to:
        if args.repair or args.qt_libs or args.app.suffix != ".dmg":
            parser.error("--install-to expects a disk image without deployment options")
        verify_installation(args.app.resolve(), args.install_to.resolve())
        return
    verify_bundle(args.app.resolve() / "Contents", args.repair, args.qt_libs, args.runtime_cache)


if __name__ == "__main__":
    main()
