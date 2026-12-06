#!/usr/bin/env bash
# Convenience wrapper: build libTickCommand.so, produce TickCommand.levipack and
# verify it. Requires an Android NDK (r28 preferred) and CMake >= 3.22 + Ninja.
#
#   ./scripts/build_android.sh                       # discover NDK from the environment
#   ANDROID_NDK_HOME=/opt/ndk ./scripts/build_android.sh
#   ./scripts/build_android.sh --clean -DTICKCOMMAND_REQUIRE_PRELOADER_SDK=OFF
#
# Any extra arguments are forwarded to scripts/build_android.py.
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
exec python3 "${script_dir}/build_android.py" "$@"
