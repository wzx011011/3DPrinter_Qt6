"""Exercise arm64 deployment checks without running Apple tools."""
import hashlib
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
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

    def verify(self, repair=False):
        contents = Path("Example.app/Contents")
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

    def test_final_collects_all_failures(self):
        with self.assertRaises(ValueError) as error:
            self.verify()
        message = str(error.exception)
        for expected in ("Frameworks/a: macOS 13.10 exceeds OWzxSlicer 13.9",
                         "Frameworks/b: macOS 13.9.1", "PlugIns/c: Unexpected platform IOS",
                         "PlugIns/d: Expected one deployment command"):
            self.assertIn(expected, message)
        self.assertNotIn("owzx-cli", message)

    def test_repair_defers_dependency_targets(self):
        self.verify(repair=True)


if __name__ == "__main__":
    unittest.main()
