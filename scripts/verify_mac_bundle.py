"""Resolve and audit the deployed arm64 Mach-O closure inside a staging bundle."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
import plistlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import uuid

try:
    import mac_notices
    from mac_runtime import BOTTLES, stage_compatible
    from verify_installed_gcode import verify_installed_gcode_dir
except ImportError:
    from scripts import mac_notices
    from scripts.mac_runtime import BOTTLES, stage_compatible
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
    # macOS may expose the staging parent through /var -> /private/var.
    # Keep the caller's paths for signing, canonicalize both sides for containment.
    root = contents.resolve(strict=True)
    for file in contents.rglob("*"):
        if file.is_symlink():
            if not file.resolve().is_relative_to(root) or not file.exists():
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
    root = contents.resolve(strict=True)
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
        if not target.is_file() or not target.resolve().is_relative_to(root):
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


def verify_color_data(contents):
    """Check the actual deployed files. No links to a development checkout."""
    root = Path(__file__).resolve().parents[1]
    resources = contents / "Resources"
    mixing = resources / "filament_mixing"
    if resources.is_symlink() or mixing.is_symlink():
        raise ValueError("External colour resource directory")
    sources = {
        resources / "LICENSE": root / "LICENSE",
        mixing / "standard_color_recipes.json":
            root / "third_party/OrcaSlicer/resources/filament_mixing/standard_color_recipes.json",
    }
    for name in ("base_color_spectra.json", "cie_d65_1931_2deg.csv", "SOURCES.md"):
        sources[mixing / name] = root / "resources/filament_mixing" / name
    for deployed, source in sources.items():
        if (deployed.is_symlink() or not deployed.is_file() or not deployed.stat().st_size
                or deployed.read_bytes() != source.read_bytes()):
            raise ValueError(f"Missing, linked or changed colour resource: {deployed.name}")
    print(f"Verified offline colour data in {mixing}")


def verify_cad_scripts(contents):
    """Ship all entry points. Only Three.js bundles its model dependencies."""
    cad = contents / "Resources/scripts/cad"
    required = [
        "run_build123d_sandbox.py",
        "run_threejs_sandbox.mjs",
        "vibe_reconstruct.py",
        "setup_vibe_reconstruction.py",
        "triposr-requirements.txt",
        "node_modules/three/build/three.module.js",
        "node_modules/manifold-3d/manifold.js",
        "node_modules/manifold-3d/manifold.wasm",
    ]
    repo_cad = Path(__file__).resolve().parent / "cad"
    for rel in required:
        deployed = cad / rel
        if deployed.is_symlink() or not deployed.is_file() or not deployed.stat().st_size:
            raise ValueError(f"Missing, linked or empty CAD sandbox runtime file: Resources/scripts/cad/{rel}")
        if "/" not in rel and (repo_cad / rel).is_file() and deployed.read_bytes() != (repo_cad / rel).read_bytes():
            raise ValueError(f"CAD sandbox runtime script differs from source: Resources/scripts/cad/{rel}")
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

        replacements = stage_compatible(contents / "Frameworks", runtime_cache,
                                        minimum_version(read_macho(main)), read_macho, minimum_version)
    files = sorted(binaries(contents, exhaustive=not repair))
    if main not in files or contents / "MacOS/owzx-cli" not in files:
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
    verify_color_data(contents)
    if repair and runtime_cache:
        mac_notices.collect(contents, files, replacements, BOTTLES)
    if not repair or runtime_cache:
        mac_notices.verify(contents, files)
    print(f"Verified {len(files)} arm64 Mach-O files in {contents.parent}")
    return files


def apple_tool(command, operation):
    # Never propagate subprocess diagnostics or argv containing identity/profile
    # selectors, account information, or the account's submission history.
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"{operation} failed (exit {result.returncode})")
    return result


def expected_team():
    team = os.environ.get("APPLE_TEAM_ID", "")
    if not re.fullmatch(r"[A-Z0-9]{10}", team):
        raise ValueError("Set APPLE_TEAM_ID to the expected 10-character Team ID")
    return team


def release_credentials():
    identity = os.environ.get("APPLE_SIGNING_IDENTITY", "")
    if not identity.strip() or identity.strip() == "-":
        raise ValueError("Release requires APPLE_SIGNING_IDENTITY (Developer ID Application)")
    team = expected_team()
    profile = os.environ.get("APPLE_NOTARY_PROFILE", "")
    if not profile.strip() or profile.startswith("-"):
        raise ValueError("Release requires APPLE_NOTARY_PROFILE (existing Keychain profile)")
    listing = apple_tool(["security", "find-identity", "-v", "-p", "codesigning"],
                         "Signing identity lookup").stdout
    pattern = rf'^\s*\d+\)\s+([0-9a-fA-F]{{40}})\s+"(Developer ID Application: .+ \({team}\))"\s*$'
    matches = {digest for digest, name in re.findall(pattern, listing, re.MULTILINE)
               if identity == name or identity.upper() == digest.upper()}
    if len(matches) != 1:
        raise ValueError("Expected one valid Developer ID Application identity for APPLE_TEAM_ID")
    return matches.pop(), profile


def preflight():
    _, profile = release_credentials()
    for tool in ("notarytool", "stapler"):
        apple_tool(["xcrun", "--find", tool], f"Locate {tool}")
    if not shutil.which("spctl"):
        raise ValueError("spctl is required for Gatekeeper assessment")
    apple_tool(["xcrun", "notarytool", "history", "--keychain-profile", profile,
                "--output-format", "json"], "Notary Keychain profile authentication")
    print("Developer ID and notary preflight passed")


def signing_targets(app, files):
    """Replace each bundle's main executable with its enclosing signing unit."""
    targets = set(files)
    containers = {parent for file in files for parent in file.relative_to(app).parents
                  if parent.suffix in {".app", ".appex", ".xpc", ".plugin", ".bundle", ".framework"}}
    for container in [app, *(app / rel for rel in containers)]:
        if container.suffix == ".framework":
            versions = container / "Versions"
            if versions.is_dir():
                for version in versions.iterdir():
                    if version.is_dir() and not version.is_symlink():
                        targets.remove(version / container.stem)
                        targets.add(version)
            else:
                targets.remove(container / container.stem)
                targets.add(container)
        else:
            info = container / "Contents/Info.plist"
            if container != app and not info.is_file():
                continue  # Resource-only directory, e.g. a QML module.
            executable = plistlib.loads(info.read_bytes())["CFBundleExecutable"]
            targets.remove(container / "Contents/MacOS" / executable)
            targets.add(container)
    return sorted(targets, key=lambda p: (-len(p.parts), str(p)))


def sign_app(app, files, mode):
    options = ["--sign", "-", "--timestamp=none"]
    if mode == "release":
        identity, _ = release_credentials()
        options = ["--sign", identity, "--options", "runtime", "--timestamp"]
    for target in signing_targets(app, files):
        apple_tool(["codesign", "--force", *options, target], f"Signing {target.name}")


def verify_signature(path, mode, *, deep=False):
    command = ["codesign", "--verify", "--strict"]
    if deep:
        command.append("--deep")
    if mode == "release":
        # Developer ID intermediate and Application leaf, pinned to our team.
        requirement = ('anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists '
                       'and certificate leaf[field.1.2.840.113635.100.6.1.13] exists '
                       f'and certificate leaf[subject.OU] = "{expected_team()}"')
        command.extend(["-R", "=" + requirement])
    apple_tool([*command, path], f"Signature verification for {path.name}")
    details = apple_tool(["codesign", "--display", "--verbose=4", path],
                         f"Signature details for {path.name}").stderr.splitlines()
    if mode == "adhoc":
        if "Signature=adhoc" not in details:
            raise ValueError(f"Expected ad-hoc trial signature on {path.name}")
        return
    if not any(line.startswith("Timestamp=") and line.removeprefix("Timestamp=").strip() for line in details):
        raise ValueError(f"Missing secure timestamp on {path.name}")
    if path.suffix != ".dmg" and not any(
            line.startswith("CodeDirectory ") and re.search(r"flags=0x[0-9a-fA-F]+\([^)]*\bruntime\b", line)
            for line in details):
        raise ValueError(f"Missing hardened runtime on {path.name}")


def verify_app(app, files, mode):
    verify_signature(app, mode, deep=True)
    # --deep alone can miss native QML plug-ins sealed as resources.
    for target in signing_targets(app, files):
        if target != app:
            verify_signature(target, mode)


def notarize(image):
    identity, profile = release_credentials()
    apple_tool(["codesign", "--sign", identity, "--timestamp", "--identifier",
                "com.owzx.OWzxSlicer.dmg", image], "Disk image signing")
    verify_signature(image, "release")
    result = apple_tool(["xcrun", "notarytool", "submit", image, "--keychain-profile", profile,
                         "--wait", "--output-format", "json"], "Notary submission")
    try:
        response = json.loads(result.stdout)
        submission = uuid.UUID(str(response["id"]))
    except (ValueError, KeyError, TypeError):
        raise ValueError("Invalid notary submission response") from None
    print(f"Apple notary submission {submission}")
    if response.get("status") != "Accepted":
        raise ValueError("Notarization not accepted; inspect the submission with notarytool log")
    apple_tool(["xcrun", "stapler", "staple", image], "Disk image stapling")
    verify_image_policy(image)


def verify_image_policy(image):
    verify_signature(image, "release")
    apple_tool(["xcrun", "stapler", "validate", image], "Disk image ticket validation")
    apple_tool(["spctl", "--assess", "--type", "open", "--context", "context:primary-signature",
                image], "Gatekeeper disk image assessment")


def verify_installation(image, root, mode):
    """Install from a mounted image and exercise both serializers in a fresh home."""
    if mode == "release":
        verify_image_policy(image)
    subprocess.run(["hdiutil", "verify", image], check=True, stdout=subprocess.DEVNULL)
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
        source = mount / app.name
        if source.is_symlink() or not source.is_dir():
            raise ValueError("Expected a self-contained app in disk image")
        subprocess.run(["ditto", source, app], check=True)
    finally:
        subprocess.run(["hdiutil", "detach", mount], check=True)
    contents = app / "Contents"
    if contents.is_symlink():
        raise ValueError("Linked app Contents")
    files = verify_bundle(contents)
    verify_app(app, files, mode)
    if mode == "release":
        apple_tool(["spctl", "--assess", "--type", "execute", app], "Gatekeeper app assessment")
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
    verify_signature(app, mode, deep=True)
    print(f"Verified {mode} isolated installation, project round trip and {gcode.stat().st_size} bytes of G-code")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("app", type=Path, nargs="?", help="Staged .app or .dmg")
    parser.add_argument("--mode", choices=("adhoc", "release"))
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--install-to", type=Path, help="New isolated test directory for DMG validation")
    action.add_argument("--repair", action="store_true", help="Relocate staged libraries before signing")
    action.add_argument("--preflight", action="store_true", help="Check release credentials without uploading")
    action.add_argument("--sign", action="store_true", help="Sign and verify staged app in place")
    action.add_argument("--notarize", action="store_true", help="Sign, submit and staple a staged DMG")
    parser.add_argument("--qt-libs", type=Path)
    parser.add_argument("--runtime-cache", type=Path, help="Verified Homebrew bottles for staged deployment")
    args = parser.parse_args()
    if (args.runtime_cache or args.qt_libs) and not args.repair:
        parser.error("--runtime-cache and --qt-libs require --repair")
    if args.preflight:
        if args.app or args.mode != "release":
            parser.error("--preflight requires --mode release and no path")
        preflight()
        return
    if not args.app or (not args.mode and not args.repair):
        parser.error("provide a path and --mode adhoc or --mode release")
    if args.install_to or args.notarize:
        if args.app.suffix != ".dmg" or (args.notarize and args.mode != "release"):
            parser.error("expected .dmg and --mode release for notarization")
        if args.notarize:
            notarize(args.app.resolve())
        else:
            if args.install_to.is_symlink():
                parser.error("installation directory cannot be a link")
            verify_installation(args.app.resolve(), args.install_to.resolve(), args.mode)
        return
    if args.app.suffix != ".app" or (args.repair and args.mode):
        parser.error("expected .app; --repair cannot verify signing mode")
    app = args.app.resolve()
    if args.mode == "release":
        expected_team()
    files = verify_bundle(app / "Contents", args.repair, args.qt_libs, args.runtime_cache)
    if args.sign:
        sign_app(app, files, args.mode)
    if not args.repair:
        verify_app(app, files, args.mode)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError, KeyError) as error:
        sys.exit(f"ERROR: {error}")
