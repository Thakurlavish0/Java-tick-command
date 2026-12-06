#!/usr/bin/env python3
"""Automated tests for the TickCommand packaging tooling and manifest.

Run with either of::

    python3 scripts/run_tests.py
    python3 -m unittest discover -s tests -v

The tests cover what can be validated without an Android device:

* the shipped ``manifest.json`` satisfies the Preloader/Launcher contract;
* the packaging script rejects malformed manifests, wrong ELF architectures,
  missing lifecycle exports, forbidden payloads and dangling icons;
* a real package built from a real compiled library round-trips through
  ``package_levipack.py verify``.

The device-level behaviour of the mod (hook installation inside Minecraft) can
only be validated on hardware and is not simulated here.
"""

from __future__ import annotations

import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

import package_levipack as packager  # noqa: E402

MANIFEST_PATH = ROOT / "manifest.json"
ICON_PATH = ROOT / "resources" / "pack_icon.png"


def fake_aarch64_library(path: Path, *, machine: int = packager.EM_AARCH64) -> Path:
    """Write a minimal but structurally valid ELF shared object header."""
    header = bytearray(64)
    header[0:4] = packager.ELF_MAGIC
    header[4] = 2  # ELFCLASS64
    header[5] = 1  # ELFDATA2LSB
    header[6] = 1  # EV_CURRENT
    struct.pack_into("<HH", header, 16, packager.ET_DYN, machine)
    struct.pack_into("<I", header, 20, 1)
    path.write_bytes(bytes(header))
    return path


class ManifestTests(unittest.TestCase):
    def setUp(self) -> None:
        self.manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))

    def test_manifest_is_valid(self) -> None:
        warnings = packager.validate_manifest(self.manifest)
        self.assertEqual(warnings, [])

    def test_manifest_type_and_entry(self) -> None:
        self.assertEqual(self.manifest["type"], "preload-native")
        self.assertEqual(self.manifest["entry"], "libTickCommand.so")
        self.assertEqual(Path(self.manifest["entry"]).name, self.manifest["entry"])

    def test_manifest_metadata(self) -> None:
        self.assertEqual(self.manifest["id"], "TickCommand")
        self.assertEqual(self.manifest["version"], "1.0.4")
        self.assertIn("1.26.60*", self.manifest["minecraft_versions"])
        self.assertIn("1.26.62*", self.manifest["minecraft_versions"])
        self.assertIn("1.26.66*", self.manifest["minecraft_versions"])
        self.assertIn("MrPokeG", self.manifest["author"])
        self.assertIn("Lavish Thakur", self.manifest["author"])

    def test_overwrite_files_cover_package_payload(self) -> None:
        """Re-importing an update must refresh every non-entry file too."""
        expected = {"icon.png", "LICENSE", "package-license.json"}
        self.assertTrue(expected.issubset(set(self.manifest["overwrite_files"])))

    def test_manifest_icon_exists(self) -> None:
        self.assertTrue(ICON_PATH.is_file())
        data = ICON_PATH.read_bytes()
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        width, height = struct.unpack(">II", data[16:24])
        self.assertEqual((width, height), (256, 256))

    def test_entry_must_be_bare_so_name(self) -> None:
        broken = dict(self.manifest, entry="lib/sub/libTickCommand.so")
        with self.assertRaises(packager.VerificationError):
            packager.validate_manifest(broken)

    def test_wrong_type_is_rejected(self) -> None:
        with self.assertRaises(packager.VerificationError):
            packager.validate_manifest(dict(self.manifest, type="preload-java"))

    def test_missing_field_is_rejected(self) -> None:
        broken = {key: value for key, value in self.manifest.items() if key != "author"}
        with self.assertRaises(packager.VerificationError):
            packager.validate_manifest(broken)

    def test_absolute_icon_is_rejected(self) -> None:
        with self.assertRaises(packager.VerificationError):
            packager.validate_manifest(dict(self.manifest, icon="/sdcard/icon.png"))

    def test_empty_minecraft_versions_warns(self) -> None:
        warnings = packager.validate_manifest(dict(self.manifest, minecraft_versions=[]))
        self.assertTrue(any("minecraft_versions" in warning for warning in warnings))


class ElfTests(unittest.TestCase):
    def test_aarch64_shared_object_is_accepted(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            library = fake_aarch64_library(Path(directory) / "libTickCommand.so")
            info = packager.check_elf(library)
        self.assertEqual(info["machine"], "AArch64")

    def test_other_architecture_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            library = fake_aarch64_library(Path(directory) / "libTickCommand.so", machine=62)
            with self.assertRaises(packager.VerificationError):
                packager.check_elf(library)

    def test_non_elf_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            library = Path(directory) / "libTickCommand.so"
            library.write_bytes(b"not an elf file")
            with self.assertRaises(packager.VerificationError):
                packager.check_elf(library)


class PackageTests(unittest.TestCase):
    """Package a real compiled library when one is available."""

    def setUp(self) -> None:
        override = os.environ.get("TICKCOMMAND_TEST_LIBRARY")
        if override:
            self.library = Path(override).resolve()
        else:
            candidates = sorted(ROOT.glob("build*/**/libTickCommand.so"), key=lambda path: path.stat().st_size)
            self.library = candidates[-1] if candidates else None

    def _package(self, directory: Path, library: Path) -> Path:
        output = directory / "TickCommand.levipack"
        command = [
            sys.executable,
            str(ROOT / "scripts" / "package_levipack.py"),
            "package",
            "--library",
            str(library),
            "--output",
            str(output),
        ]
        completed = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        return output

    def test_real_library_roundtrip(self) -> None:
        if self.library is None:
            self.skipTest("no compiled libTickCommand.so found (build first: scripts/build_android.sh)")
        with tempfile.TemporaryDirectory() as directory:
            output = self._package(Path(directory), self.library)
            with zipfile.ZipFile(output) as archive:
                names = set(archive.namelist())
                self.assertEqual(names, {"manifest.json", "libTickCommand.so", "icon.png", "LICENSE", "package-license.json"})
                self.assertFalse(any(name.endswith("/") for name in names))
                manifest = json.loads(archive.read("manifest.json"))
                self.assertEqual(manifest["entry"], "libTickCommand.so")
                self.assertEqual(archive.testzip(), None)
            warnings = packager.verify_package(output)
            self.assertIsInstance(warnings, list)

    def test_placeholder_library_is_rejected(self) -> None:
        """A stub .so without the lifecycle exports must never be packaged."""
        with tempfile.TemporaryDirectory() as directory:
            library = fake_aarch64_library(Path(directory) / "libTickCommand.so")
            output = Path(directory) / "TickCommand.levipack"
            completed = subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "scripts" / "package_levipack.py"),
                    "package",
                    "--library",
                    str(library),
                    "--output",
                    str(output),
                ],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("lifecycle", completed.stderr)
            self.assertFalse(output.exists())

    def test_forbidden_payload_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory) / "bad.levipack"
            with zipfile.ZipFile(package, "w") as archive:
                archive.writestr("manifest.json", json.dumps({"type": "preload-native"}))
                archive.writestr("libTickCommand.so", b"")
                archive.writestr("LICENSE", "")
                archive.writestr("package-license.json", "{}")
                archive.writestr("libminecraftpe.so", b"")
            with self.assertRaises(packager.VerificationError):
                packager.verify_package(package)

    def test_nested_layout_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            package = Path(directory) / "nested.levipack"
            with zipfile.ZipFile(package, "w") as archive:
                archive.writestr("TickCommand/manifest.json", json.dumps({"type": "preload-native"}))
                archive.writestr("TickCommand/libTickCommand.so", b"")
                archive.writestr("TickCommand/LICENSE", "")
                archive.writestr("TickCommand/package-license.json", "{}")
            with self.assertRaises(packager.VerificationError):
                packager.verify_package(package)


if __name__ == "__main__":
    unittest.main(verbosity=2)
