# Tick Command — build, package and install

`TickCommand` is a **LeviLauncher Android native mod** (`preload-native`) for Minecraft
Bedrock Edition. It is built with the Android NDK (Clang, C++20, CMake), loaded by the
LeviLauncher Preloader (`libpreloader.so`) and distributed as a `.levipack`.

| Property | Value |
| --- | --- |
| Platform | Android |
| ABI | `arm64-v8a` only |
| Language | C++20 |
| Build system | CMake 3.22+ / Ninja |
| NDK | r28 (`28.2.13676358`), Clang, `ANDROID_PLATFORM=android-28` |
| STL | `c++_shared` (`libc++_shared.so`, API namespace `__ndk1`) |
| Preloader SDK | `LiteLDev/preloader-android` tag `0.2.2` (headers only, for ABI checks) |
| Native library | `libTickCommand.so` |
| Package | `TickCommand-1.0.4-arm64-v8a.levipack` |

---

## 1. Install (players)

**Automatic (recommended)**

1. Open LeviLauncher on the Android device.
2. Download `TickCommand-1.0.4-arm64-v8a.levipack`
   ([latest release](https://github.com/Thakurlavish0/Java-tick-command/releases/latest))
   or take it from the `TickCommand-levipack` GitHub Actions artifact.
3. Import the file: LeviLauncher → mods/import, and pick the `.levipack`.
   The launcher unpacks it into the selected game version's `mods/` directory as
   `mods/TickCommand/`.
4. Enable **Tick Command** in the mod list, then launch the world.

**Manual**

Unzip the `.levipack` (it is a plain ZIP) into the version's mods directory so that the
layout is exactly:

```
<mods>/TickCommand/
├── manifest.json
├── libTickCommand.so
├── icon.png
├── LICENSE
└── package-license.json
```

`manifest.json` must sit next to `libTickCommand.so`; the Preloader resolves the `.so`
relative to it. Do **not** put a second `.so` inside that directory — the launcher
importer rejects packages with more than one shared object.

**Requirements**

* 64-bit Android device (arm64-v8a). armeabi-v7a is not supported by this mod.
* A LeviLauncher build that ships the Preloader with the `0.2.2` public SDK surface
  (`pl::memory::hook` / `pl::memory::unhook`) and supports `preload-native` imports.
* Minecraft Bedrock `1.26.60*` / `26.60*`, `1.26.62*` / `26.62*` and `1.26.66*` / `26.66*` as
  declared in `manifest.json` (each game build ships its own hook signature set). The mod
  locates its hooks by signature scanning, not by fixed offsets, but the signatures and
  the internal structure offsets in `include/tickcommand/Layout.hpp` are version
  specific: on other versions the mod logs failures and stays inert instead of
  corrupting the game. Adjust `minecraft_versions` only after re-validating signatures.

**Usage in game:** `/tick query`, `/tick rate <1..10000>`, `/tick freeze`,
`/tick unfreeze`, `/tick step [time|stop]`, `/tick sprint [time|stop]`.

---

## 2. Build (developers)

### Prerequisites

* Android NDK r28 — `ANDROID_NDK_HOME` must point at it (any NDK ≥ r26 works, the
  workflow pins r28).
* CMake ≥ 3.22, Ninja, Python 3.8+, and `readelf` (binutils) for verification.
* Network access on the first configure: the SDK headers and fmt headers are fetched
  from GitHub into the build directory (no submodules, nothing vendored).

### One command

```bash
export ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/28.2.13676358
./scripts/build_android.sh            # add --clean for a full rebuild
```

This runs `scripts/build_android.py`, which configures CMake with the NDK toolchain,
builds the `levi_package` target and then the `levi_verify` target.

### Explicit CMake

```bash
cmake -S . -B build-arm64-v8a -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm64-v8a --target levi_package
cmake --build build-arm64-v8a --target levi_verify
```

### Outputs

```
build-arm64-v8a/libTickCommand.so                            # stripped ARM64 shared object
build-arm64-v8a/TickCommand-1.0.4-arm64-v8a.levipack         # installable package
```

### CMake options

| Option | Default | Meaning |
| --- | --- | --- |
| `MOD_ID` | `TickCommand` | runtime mod id (package directory name) |
| `MOD_VERSION` | `1.0.4` | manifest version |
| `MOD_LIBRARY_NAME` | `TickCommand` | produces `lib<TickCommand>.so` |
| `TICKCOMMAND_PRELOADER_TAG` | `0.2.2` | Preloader SDK tag used for the ABI check |
| `TICKCOMMAND_PRELOADER_SDK_DIR` | *(empty)* | use a local preloader-android checkout |
| `TICKCOMMAND_PRELOADER_FMT_INCLUDE` | *(empty)* | use a local fmt include directory |
| `TICKCOMMAND_REQUIRE_PRELOADER_SDK` | `ON` | fail instead of skipping the ABI static checks |

Only one ABI can be built: the mod reads 64-bit Minecraft structures and `Native.hpp`
statically asserts `sizeof(void*) == 8`, `sizeof(std::string) == 24`, etc.

---

## 3. Package format, verified against the real loaders

The layout is not guessed; it was checked against:

* `org.levimc.launcher.core.mods.FileHandler` (LiteLDev/LeviLaunchroid) — the importer
  requires one `manifest.json`, at most one `.so` in the package, and unpacks it as
  `<mods>/<id>/`;
* `pl::internal::mod::parseModDirectory` (LiteLDev/preloader-android) — `type` must be
  `preload-native`, `entry` must be a safe relative path to an existing `.so`, and
  `icon`, when present, must exist inside the mod directory.

`scripts/package_levipack.py` therefore writes a **flat** archive:

| Entry | Purpose |
| --- | --- |
| `manifest.json` | runtime manifest (`type: preload-native`, `entry: libTickCommand.so`) |
| `libTickCommand.so` | the compiled arm64-v8a mod |
| `icon.png` | copied from `resources/pack_icon.png` |
| `LICENSE` | GPL-3.0-or-later notice + third-party notices |
| `package-license.json` | machine readable license/build provenance records |

The project `manifest.json` is metadata (id/description/license/`minecraft_versions`);
the packager derives the runtime manifest from it and enforces that `entry` matches the
compiled file name. `verify` re-checks ZIP integrity, the manifest schema, the entry
name, the icon, ELF class/machine/type, the five lifecycle exports, the `DT_NEEDED` list
and that no Minecraft or loader binary is inside the package.

---

## 4. Tests

```bash
python3 scripts/run_tests.py
TICKCOMMAND_TEST_LIBRARY=build-arm64-v8a/libTickCommand.so python3 scripts/run_tests.py
python3 scripts/package_levipack.py verify build-arm64-v8a/TickCommand-1.0.4-arm64-v8a.levipack
```

`tests/test_packaging.py` covers manifest validation, ELF architecture checks, package
layout, rejection of forbidden payloads (e.g. `libminecraftpe.so`) and a full
package → verify round trip against the compiled library.

---

## 5. Continuous integration

`.github/workflows/build.yml` runs on pushes, pull requests, `v*` tags and manually. It
installs NDK r28 + Ninja from the runner's Android SDK, runs the tests, builds and
verifies the package, prints the ELF/package inspection into the log, uploads
`TickCommand-levipack`, `TickCommand-arm64-v8a-so` and `build-log` artifacts, publishes
the `.levipack` to a GitHub Release on a `v*` tag, and posts the build summary (or the
failure tail) as a pull-request comment.

---

## 6. What was changed, and what was not

Unchanged: the mod implementation (`src/main.cpp`, `src/native/*`, `src/runtime/*`,
`src/tick/*`) is the original code — hook targets, signature patterns, structure offsets
and command logic were not rewritten, and the runtime still resolves the Preloader hook
API with `dlopen`/`dlsym`. Upstream source drops are applied file-by-file, verbatim:
`Layout.hpp`/`Image.cpp` from `TickCommand26.60 fixed.zip`, `Patterns.hpp` from
`TickCommand_26.62.zip`, `Sound.hpp`/`Sound.cpp`/`Runtime.cpp` from
`TickCommand_26.66_sound.zip`, and `Native.hpp`/`Patterns.hpp`/`Image.cpp`/
`Runtime.hpp`/`Runtime.cpp` from `TickCommand_26.66_particles.zip`.

Changed: the build system (xmake → CMake, matching the official template), the manifest
contract (`entry`/`icon` now match the actual files, author includes Lavish Thakur),
the packaging script and the CI. Additional file: `src/runtime/SdkCompat.cpp`, which adds
compile-time-only assertions that the hand-written ABI matches Preloader SDK `0.2.2`.

### Sound scaling (26.66)

The 26.66 sound drop adds an optional FMOD pitch-scaling component. It hooks
`FMOD::ChannelControl::setPitch` and `FMOD::System::playSound` **by mangled symbol name**
inside the already-loaded `libfmod.so` — no build-specific signature — and rescales live
channels whenever the tick rate changes, so slowed ticks also slow the sound. It is
entirely best-effort: if `libfmod.so` is not loaded or the symbols are missing, the mod
logs a warning and keeps working without sound scaling.

### Particle-time scaling (26.66)

The particles drop adds a 25th, **optional** signature entry, `Entry::ParticleUpdate`
(`void(void*, float delta, bool)`), and scales the per-frame particle delta by the same
pace as the sound pitch — so particles freeze (`scale 0`) while ticks are frozen and slow
down with a reduced tick rate. The entry is optional by design: if the signature does not
match exactly once, or the extra guard (delta captured via `fmov s0, w0` plus the `+0xb8`
load) does not hold, the entry is dropped with a warning and only particle scaling is
lost. `setPace(sound, particles)` keeps both in sync from the timer path and resets both to
`1.0` on disable/teardown.

See `BUILD_VERIFICATION.md` for the recorded verification results and the remaining
limitations.
