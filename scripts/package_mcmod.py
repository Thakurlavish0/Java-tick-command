import argparse
import json
import re
import sys
import zipfile
from pathlib import Path
from tempfile import TemporaryDirectory


def build_manifest(manifest_path: Path, library_name: str) -> dict[str, object]:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    name = str(manifest.get("name", ""))
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", name):
        raise ValueError(f"Invalid mod folder name: {name!r}")
    manifest["entry"] = library_name
    manifest["icon"] = "icon.png"
    return manifest


def write_package(library: Path, icon: Path, manifest_path: Path, output: Path) -> None:
    files = {
        library.name: library,
        "icon.png": icon,
    }
    for path in (*files.values(), manifest_path):
        if not path.is_file():
            raise FileNotFoundError(f"Package input not found: {path}")

    manifest = build_manifest(manifest_path, library.name)
    manifest_text = json.dumps(manifest, indent=2, ensure_ascii=False) + "\n"
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as temp_dir:
        temporary = Path(temp_dir) / output.name
        with zipfile.ZipFile(temporary, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            archive.writestr("manifest.json", manifest_text)
            for name, path in files.items():
                archive.write(path, name)

        with zipfile.ZipFile(temporary) as archive:
            if set(archive.namelist()) != {"manifest.json", *files}:
                raise RuntimeError("Unexpected package entries")
            if json.loads(archive.read("manifest.json")) != manifest:
                raise RuntimeError("Manifest verification failed")
            for name, path in files.items():
                if archive.getinfo(name).file_size != path.stat().st_size:
                    raise RuntimeError(f"Package verification failed for {name}")
            invalid = archive.testzip()
            if invalid is not None:
                raise RuntimeError(f"Package verification failed for {invalid}")

        temporary.replace(output)


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser()
    parser.add_argument("--manifest", type=Path, default=root / "manifest.json")
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--icon", type=Path, default=root / "resources" / "pack_icon.png")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    write_package(args.library.resolve(), args.icon.resolve(), args.manifest.resolve(), args.output.resolve())
    print(args.output.resolve())
    return 0


if __name__ == "__main__":
    sys.exit(main())
