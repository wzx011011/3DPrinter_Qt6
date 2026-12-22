"""Exercise arm64 deployment checks without running Apple tools."""
import hashlib
import json
import os
import plistlib
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import subprocess
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from scripts import mac_runtime, verify_mac_bundle as bundle


def build(version, platform="1"):
    return f"""      cmd LC_BUILD_VERSION
  cmdsize 32
 platform {platform}
    minos {version}
      sdk 26.1
   ntools 1
     tool 3
  version 123.4
"""


LEGACY = """      cmd LC_VERSION_MIN_MACOSX
  cmdsize 16
  version 13.9
      sdk 14.2
"""


class MacBundleTest(unittest.TestCase):
    def test_bottle_cache_requires_exact_sha256(self):
        with TemporaryDirectory() as tmp, patch.object(mac_runtime.subprocess, "run") as run:
            digest = hashlib.sha256(b"verified").hexdigest()
            path = Path(tmp) / (digest + ".tar.gz")
            with patch.dict(mac_runtime.BOTTLES, {"example/1": digest}):
                path.write_bytes(b"verified")
                self.assertEqual(path, mac_runtime.bottle("example/1", path.parent))
            run.assert_not_called()

    def test_corrupt_bottle_recovery(self):
        digest = hashlib.sha256(b"verified").hexdigest()
        with TemporaryDirectory() as tmp, patch.dict(mac_runtime.BOTTLES, {"example/1": digest}):
            cache = Path(tmp)
            archive = cache / (digest + ".tar.gz")
            archive.write_bytes(b"corrupt")

            def download(args, check):
                self.assertTrue(check)
                self.assertEqual(args[-1], f"https://ghcr.io/v2/homebrew/core/example/blobs/sha256:{digest}")
                target = Path(args[args.index("-o") + 1])
                self.assertNotEqual(target, archive)
                target.write_bytes(payload)
                self.assertEqual(archive.read_bytes(), b"corrupt")
                if payload == b"partial":
                    raise subprocess.CalledProcessError(18, args)

            with patch.object(mac_runtime.subprocess, "run", side_effect=download) as run:
                for payload, error in ((b"partial", subprocess.CalledProcessError), (b"invalid", ValueError)):
                    with self.subTest(payload=payload), self.assertRaises(error):
                        mac_runtime.bottle("example/1", cache)
                    self.assertEqual(archive.read_bytes(), b"corrupt")
                    self.assertEqual(list(cache.iterdir()), [archive])

                payload = b"verified"
                self.assertEqual(mac_runtime.bottle("example/1", cache), archive)
                self.assertEqual(archive.read_bytes(), payload)
                self.assertEqual(run.call_count, 3)

    def test_compatible_bundle_needs_no_brew_or_network(self):
        with TemporaryDirectory() as tmp, patch.object(mac_runtime.subprocess, "check_output") as run:
            root = Path(tmp)
            (root / "lib.dylib").touch()
            mac_runtime.stage_compatible(root, root / "cache", 27, lambda _: "26", int)
            run.assert_not_called()
            self.assertFalse((root / "cache").exists())

    def test_unknown_build_is_not_replaced(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            lib = root / "lib.dylib"
            lib.write_bytes(b"original")
            with patch.object(mac_runtime.subprocess, "check_output", return_value=tmp):
                with self.assertRaisesRegex(ValueError, "No matching compatible bottles"):
                    mac_runtime.stage_compatible(root, root / "cache", 27,
                                                 lambda _: " uuid " + "a" * 36, lambda _: 28)
            self.assertEqual(lib.read_bytes(), b"original")

    def test_targets(self):
        self.assertEqual(bundle.deployment_target(LEGACY), "13.9")
        self.assertEqual(bundle.deployment_target(build("13.10", "MACOS")), "13.10")
        self.assertEqual(bundle.version_tuple("13"), bundle.version_tuple("13.0.0"))
        self.assertLess(bundle.version_tuple("13.9"), bundle.version_tuple("13.10"))

    def test_invalid(self):
        for output in ("", build("13.x"), build("13.2.1.0"), build("13", "2"),
                       LEGACY.replace("MACOSX", "IPHONEOS"), LEGACY + build("13"),
                       build("13").replace("minos", "other") + " cmd LC_OTHER\n minos 13\n"):
            with self.subTest(output=output), self.assertRaises(ValueError):
                bundle.deployment_target(output)

    def staged_contents(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        contents = Path(tmp.name) / "Example.app/Contents"
        resources = contents / "Resources"
        cad = resources / "scripts/cad"
        cad.mkdir(parents=True)
        for script in ("run_build123d_sandbox.py", "run_threejs_sandbox.mjs", "vibe_reconstruct.py",
                       "setup_vibe_reconstruction.py", "triposr-requirements.txt"):
            shutil.copyfile(ROOT / "scripts/cad" / script, cad / script)
        # This deployment test checks the CAD file layout before npm setup in CI.
        # The installed-bundle smoke test exercises the actual modules.
        for name in ("three/build/three.module.js", "manifold-3d/manifold.js", "manifold-3d/manifold.wasm"):
            path = cad / "node_modules" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"fixture")
        mixing = resources / "filament_mixing"
        mixing.mkdir()
        for name in ("base_color_spectra.json", "cie_d65_1931_2deg.csv", "SOURCES.md"):
            shutil.copyfile(ROOT / "resources/filament_mixing" / name, mixing / name)
        shutil.copy(ROOT / "third_party/OrcaSlicer/resources/filament_mixing/standard_color_recipes.json", mixing)
        shutil.copy(ROOT / "LICENSE", resources)
        return contents

    def verify(self, contents, repair=False):
        outputs = {"MacOS/OWzxSlicer": LEGACY, "MacOS/owzx-cli": build("13.9.0"),
                   "Frameworks/a": build("13.10"), "Frameworks/b": build("13.9.1"),
                   "PlugIns/c": build("12", "IOS"), "PlugIns/d": ""}
        files = {contents / name: value for name, value in outputs.items()}

        def run(args, **kwargs):
            self.assertEqual(args[:-1], ["otool", "-arch", "arm64", "-l"])
            return subprocess.CompletedProcess(args, 0, " cmd LC_SEGMENT_64\n" + files[args[-1]])

        with patch.object(bundle.os, "access", return_value=True), \
                patch.object(bundle, "binaries", return_value=files), \
                patch.object(bundle.subprocess, "run", side_effect=run) as calls, \
                patch.object(bundle, "verify_metadata") as metadata:
            try:
                bundle.verify_bundle(contents, repair)
            finally:
                self.assertCountEqual([call.args[0][-1] for call in calls.call_args_list], files)
            metadata.assert_called_once_with(contents, repair, "13.9")

    def test_license_inventory_tracks_runtime_and_cad_files(self):
        notices = bundle.mac_notices
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            contents = root / "EmberSlice.app/Contents"
            lib = contents / "Frameworks/renamed.dylib"
            lib.parent.mkdir(parents=True)
            lib.write_bytes(b"fixture")
            resources = contents / "Resources"
            for package in ("three", "manifold-3d"):
                folder = resources / notices.CAD / package
                folder.mkdir(parents=True)
                (folder / "LICENSE").write_text("original notice")
                (folder / "package.json").write_text(json.dumps(
                    {"name": package, "version": "1", "license": "MIT"}))
            keg = root / "Cellar/example/1"
            keg.mkdir(parents=True)
            (keg / "LICENSE").write_text("test license")
            (keg / "sbom.spdx.json").write_text(json.dumps({"packages": [{
                "name": "example", "versionInfo": "1", "licenseConcluded": "MIT",
                "downloadLocation": "https://example.invalid", "checksums": []}]}))
            with patch.object(notices, "HEADER_PACKAGES", ()), \
                    patch.object(notices.subprocess, "check_output", return_value=str(root / "Cellar")), \
                    patch.object(notices, "arm64_ids", side_effect=lambda paths: {p: "UUID1" for p in paths}) as ids:
                notices.collect(contents, [lib], {lib: "example/1"}, {"example/1": "abc"})
                notices.verify(contents, [lib])
                ids.side_effect = None
                ids.return_value = {lib: "UUID2"}
                with self.assertRaisesRegex(ValueError, "runtime license mapping"):
                    notices.verify(contents, [lib])
                ids.return_value = {lib: "UUID1"}
                (folder / "LICENSE").write_text("changed")
                with self.assertRaisesRegex(ValueError, "manifold-3d"):
                    notices.verify(contents, [lib])
                (resources / "Notices/Homebrew/example/1/LICENSE").unlink()
                with self.assertRaisesRegex(ValueError, "third-party license"):
                    notices.verify(contents, [lib])

    def test_final_collects_all_failures(self):
        with self.assertRaises(ValueError) as error:
            self.verify(self.staged_contents())
        message = str(error.exception)
        for expected in ("Frameworks/a: macOS 13.10 exceeds OWzxSlicer 13.9",
                         "Frameworks/b: macOS 13.9.1", "PlugIns/c: Unexpected platform IOS",
                         "PlugIns/d: Expected one deployment command"):
            self.assertIn(expected, message)
        self.assertNotIn("owzx-cli", message)

    def test_repair_defers_dependency_targets(self):
        self.verify(self.staged_contents(), repair=True)

    def test_repair_requires_cad_and_offline_colours(self):
        contents = self.staged_contents()
        resources = contents / "Resources"
        for rel in ("scripts/cad/run_build123d_sandbox.py", "filament_mixing/standard_color_recipes.json",
                    "filament_mixing/base_color_spectra.json", "filament_mixing/cie_d65_1931_2deg.csv",
                    "filament_mixing/SOURCES.md", "LICENSE"):
            with self.subTest(rel=rel):
                path = resources / rel
                saved = path.read_bytes()
                path.unlink()
                try:
                    with self.assertRaisesRegex(ValueError, path.name):
                        self.verify(contents, repair=True)
                finally:
                    path.write_bytes(saved)

    def test_rejects_empty_cad_runtime(self):
        contents = self.staged_contents()
        module = contents / "Resources/scripts/cad/node_modules/three/build/three.module.js"
        module.write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "three.module.js"):
            self.verify(contents, repair=True)

    def test_spectra_must_be_intact_and_self_contained(self):
        contents = self.staged_contents()
        path = contents / "Resources/filament_mixing/base_color_spectra.json"
        path.write_bytes(b'{"entries":[]}')
        with self.assertRaisesRegex(ValueError, path.name):
            bundle.verify_color_data(contents)
        path.unlink()
        path.symlink_to(ROOT / "resources/filament_mixing" / path.name)
        with self.assertRaisesRegex(ValueError, path.name):
            bundle.verify_color_data(contents)


TEAM = "AB12345678"
IDENTITY = f"Developer ID Application: Fixture ({TEAM})"
PROFILE = "test-profile"
DIGEST = "F" * 40
RELEASE_ENV = {"APPLE_TEAM_ID": TEAM, "APPLE_SIGNING_IDENTITY": IDENTITY, "APPLE_NOTARY_PROFILE": PROFILE}


class MacReleaseTest(unittest.TestCase):
    def test_packager_fails_before_staging(self):
        with TemporaryDirectory() as tmp:
            out = Path(tmp) / "candidate.dmg"
            trial = Path(tmp) / "candidate-adhoc.dmg"
            # Use an empty tool path except for utilities involved in argument checks.
            for name in ("dirname", "python3"):
                (Path(tmp) / name).symlink_to(shutil.which(name))
            cases = [
                ([], {}, "Usage:"),
                (["--unknown"], {}, "Usage:"),
                (["--release", "build", out, "extra"], {}, "Usage:"),
                (["--adhoc", "build", out], {}, "trial"),
                (["--release", "build", trial], {}, "Trial"),
                (["--adhoc", "build", trial], RELEASE_ENV, "Unset"),
                (["--release", "build", out], {}, "APPLE_SIGNING_IDENTITY"),
                (["--release", "build", out], dict(RELEASE_ENV, APPLE_SIGNING_IDENTITY="-"), "IDENTITY"),
                (["--release", "build", out], dict(RELEASE_ENV, APPLE_TEAM_ID=""), "APPLE_TEAM_ID"),
                (["--release", "build", out], dict(RELEASE_ENV, APPLE_NOTARY_PROFILE=""), "NOTARY_PROFILE"),
            ]
            for args, env, reason in cases:
                with self.subTest(args=args, reason=reason):
                    result = subprocess.run(["/bin/bash", "scripts/package_mac_bundle.sh", *args],
                                            cwd=ROOT, env={"PATH": tmp, **env},
                                            capture_output=True, text=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(reason, result.stderr)
                    self.assertNotIn(IDENTITY, result.stderr + result.stdout)
                    self.assertNotIn(PROFILE, result.stderr + result.stdout)
                    self.assertFalse(out.exists())
                    self.assertFalse(trial.exists())
            trial.write_bytes(b"existing")
            result = subprocess.run(["/bin/bash", "scripts/package_mac_bundle.sh", "--adhoc", "build", trial],
                                    cwd=ROOT, env={"PATH": tmp}, capture_output=True, text=True)
            self.assertIn("Destination exists", result.stderr)
            self.assertEqual(trial.read_bytes(), b"existing")

    @patch.dict(os.environ, RELEASE_ENV)
    @patch.object(bundle.shutil, "which", return_value="/usr/bin/spctl")
    @patch.object(bundle.subprocess, "run")
    def test_preflight_only_accepts_unique_identity_and_valid_profile(self, run, which):
        valid = f'  1) {DIGEST} "{IDENTITY}"\n'
        for listing in ("", valid.replace("Application", "Installer"), valid.replace(TEAM, "XX12345678"),
                        valid + valid.replace(DIGEST, "A" * 40)):
            run.return_value = subprocess.CompletedProcess([], 0, listing)
            with self.assertRaisesRegex(ValueError, "one valid"):
                bundle.preflight()
        run.reset_mock()
        run.side_effect = [subprocess.CompletedProcess([], 0, valid)] * 3 + [
            subprocess.CompletedProcess([], 1, PROFILE, IDENTITY)]
        with self.assertRaises(ValueError) as error:
            bundle.preflight()
        self.assertNotIn(IDENTITY, str(error.exception))
        self.assertNotIn(PROFILE, str(error.exception))
        self.assertEqual(run.call_args.args[0][:3], ["xcrun", "notarytool", "history"])

    def test_bundle_under_aliased_parent_checks_resolved_targets(self):
        with TemporaryDirectory() as tmp:
            parent = Path(tmp)
            (parent / "real").mkdir()
            (parent / "alias").symlink_to("real", target_is_directory=True)
            contents = parent / "alias/Example.app/Contents"
            cli = contents / "MacOS/owzx-cli"
            cli.parent.mkdir(parents=True)
            lib = contents / "Frameworks/lib.dylib"
            lib.parent.mkdir()
            lib.write_bytes(b"\xcf\xfa\xed\xfe")
            link = lib.with_name("current.dylib")
            link.symlink_to(lib.name)
            load = "cmd LC_LOAD_DYLIB\n cmdsize 64\n name @loader_path/../Frameworks/current.dylib (offset 24)"
            self.assertEqual(list(bundle.binaries(contents, exhaustive=True)), [lib])
            bundle.audit(contents, cli, False, load)
            link.unlink()
            outside = parent / "external.dylib"
            outside.write_bytes(lib.read_bytes())
            link.symlink_to(outside)
            with self.assertRaisesRegex(ValueError, "external symlink"):
                list(bundle.binaries(contents, exhaustive=True))
            with self.assertRaisesRegex(ValueError, "Unresolved dependency"):
                bundle.audit(contents, cli, False, load)

    def test_signs_inside_out_without_following_aliases(self):
        with TemporaryDirectory() as tmp:
            app = Path(tmp) / "Example.app"
            contents = app / "Contents"
            framework = contents / "Frameworks/QtCore.framework"
            helper = contents / "Helpers/Example.app"
            cli = contents / "MacOS/owzx-cli"
            plugin = contents / "Resources/qml/QtQuick/plugin.dylib"
            versions = [framework / "Versions" / version for version in ("A", "B")]
            for file in [contents / "MacOS/Example", helper / "Contents/MacOS/Example", cli, plugin,
                         *(v / "QtCore" for v in versions)]:
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(b"\xcf\xfa\xed\xfe")
            for unit in (app, helper):
                (unit / "Contents/Info.plist").write_bytes(plistlib.dumps({"CFBundleExecutable": "Example"}))
            (framework / "Versions/Current").symlink_to("A")
            files = list(bundle.binaries(contents, exhaustive=True))
            for mode in ("adhoc", "release"):
                with self.subTest(mode=mode), patch.object(bundle, "apple_tool") as tool, \
                        patch.object(bundle, "release_credentials", return_value=(DIGEST, PROFILE)) as creds:
                    bundle.sign_app(app, files, mode)
                    commands = [call.args[0] for call in tool.call_args_list]
                    self.assertEqual(commands[-1][-1], app)
                    self.assertCountEqual([cmd[-1] for cmd in commands], [app, helper, cli, plugin, *versions])
                    for command in commands:
                        self.assertNotIn("--deep", command)
                        if mode == "release":
                            self.assertIn("--timestamp", command)
                            self.assertIn("runtime", command)
                            self.assertIn(DIGEST, command)
                        else:
                            creds.assert_not_called()
                            self.assertIn("-", command)

    @patch.dict(os.environ, RELEASE_ENV)
    @patch.object(bundle, "apple_tool")
    def test_release_policy_requires_team_runtime_and_secure_timestamp(self, tool):
        app = Path("Example.app")
        flags = "CodeDirectory v=20500 size=123 flags=0x10000(runtime) hashes=5+2"
        for details in ("Signature=adhoc", flags + "\nSigned Time=yesterday", "Timestamp=today"):
            tool.return_value.stderr = details
            with self.assertRaises(ValueError):
                bundle.verify_signature(app, "release")
        tool.return_value.stderr = flags + "\nTimestamp=today"
        bundle.verify_signature(app, "release", deep=True)
        verify = tool.call_args_list[-2].args[0]
        self.assertIn("--deep", verify)
        requirement = verify[verify.index("-R") + 1]
        self.assertIn(TEAM, requirement)
        self.assertIn("1.2.840.113635.100.6.1.13", requirement)
        with self.assertRaisesRegex(ValueError, "ad-hoc"):
            bundle.verify_signature(app, "adhoc")

    @patch.dict(os.environ, RELEASE_ENV)
    @patch.object(bundle, "release_credentials", return_value=(DIGEST, PROFILE))
    @patch.object(bundle.subprocess, "run")
    def test_only_accepted_submission_reaches_stapler_and_gatekeeper(self, run, credentials):
        def respond(args, **kwargs):
            output = json.dumps({"id": "00000000-0000-0000-0000-000000000001", "status": status})
            return subprocess.CompletedProcess(args, 0, output, "Timestamp=today")
        run.side_effect = respond
        image = Path("trial.dmg")
        for status in ("Invalid", "In Progress", None, "Accepted"):
            run.reset_mock()
            if status == "Accepted":
                bundle.notarize(image)
            else:
                with self.assertRaisesRegex(ValueError, "not accepted"):
                    bundle.notarize(image)
            commands = [call.args[0] for call in run.call_args_list]
            self.assertIn("--timestamp", commands[0])
            submit = next(cmd for cmd in commands if "submit" in cmd)
            self.assertIn("--wait", submit)
            self.assertIn("--keychain-profile", submit)
            self.assertNotIn("--password", submit)
            staples = [cmd[2] for cmd in commands if "stapler" in cmd]
            self.assertEqual(staples, ["staple", "validate"] if status == "Accepted" else [])
            self.assertEqual(commands[-1][0] == "spctl", status == "Accepted")

    def test_installed_app_assessment_precedes_cli_and_mount_is_released(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / "isolated"
            app = root / "Applications/EmberSlice.app"
            mount = root / "mount"
            events = []

            def simulate(command, **kwargs):
                events.append(command[:2])
                if command[:2] == ["hdiutil", "attach"]:
                    self.assertIn("-readonly", command)
                    (mount / "Applications").symlink_to("/Applications")
                    (mount / app.name).mkdir()
                elif command[0] == "ditto":
                    self.assertEqual(command[1:], [mount / app.name, app])
                    app.mkdir()
                elif command[0] == "spctl":
                    self.assertEqual(command[-1], app)
                    self.assertIn("execute", command)
                    return subprocess.CompletedProcess(command, 3)
                return subprocess.CompletedProcess(command, 0)

            with patch.object(bundle.subprocess, "run", side_effect=simulate), \
                    patch.object(bundle, "verify_image_policy") as policy, \
                    patch.object(bundle, "verify_bundle", return_value=[]) as audit, \
                    patch.object(bundle, "verify_app") as signatures:
                with self.assertRaisesRegex(ValueError, "Gatekeeper app assessment"):
                    bundle.verify_installation(Path("candidate.dmg"), root, "release")
                policy.assert_called_once_with(Path("candidate.dmg"))
                audit.assert_called_once_with(app / "Contents")
                signatures.assert_called_once_with(app, [], "release")
                self.assertEqual(events, [["hdiutil", "verify"], ["hdiutil", "attach"],
                                          ["ditto", mount / app.name], ["hdiutil", "detach"],
                                          ["spctl", "--assess"]])

    def test_bad_ticket_stops_before_assessment(self):
        with patch.object(bundle, "verify_signature"), \
                patch.object(bundle.subprocess, "run", return_value=subprocess.CompletedProcess([], 1)) as run:
            with self.assertRaisesRegex(ValueError, "ticket validation"):
                bundle.verify_image_policy(Path("candidate.dmg"))
            self.assertEqual(run.call_count, 1)
            self.assertEqual(run.call_args.args[0][:3], ["xcrun", "stapler", "validate"])

    def test_reject_untrusted_image_before_mount_or_install(self):
        with TemporaryDirectory() as tmp, patch.object(bundle, "verify_image_policy", side_effect=ValueError), \
                patch.object(bundle.subprocess, "run") as run:
            root = Path(tmp) / "install"
            with self.assertRaises(ValueError):
                bundle.verify_installation(Path("input.dmg"), root, "release")
            run.assert_not_called()
            self.assertFalse(root.exists())


if __name__ == "__main__":
    unittest.main()
