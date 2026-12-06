#!/usr/bin/env python3
"""Build, package and verify a LeviLauncher ``.levipack`` for TickCommand.

The repository used to build with xmake. xmake needs a host installation of the
Android NDK it can probe, which the project's previous ``on_load`` hook did by
hand and could not run inside a plain CI container. This script drives the
official CMake path (same as QYCottage/levilauncher-android-mod-template and
LiteLDev/LeviLaunchroid ``examples/full-cpp-mod``) instead:

    cmake -S . -B build-arm64-v8a -G Ninja \\
          -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \\
          -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared
    cmake --build build-arm64-v8a --target levi_package levi_verify

Typical usage:

    python3 scripts/build_android.py                          # build + package + verify
    python3 scripts/build_android.py --ndk /path/to/ndk       # explicit NDK
    python3 scripts/build_android.py --verify-only build-arm64-v8a/x.levipack

Exit codes: 0 success, 1 build failure, 2 verification failure, 3 environment error.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PACKAGER = ROOT / "scripts" / "package_levipack.py"

DEFAULT_NDK_VERSION = "28.2.13676358"
NDK_VERSION_CANDIDATES = ("28.2.13676358", "28.1.13356709", "28.0.13004108", "27.2.12479018", "27.1.12297006", "27.0.12077973", "26.3.11579264", "25.2.9519653")


def fail(message: str, code: int = 3) -> "NoReturn":  # type: ignore[name-defined]
    print(f"error: {message}", file=sys.stderr)
    raise SystemExit(code)


def log(message: str) -> None:
    print(f"[build] {message}", flush=True)


def find_host_tool(name: str) -> str | None:
    return shutil.which(name)


def resolve_ndk(explicit: str | None) -> Path:
    candidates: list[Path] = []
    if explicit:
        candidates.append(Path(explicit))
    for variable in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "NDK_HOME", "ANDROID_NDK"):
        value = os.environ.get(variable)
        if value:
            candidates.append(Path(value))
    for variable in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        value = os.environ.get(variable)
        if not value:
            continue
        sdk = Path(value)
        for version in NDK_VERSION_CANDIDATES:
            candidates.append(sdk / "ndk" / version)
        ndk_root = sdk / "ndk"
        if ndk_root.is_dir():
            candidates.extend(sorted((p for p in ndk_root.iterdir() if p.is_dir()), reverse=True))
        candidates.append(sdk / "ndk-bundle")
    for candidate in candidates:
        if (candidate / "build" / "cmake" / "android.toolchain.cmake").is_file():
            return candidate.resolve()
    fail(
        "Android NDK not found. Install NDK r28 ("
        f"{DEFAULT_NDK_VERSION}) and set ANDROID_NDK_HOME, or pass --ndk <path>."
    )


def run(command: list[str], *, cwd: Path = ROOT) -> None:
    log(" ".join(command))
    completed = subprocess.run(command, cwd=cwd)
    if completed.returncode != 0:
        raise SystemExit(completed.returncode)


def configure(ndk: Path, build_dir: Path, generator: str | None, extra: list[str]) -> None:
    cmake = find_host_tool("cmake") or fail("cmake not found on PATH (install cmake >= 3.22).")
    toolchain = ndk / "build" / "cmake" / "android.toolchain.cmake"
    command = [
        cmake,
        "-S",
        str(ROOT),
        "-B",
        str(build_dir),
        "-DCMAKE_TOOLCHAIN_FILE=" + str(toolchain),
        "-DANDROID_ABI=arm64-v8a",
        "-DANDROID_PLATFORM=android-28",
        "-DANDROID_STL=c++_shared",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    if generator:
        command.extend(["-G", generator])
    elif find_host_tool("ninja"):
        command.extend(["-G", "Ninja"])
    command.extend(extra)
    run(command)


def build(build_dir: Path) -> None:
    cmake = find_host_tool("cmake") or fail("cmake not found on PATH.")
    run([cmake, "--build", str(build_dir), "--target", "levi_package", "--target", "levi_verify"])


def verify(package: Path) -> None:
    run([sys.executable, str(PACKAGER), "verify", str(package)])


def find_package(build_dir: Path) -> Path:
    packages = sorted(build_dir.glob("*.levipack"))
    if not packages:
        fail(f"no .levipack produced in {build_dir}", 1)
    return packages[-1]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ndk", help="path to the Android NDK (default: discover from the environment)")
    parser.add_argument("--build-dir", help="build directory (default: build-arm64-v8a)")
    parser.add_argument("--generator", help="CMake generator (default: Ninja when available)")
    parser.add_argument("--clean", action="store_true", help="remove the build directory first")
    parser.add_argument("--verify-only", metavar="LEVIPACK", help="only verify an existing .levipack")
    parser.add_argument(
        "-D",
        dest="defines",
        action="append",
        default=[],
        metavar="VAR=VALUE",
        help="extra CMake cache definition (repeatable)",
    )
    args = parser.parse_args(argv)

    if args.verify_only:
        verify(Path(args.verify_only).resolve())
        return 0

    build_dir = Path(args.build_dir).resolve() if args.build_dir else ROOT / "build-arm64-v8a"
    if args.clean and build_dir.exists():
        shutil.rmtree(build_dir)

    ndk = resolve_ndk(args.ndk)
    log(f"using NDK {ndk}")

    configure(ndk, build_dir, args.generator, args.defines)
    build(build_dir)

    package = find_package(build_dir)
    verify(package)
    log(f"package: {package}")
    log(f"library: {build_dir}/libTickCommand.so")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
