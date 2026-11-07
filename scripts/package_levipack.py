#!/usr/bin/env python3
"""Create and verify a LeviLauncher ``.levipack`` package for TickCommand.

Verified against the current LeviLauncher Android mod importer
(``org.levimc.launcher.core.mods.FileHandler`` in LiteLDev/LeviLaunchroid) and the
Preloader manifest parser (``src/pl/internal/ModManifest.cpp`` in
LiteLDev/preloader-android):

* the archive is a plain ZIP (deflated) with the ``.levipack`` extension;
* entries are written **without** an enclosing directory, e.g.::

      manifest.json
      libTickCommand.so
      icon.png
      LICENSE
      package-license.json

  The Preloader resolves ``manifest["entry"]`` relative to the directory that
  holds ``manifest.json`` and the launcher unpacks a single ``.so`` next to it,
  so any extra nesting would break both. Every candidate root must hold exactly
  one ``.so``; this package therefore ships exactly one shared object and never
  Minecraft's proprietary ``libminecraftpe.so``.

Subcommands
-----------
``package``  build the archive from a compiled library + metadata + assets.
``verify``   validate an existing archive (ZIP integrity, manifest, entry,
             ELF/AArch64, exported symbols, runtime dependencies, assets).

Only the Python standard library is used, so the script runs anywhere.
"""

from __future__ import annotations

import argparse
import json
import re
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

MANIFEST_NAME = "manifest.json"
PACKAGE_TYPE = "preload-native"
REQUIRED_MANIFEST_FIELDS = ("type", "name", "author", "version", "entry")
LIFECYCLE_SYMBOLS = ("PLMod_Load", "PLMod_Enable", "PLMod_Disable", "PLMod_Unload", "PLGetModRegistration")
FORBIDDEN_ENTRIES = ("libminecraftpe.so", "libpreloader.so", "libc++_shared.so")
FORBIDDEN_PREFIXES = ("__MACOSX/", ".git/", "build/", "src/", "include/")

# Sources of the code that is compiled into the package (license notices).
PROJECT_LICENSE = "GPL-3.0-or-later"
PROJECT_SOURCES = ("src/main.cpp", "src/native/Commands.cpp", "src/native/Entity.cpp", "src/native/Image.cpp",
                   "src/runtime/Host.cpp", "src/runtime/Log.cpp", "src/runtime/Runtime.cpp",
                   "src/runtime/SdkCompat.cpp", "src/tick/Command.cpp", "src/tick/Controller.cpp")

ELF_MAGIC = b"\x7fELF"
EM_AARCH64 = 183
ET_DYN = 3

LICENSE_TEXT = """\
Tick Command (TickCommand) - native LeviLauncher mod for Minecraft Bedrock on Android

Copyright (C) 2025 MrPokeG, Lavish Thakur

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.

---------------------------------------------------------------------------
Third-party notices for this package

* LeviLauncher Preloader SDK (LiteLDev/preloader-android), GPL-3.0-or-later.
  Only its public header files are used, and only to cross-check the ABI at
  compile time. The Preloader runtime itself is supplied by LeviLauncher and is
  not redistributed inside this package.

* This package does not contain and does not modify Minecraft, Minecraft Bedrock
  Edition, or any Mojang/Microsoft proprietary file (in particular
  libminecraftpe.so). Minecraft is a trademark of Mojang Synergies AB.

* The GNU GPL is distributed with LeviLauncher-compatible mod packages by
  reference; the canonical text is available at
  <https://www.gnu.org/licenses/gpl-3.0.txt> and
  <https://github.com/LiteLDev/preloader-android/blob/main/LICENSE>.
"""


class VerificationError(Exception):
    pass


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

def sha256(path: Path) -> str:
    import hashlib

    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_manifest(path: Path) -> dict:
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        raise VerificationError(f"{path} is not valid JSON: {error}") from error
    if not isinstance(manifest, dict):
        raise VerificationError(f"{path} must contain a JSON object")
    return manifest


def validate_manifest(manifest: dict, *, entry: str | None = None, icon: str | None = None) -> list[str]:
    """Validate a Preloader manifest. Returns the list of warnings."""
    problems: list[str] = []
    warnings: list[str] = []

    for field in REQUIRED_MANIFEST_FIELDS:
        value = manifest.get(field)
        if not isinstance(value, str) or not value.strip():
            problems.append(f"manifest field '{field}' must be a non-empty string")

    if manifest.get("type") != PACKAGE_TYPE:
        problems.append(f"manifest 'type' must be '{PACKAGE_TYPE}' (got {manifest.get('type')!r})")

    entry_value = manifest.get("entry")
    if isinstance(entry_value, str):
        expected = entry if entry is not None else manifest.get("entry")
        if entry is not None and entry_value != expected:
            problems.append(f"manifest 'entry' is {entry_value!r} but the packaged library is {expected!r}")
        if entry_value != Path(entry_value).name:
            problems.append(f"manifest 'entry' must be a bare file name at the package root (got {entry_value!r})")
        if not entry_value.endswith(".so"):
            problems.append(f"manifest 'entry' must point at a .so file (got {entry_value!r})")
        if "/" in entry_value or "\\" in entry_value:
            problems.append(f"manifest 'entry' must not contain a path separator (got {entry_value!r})")

    icon_value = manifest.get("icon")
    if icon_value is not None:
        if not isinstance(icon_value, str):
            problems.append("manifest 'icon' must be a string when present")
        elif icon_value:
            if icon is not None and icon_value != icon:
                problems.append(f"manifest 'icon' is {icon_value!r} but the packaged icon is {icon!r}")
            if icon_value.startswith("/") or ".." in Path(icon_value).parts:
                problems.append(f"manifest 'icon' must be package-relative (got {icon_value!r})")
            if not icon_value.lower().endswith(".png"):
                warnings.append(f"manifest 'icon' is not a .png file: {icon_value!r}")

    versions = manifest.get("minecraft_versions", [])
    if versions is not None:
        if not isinstance(versions, list) or not all(isinstance(v, str) for v in versions):
            problems.append("manifest 'minecraft_versions' must be a list of strings")
        elif not versions:
            warnings.append("manifest 'minecraft_versions' is empty: the mod is offered for every Minecraft version")

    for field in ("overwrite_files", "overwrite_folders"):
        value = manifest.get(field, [])
        if value is None:
            continue
        if not isinstance(value, list) or not all(isinstance(v, str) for v in value):
            problems.append(f"manifest '{field}' must be a list of strings")
            continue
        for item in value:
            if item.startswith("/") or ".." in Path(item).parts:
                problems.append(f"manifest '{field}' entry must be package-relative (got {item!r})")

    unknown_path_fields = [key for key in manifest if isinstance(manifest[key], str) and key != "entry" and manifest[key].lower().endswith(".so")]
    if unknown_path_fields:
        warnings.append("manifest has extra .so-like string fields: " + ", ".join(sorted(unknown_path_fields)))

    if problems:
        raise VerificationError("invalid manifest:\n  - " + "\n  - ".join(problems))
    return warnings


def check_elf(library_path: Path) -> dict:
    """Validate the shared object is an AArch64 Android ELF and read its dynamic info."""
    data = library_path.read_bytes()
    if data[:4] != ELF_MAGIC:
        raise VerificationError(f"{library_path.name} is not an ELF file")
    if data[4] != 2:
        raise VerificationError(f"{library_path.name} is not a 64-bit ELF (EI_CLASS={data[4]})")
    if data[5] != 1:
        raise VerificationError(f"{library_path.name} is not little-endian")
    e_type, e_machine = struct.unpack_from("<HH", data, 16)
    if e_type != ET_DYN:
        raise VerificationError(f"{library_path.name} is not a shared object (e_type={e_type})")
    if e_machine != EM_AARCH64:
        raise VerificationError(f"{library_path.name} is not AArch64 (e_machine={e_machine})")

    info: dict = {"machine": "AArch64", "type": "ET_DYN", "size": len(data)}
    info["deps"] = _read_dynamic_deps(library_path)
    info["exports"], info["undefined"] = _read_dynsyms(library_path)
    info["max_page_align"] = _read_max_align(library_path)
    return info


def _run_tool(tool: str, args: list[str]) -> str | None:
    executable = shutil_which(tool)
    if not executable:
        return None
    completed = subprocess.run([executable] + args, capture_output=True, text=True)
    if completed.returncode != 0:
        return None
    return completed.stdout


def shutil_which(tool: str) -> str | None:
    import shutil

    return shutil.which(tool)


def _read_dynamic_deps(path: Path) -> list[str]:
    output = _run_tool("readelf", ["-dW", str(path)])
    if not output:
        return []
    deps = []
    for match in re.finditer(r"\(NEEDED\)\s+Shared library: \[(?P<name>[^\]]+)\]", output):
        deps.append(match.group("name"))
    return deps


def _read_dynsyms(path: Path) -> tuple[list[str], list[str]]:
    output = _run_tool("readelf", ["--dyn-syms", "-W", str(path)])
    if not output:
        return [], []
    exports, undefined = [], []
    for line in output.splitlines():
        parts = line.split()
        if len(parts) < 8 or not parts[0].rstrip(":").isdigit():
            continue
        name, bind, kind, ndx = parts[7], parts[4], parts[3], parts[6]
        if bind != "GLOBAL" or kind not in ("FUNC", "OBJECT"):
            continue
        (undefined if ndx == "UND" else exports).append(name)
    return sorted(set(exports)), sorted(set(undefined))


def _read_max_align(path: Path) -> int:
    """Return the largest PT_LOAD alignment (16 KiB p_align = 0x4000)."""
    output = _run_tool("readelf", ["-lW", str(path)])
    if not output:
        return 0
    alignments = []
    for line in output.splitlines():
        parts = line.split()
        # readelf -lW: "LOAD <off> <vaddr> <paddr> <filesz> <memsz> <flg> <align>"
        if len(parts) == 8 and parts[0] == "LOAD":
            try:
                alignments.append(int(parts[7], 16))
            except ValueError:
                continue
    return max(alignments) if alignments else 0


def read_package_entries(package: Path) -> dict[str, bytes]:
    if not package.is_file():
        raise VerificationError(f"package not found: {package}")
    try:
        with zipfile.ZipFile(package) as archive:
            broken = archive.testzip()
            if broken is not None:
                raise VerificationError(f"corrupt ZIP member: {broken}")
            return {name: archive.read(name) for name in archive.namelist() if not name.endswith("/")}
    except zipfile.BadZipFile as error:
        raise VerificationError(f"{package.name} is not a valid ZIP archive: {error}") from error


# ---------------------------------------------------------------------------
# package
# ---------------------------------------------------------------------------

def build_package(args: argparse.Namespace) -> Path:
    library = args.library.resolve()
    icon = args.icon.resolve() if args.icon else None
    if not library.is_file():
        raise VerificationError(f"library not found: {library}")
    if icon is not None and not icon.is_file():
        raise VerificationError(f"icon not found: {icon}")

    manifest = load_manifest(args.manifest.resolve())
    entry = library.name
    manifest["entry"] = entry
    if icon is not None:
        manifest["icon"] = args.icon_entry or icon.name
    warnings = validate_manifest(manifest, entry=entry, icon=args.icon_entry or (icon.name if icon else None))
    for warning in warnings:
        print(f"warning: {warning}", file=sys.stderr)

    info = check_elf(library)
    missing = [symbol for symbol in LIFECYCLE_SYMBOLS if symbol not in info["exports"]]
    if missing:
        raise VerificationError(
            "the compiled library does not export the Preloader lifecycle entry points: " + ", ".join(missing)
        )

    exports_map = args.exports_map.resolve()
    extra_exports = []
    if exports_map.is_file():
        declared = set(re.findall(r"([A-Za-z_][A-Za-z0-9_]*)\s*;", exports_map.read_text(encoding="utf-8")))
        extra_exports = [symbol for symbol in info["exports"] if symbol not in declared and not symbol.startswith("_")]

    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        output.unlink()

    records = {
        "package": {
            "id": args.mod_id,
            "name": manifest.get("name"),
            "version": manifest.get("version"),
            "author": manifest.get("author"),
            "abi": "arm64-v8a",
            "entry": entry,
            "entry_sha256": sha256(library),
            "entry_size": library.stat().st_size,
            "preloader_sdk": args.sdk_tag,
            "built_from": PROJECT_SOURCES,
        },
        "licenses": {
            "TickCommand": {"license": PROJECT_LICENSE, "copyright": "Copyright (C) 2025 MrPokeG, Lavish Thakur"},
            "LeviLauncher Preloader SDK": {
                "license": "GPL-3.0-or-later",
                "source": "https://github.com/LiteLDev/preloader-android",
                "note": "Public headers only, used for compile-time ABI checks; runtime supplied by LeviLauncher.",
            },
            "Minecraft Bedrock Edition": {
                "license": "Proprietary (Mojang/Microsoft)",
                "note": "Not redistributed. This package contains no Minecraft files, including libminecraftpe.so.",
            },
        },
    }

    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        archive.writestr(MANIFEST_NAME, json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
        archive.write(library, entry)
        if icon is not None:
            archive.write(icon, args.icon_entry or icon.name)
        archive.writestr("LICENSE", LICENSE_TEXT)
        archive.writestr("package-license.json", json.dumps(records, indent=2) + "\n")

    print(f"packaged: {output}")
    print(f"  entry   : {entry} ({library.stat().st_size} bytes, AArch64 ET_DYN)")
    print(f"  deps    : {', '.join(info['deps']) or 'none'}")
    if extra_exports:
        print(f"  warning : exports outside exports.map: {', '.join(extra_exports)}")
    return output


# ---------------------------------------------------------------------------
# verify
# ---------------------------------------------------------------------------

def verify_package(package: Path, *, exports_map: Path | None = None, require_tools: bool = True) -> list[str]:
    entries = read_package_entries(package)
    warnings: list[str] = []
    required = {MANIFEST_NAME, "LICENSE", "package-license.json"}
    missing_required = required - set(entries)
    if missing_required:
        raise VerificationError("package is missing required entries: " + ", ".join(sorted(missing_required)))

    forbidden = [name for name in entries if name.lower() in FORBIDDEN_ENTRIES or name.startswith(FORBIDDEN_PREFIXES)]
    if forbidden:
        raise VerificationError("package contains entries that must not be redistributed: " + ", ".join(sorted(forbidden)))

    if any(name.endswith("/") for name in entries):
        raise VerificationError("package contains nested directories; entries must sit at the archive root")

    shared_objects = [name for name in entries if name.endswith(".so")]
    if len(shared_objects) != 1:
        raise VerificationError(f"package must contain exactly one .so entry (found {len(shared_objects)}: {shared_objects})")

    manifest = json.loads(entries[MANIFEST_NAME].decode("utf-8"))
    entry = shared_objects[0]
    icon = next((name for name in entries if name.lower().endswith(".png")), None)
    warnings.extend(validate_manifest(manifest, entry=entry, icon=manifest.get("icon") or None))
    if manifest.get("icon") and manifest["icon"] not in entries:
        raise VerificationError(f"manifest icon {manifest['icon']!r} is not present in the package")

    temporary = package.parent / (".verify-" + package.stem + ".so")
    temporary.write_bytes(entries[entry])
    try:
        info = check_elf(temporary)
    finally:
        temporary.unlink()

    missing_symbols = [symbol for symbol in LIFECYCLE_SYMBOLS if symbol not in info["exports"]]
    if missing_symbols:
        raise VerificationError("library is missing Preloader lifecycle exports: " + ", ".join(missing_symbols))

    expected_exports = set(LIFECYCLE_SYMBOLS)
    unexpected = [symbol for symbol in info["exports"] if symbol not in expected_exports]
    if unexpected:
        raise VerificationError(
            "library exports symbols outside the documented lifecycle ABI: " + ", ".join(sorted(unexpected))
        )

    allowed_deps = {"liblog.so", "libdl.so", "libm.so", "libc.so", "libc++_shared.so", "libandroid.so"}
    unexpected_deps = [dep for dep in info["deps"] if dep not in allowed_deps]
    if unexpected_deps:
        raise VerificationError("library has unexpected runtime dependencies: " + ", ".join(unexpected_deps))
    if "libminecraftpe.so" in info["deps"]:
        raise VerificationError("library links against Minecraft's proprietary libminecraftpe.so")

    if info["max_page_align"] and info["max_page_align"] < 0x4000:
        warnings.append(
            f"load segment alignment is 0x{info['max_page_align']:x}; 16 KiB page-size devices require "
            "-Wl,-z,max-page-size=16384"
        )

    print(f"verified: {package}")
    print(f"  archive  : {len(entries)} entries, valid ZIP, no nested directories")
    print(f"  manifest : type={manifest.get('type')} id={manifest.get('id', '<dir name>')} entry={manifest.get('entry')}")
    print(f"  icon     : {manifest.get('icon') or '(none)'}")
    print(f"  library  : {entry} ({len(entries[entry])} bytes, {info['machine']} {info['type']})")
    print(f"  exports  : {', '.join(info['exports'])}")
    print(f"  needed   : {', '.join(info['deps']) or 'none (unresolved: ' + str(len(info['undefined'])) + ')'}")
    print(f"  versions : {', '.join(manifest.get('minecraft_versions') or []) or 'all'}")
    for warning in warnings:
        print(f"  warning  : {warning}")
    return warnings


# ---------------------------------------------------------------------------
# entry point
# ---------------------------------------------------------------------------

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    subparsers = parser.add_subparsers(dest="command", required=True)

    package_parser = subparsers.add_parser("package", help="build a .levipack")
    package_parser.add_argument("--library", type=Path, required=True, help="compiled arm64-v8a shared object")
    package_parser.add_argument("--manifest", type=Path, default=ROOT / MANIFEST_NAME)
    package_parser.add_argument("--icon", type=Path, default=ROOT / "resources" / "pack_icon.png")
    package_parser.add_argument("--icon-entry", default="icon.png", help="icon path inside the package")
    package_parser.add_argument("--output", type=Path, required=True)
    package_parser.add_argument("--mod-id", default="TickCommand")
    package_parser.add_argument("--exports-map", type=Path, default=ROOT / "exports.map")
    package_parser.add_argument("--sdk-tag", default="0.2.2")

    verify_parser = subparsers.add_parser("verify", help="verify an existing .levipack")
    verify_parser.add_argument("package", type=Path)

    args = parser.parse_args(argv)
    try:
        if args.command == "package":
            output = build_package(args)
            verify_package(output)
            return 0
        verify_package(args.package.resolve())
        return 0
    except VerificationError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
