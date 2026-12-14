"""Resolve and audit the deployed arm64 Mach-O closure inside a staging bundle."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import plistlib
from pathlib import Path
import re
import shutil
import subprocess


def load_commands(path):
    result = subprocess.run(["otool", "-arch", "arm64", "-l", path],
                            check=True, capture_output=True, text=True)
    if "LC_SEGMENT_64" not in result.stdout:
        raise ValueError(f"Missing arm64 slice in {path}")
    pattern = r"^\s*cmd (LC_\w+)\n\s*cmdsize \d+\n\s*(?:name|path) (.*?) \(offset \d+\)"
    return re.findall(pattern, result.stdout, re.MULTILINE)


def binaries(contents):
    magic = {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"}
    for file in contents.rglob("*"):
        if file.is_symlink():
            if not file.resolve().is_relative_to(contents) or not file.exists():
                raise ValueError(f"Broken or external symlink: {file}")
            continue
        if not file.is_file() or not (os.access(file, os.X_OK) or
                                      file.suffix in {".dylib", ".so"} or
                                      file.parent.parent.name == "Versions"):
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
            for commands in pool.map(load_commands, sorted(pending)):
                for kind, ref in commands:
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


def audit(contents, file, repair):
    frameworks = contents / "Frameworks"
    edits = []
    for kind, ref in load_commands(file):
        if kind == "LC_RPATH":
            if not ref.startswith(("@loader_path", "@executable_path", "/usr/lib", "/System/")):
                edits.extend(["-delete_rpath", ref])
            continue
        if "DYLIB" not in kind:
            continue
        if ref.startswith(("/usr/lib/", "/System/Library/")):
            continue
        if kind == "LC_ID_DYLIB":
            if ref.startswith("/"):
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
        if ref.startswith(("/", "@rpath/")):
            new = "@loader_path/" + os.path.relpath(target, file.parent)
            edits.extend(["-change", ref, new])
    if edits:
        if not repair:
            raise ValueError(f"Non-portable load commands in {file}: {edits}")
        file.chmod(file.stat().st_mode | 0o200)
        subprocess.run(["install_name_tool", *edits, file], check=True)
        audit(contents, file, False)


def verify_metadata(contents, repair):
    path = contents / "Info.plist"
    info = plistlib.loads(path.read_bytes())
    minimum = subprocess.check_output(
        ["xcrun", "vtool", "-arch", "arm64", "-show-build", contents / "MacOS/OWzxSlicer"],
        text=True)
    target = re.search(r"minos\s+([0-9.]+)", minimum)
    if not target:
        raise ValueError("Cannot determine the deployment target of OWzxSlicer")
    if repair:
        info["LSMinimumSystemVersion"] = target.group(1)
        path.chmod(path.stat().st_mode | 0o200)
        path.write_bytes(plistlib.dumps(info))
        info = plistlib.loads(path.read_bytes())
    if info.get("LSMinimumSystemVersion") != target.group(1):
        raise ValueError("Bundle and executable deployment targets differ")
    version = info.get("CFBundleShortVersionString", "")
    if not re.fullmatch(r"[0-9]+[.][0-9]+[.][0-9]+", version) or info.get("CFBundleVersion") != version:
        raise ValueError("Invalid macOS bundle version")
    formats = [ext for entry in info.get("CFBundleDocumentTypes", [])
               if entry.get("CFBundleTypeRole") == "Viewer"
               for ext in entry.get("CFBundleTypeExtensions", [])]
    if sorted(formats) != ["3mf", "gcode", "obj", "step", "stl", "stp"]:
        raise ValueError(f"Invalid document associations: {formats}")
    print(f"Verified version {version}, macOS {target.group(1)} and extensions {formats}")


def verify_installation(image, root):
    """Install from a mounted image and exercise both serializers in a fresh home."""
    root.mkdir(parents=True, exist_ok=False)
    mount, jobs, home, temp, logs = (root / name for name in ("mount", "jobs", "home", "tmp", "logs"))
    for folder in (mount, jobs, home, temp, logs, root / "Applications"):
        folder.mkdir()
    app = root / "Applications/OWzxSlicer.app"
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
    verify_metadata(contents, False)
    if {p.name for p in (contents / "MacOS").iterdir()} != {"OWzxSlicer", "owzx-cli"}:
        raise ValueError("Unexpected payload in Contents/MacOS")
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
    paths = list(jobs.glob("*.gcode"))
    if len(paths) != 1 or not project.stat().st_size:
        raise ValueError("Expected one saved project and one sliced file")
    data = paths[0].read_text(encoding="utf-8")
    if not (re.search(r"^; total layer number: [1-9]", data, re.M)
            and re.search(r"^; filament used \[mm\] = [1-9]", data, re.M)
            and re.search(r"^G1 X.* Y.* E[0-9]", data, re.M)):
        raise ValueError("Installed CLI did not generate printable layers")
    subprocess.run(verify_signature, check=True)
    print(f"Verified isolated installation, project round trip and {paths[0].stat().st_size} bytes of G-code")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path, help="Application bundle, or DMG with --install-to")
    parser.add_argument("--install-to", type=Path, help="New isolated test directory for DMG validation")
    parser.add_argument("--repair", action="store_true", help="Relocate staged libraries before signing")
    parser.add_argument("--qt-libs", type=Path)
    args = parser.parse_args()
    if args.install_to:
        if args.repair or args.qt_libs or args.app.suffix != ".dmg":
            parser.error("--install-to expects a disk image without deployment options")
        verify_installation(args.app.resolve(), args.install_to.resolve())
        return
    contents = args.app.resolve() / "Contents"
    for name in ("OWzxSlicer", "owzx-cli"):
        if not os.access(contents / "MacOS" / name, os.X_OK):
            raise ValueError(f"Missing executable {name}")
    verify_metadata(contents, args.repair)
    if args.repair and args.qt_libs:
        populate(contents, args.qt_libs)
    files = list(binaries(contents))
    if len(files) < 2:
        raise ValueError("No bundled libraries found")
    with ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(lambda f: audit(contents, f, args.repair), files))
    print(f"Verified {len(files)} arm64 Mach-O files in {contents.parent}")


if __name__ == "__main__":
    main()
