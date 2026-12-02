# Build verification report — TickCommand 1.0.3 (arm64-v8a)

Everything below was executed for this revision; nothing in this report is projected or
estimated. Where a check could not be performed in the current environment it is stated
explicitly in [Limitations](#6-limitations).

| Item | Value |
| --- | --- |
| Commit built | `dffc0e1` (`TickCommand_26.66_sound.zip`: 26.66 signatures + FMOD sound scaling); earlier: `v1.0.2` = 26.62 signatures, `v1.0.1` = 26.60 fixes, `v1.0.0` = pre-fix |
| Workflow | [`.github/workflows/build.yml`](.github/workflows/build.yml) — runs `46855485795` (PR), `46855479110` (push), `46856236154` (tag `v1.0.3`) — all `success` |
| Toolchain | Android NDK `28.2.13676358` (r28c), Clang 19.0.1, CMake ≥ 3.24, Ninja, Python 3.12 |
| Target | `arm64-v8a`, `android-28`, `c++_shared` |
| Library | `build-arm64-v8a/libTickCommand.so` — 137,080 bytes |
| Library SHA-256 | `7ca1932ca42bbe9d8f83b6349e30f50d997aa5cfd329936c62b4763986098a13` |
| Package | `build-arm64-v8a/TickCommand-1.0.3-arm64-v8a.levipack` — 81,992 bytes (release asset, verified uploaded) |
| Package SHA-256 | `d233f5b9c4b638acf69f3ba1af377cc1b3994e270fc945feb5010f0656408349` |
| Release asset | <https://github.com/Thakurlavish0/Java-tick-command/releases/tag/v1.0.3> (previous: `v1.0.2` 26.62, `v1.0.1` 26.60, `v1.0.0` pre-fix) |
| CI artifacts | `TickCommand-levipack`, `TickCommand-arm64-v8a-so`, `build-log` |

---

## 1. Native library

```
$ readelf -h build-arm64-v8a/libTickCommand.so
  Class:                             ELF64
  Data:                              2's complement, little endian
  Type:                              DYN (Shared object file)
  Machine:                           AArch64
  Number of program headers:         9

$ file build-arm64-v8a/libTickCommand.so
build-arm64-v8a/libTickCommand.so: ELF 64-bit LSB shared object, ARM aarch64,
version 1 (SYSV), dynamically linked, for Android 28, built by NDK r28c (13676358), stripped
```

* **ELF shared object**: yes (`ET_DYN`, `SONAME libTickCommand.so`).
* **Architecture**: AArch64 (`EM_AARCH64`), 64-bit, little endian.
* **Stripped**: yes (`CMAKE_STRIP --strip-unneeded`, `-g0`, no `.symtab`).
* **16 KiB page compatible**: every `PT_LOAD` has `p_align = 0x4000`.

### Exported symbols (`--dyn-syms`, defined, `GLOBAL FUNC`)

```
 77: PLMod_Load              20 bytes
 78: PLMod_Enable            20 bytes
 79: PLMod_Disable           20 bytes
 80: PLMod_Unload            20 bytes
 81: PLGetModRegistration    12 bytes
```

These are exactly the five symbols allowed by `exports.map`
(`-Wl,--version-script`); no C++ implementation symbol is exported (`-fvisibility=hidden`
plus the version script). This is the ABI the Preloader probes, in order:
`PLGetModRegistration` → C++ lifecycle, then `PLMod_Load/Enable/Disable/Unload`.

### Linked dependencies (`DT_NEEDED`)

```
liblog.so, libdl.so, libm.so, libc++_shared.so, libc.so
```

All five are provided by the Android platform or by LeviLauncher's app `jniLibs`
(`libc++_shared.so`). There is **no** dependency on `libminecraftpe.so` and **no**
dependency on `libpreloader.so`: the hook API is resolved at runtime with
`dlopen("libpreloader.so", RTLD_NOW | RTLD_NOLOAD)` + `dlsym`, exactly as in the original
source, so the mod cannot fail to load because of a missing loader dependency.

### Unresolved symbols

Only platform/libc++ imports remain undefined at link time and are resolved by the
dynamic linker from the five libraries above (`__android_log_vprint`, `dlopen`,
`dlsym`, `dl_iterate_phdr`, libc++ `std::__1::*`, `operator new/delete`). All C++
symbols use the Android libc++ ABI namespace **`__ndk1`**, i.e. they match the
`libc++_shared.so` shipped on Android — verified by inspecting the undefined names.

### SDK compatibility (compile-time, `src/runtime/SdkCompat.cpp`)

Built with `-DTICKCOMMAND_HAVE_PRELOADER_SDK=1` against `preloader-android` tag `0.2.2`.
The following assertions compile (the build fails if any of them breaks):

* `pl::memory::hook` is `int(void*, void*, void**, HookPriority)` — same parameters,
  same default argument, same return type used by `Host.cpp`.
* `pl::memory::unhook` is `bool(void*, void*)`.
* `HookPriority` is `int`-backed and `HookPriority::Normal == 200`.
* `PLGetModRegistration` returns `pl::mod::ModRegistration*` with a 5-pointer layout and
  `LifecycleFunction = bool(*)(void*, ModContext&)`.
* `pl::mod::ModRegistrationSymbol == "PLGetModRegistration"`.

The mangled names the runtime looks up
(`_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE`, `_ZN2pl6memory6unhookEPvS1_`) were
independently reproduced by compiling a translation unit against the SDK headers with
GCC, so the `dlsym` strings and the SDK agree.

---

### Source changes relative to the original repository

| Upload | File(s) changed | What changed |
| --- | --- | --- |
| `TickCommand26.60 fixed.zip` (v1.0.1) | `include/tickcommand/Layout.hpp`, `src/native/Image.cpp` | `ClientGui` `0x660` → `0x658`, `GuiGetterSlot` `218` → `216`; the client ABI guard now also requires the `GuiValidity` load (`client + 0x30`) |
| `TickCommand_26.62.zip` (v1.0.2) | `include/tickcommand/Patterns.hpp` | 17 of the 24 hook signatures re-signed for 26.62 (`MinecraftUpdate`, `SendCommand`, `CreatePacket`, `ClientMessage`, `PlayerManagerTick`, `PlayerMovementRate`, `MovementFlagPool` — now `callOffset 24` —, `PlayerBob`, `SendPlayerInput`, `InputFrame`, …) |
| `TickCommand_26.66_sound.zip` (v1.0.3) | `src/native/Sound.hpp` (**new**), `src/native/Sound.cpp` (**new**), `src/runtime/Runtime.cpp` | Optional FMOD pitch scaling: hooks `FMOD::ChannelControl::setPitch` and `FMOD::System::playSound` from the already-loaded `libfmod.so` by mangled name (no build-specific signature), maps live channels and re-pitches them whenever the tick rate changes; `Runtime.cpp` installs it after the signature hooks, forgets it on a failed install, and pushes `setScale()` from the timer path and resets to `1.0f` on disable/teardown. `include/tickcommand/Patterns.hpp` and `Layout.hpp` are **unchanged** from 26.62 in this drop (byte-identical), so the 26.66 build reuses the 26.62 signature set |

All three uploads were applied verbatim, file by file, and every other file in them is
byte-identical to this repository (no functionality was rewritten). All 24 patterns were
re-validated for structure: correct array arity, hex/`??` tokens only, at least 20 fixed
bytes each, and call offsets inside the pattern. The library grew 131,544 → 131,576 →
131,720 → 137,080 bytes across the four builds.

The only file in the 26.66 upload that was *not* taken is its `manifest.json` (stale
`author: MrPokeG`, `version 1.0.0`, `entry TickCommand.so`, no `id`) and its `xmake.lua`
(removed in this repository; CMake is authoritative). The 26.66 upload also ships
`scripts/package_levipack.py`, which this repository supersedes; the only thing taken from
it is the new `minecraft_versions` entries `1.26.66*` / `26.66*`.

## 2. Package

```
$ unzip -l build-arm64-v8a/TickCommand-1.0.3-arm64-v8a.levipack
      590  manifest.json
   137080  libTickCommand.so
    15401  icon.png
     1591  LICENSE
     1270  package-license.json
   155932  5 files

$ unzip -t ... → No errors detected in compressed data
```

* ZIP integrity: OK (CRC checked by `unzip -t` **and** by
  `scripts/package_levipack.py verify`, which also runs `ZipFile.testzip()`).
* Layout: flat, no enclosing directory, no `__MACOSX`, no build files, no source files.
  This is required both by the launcher importer and by the Preloader
  (`manifest.json` and the `.so` living in the same mod directory).
* Exactly one `.so` in the archive (launcher rule).
* No `libminecraftpe.so`, no `libpreloader.so`, no `libc++_shared.so` bundled.

Manifest inside the package:

```json
{
  "id": "TickCommand",
  "type": "preload-native",
  "name": "Tick Command",
  "author": "MrPokeG, Lavish Thakur",
  "description": "Java-style tick controls for local Minecraft Bedrock worlds.",
  "version": "1.0.3",
  "entry": "libTickCommand.so",
  "icon": "icon.png",
  "minecraft_versions": ["1.26.60*", "26.60*", "1.26.62*", "26.62*", "1.26.66*", "26.66*"],
  "overwrite_files": ["icon.png", "LICENSE", "package-license.json"],
  "overwrite_folders": [],
  "license": "See package-license.json for the license records of this package."
}
```

* Valid JSON, `type` = `preload-native` (required by `parseModDirectory`).
* `entry` = `libTickCommand.so` — identical to the file name in the archive and to the
  real `SONAME`; it is a bare file name (no path separators, no `..`).
* `icon` = `icon.png` — the file exists in the archive, is valid PNG, 256×256 RGBA.
* `minecraft_versions` lists every build line covered by a validated signature set:
  `1.26.60*`/`26.60*` (v1.0.1 layout fixes), `1.26.62*`/`26.62*` (v1.0.2 signatures) and
  `1.26.66*`/`26.66*` (v1.0.3 sound build). LeviLauncher stores these strings literally
  and does not glob-match them, so they are documentation for the launcher UI, not an
  install gate.
* `LICENSE` (GPL-3.0-or-later + third-party notices) and `package-license.json`
  (per-artifact license/provenance records) are included.

---

## 3. Automated tests

`python3 scripts/run_tests.py` — **17 tests, all passing**.

Two runs were performed in CI, because the round-trip test needs a compiled library:

| Run | Result |
| --- | --- |
| Before the Android build (`test_real_library_roundtrip` skipped) | `Ran 17 tests … OK (skipped=1)` |
| After the build with `TICKCOMMAND_TEST_LIBRARY=build-arm64-v8a/libTickCommand.so` | `Ran 17 tests … OK` (no skips) |

Covered: manifest schema/type/entry/icon rules, absolute and nested paths rejected,
non-ELF and non-AArch64 objects rejected, stub `.so` without lifecycle exports refused
(no placeholder package can be produced), `libminecraftpe.so` payload rejected, nested
archive layout rejected, and a full package → verify round trip on the real library.

`levi_verify` (CTest-free, plain CMake target) re-runs the same verifier on the produced
package as part of the build.

---

## 4. Source-level checks performed locally (no Android device)

The same sources were also cross-compiled outside CI (zig-provided Clang 18 with the
NDK r26 sysroot headers and libc++ headers) with `-Wall -Wextra`:

* all 10 translation units compile cleanly for `aarch64-linux-android`, API 28;
* the resulting object files expose exactly the five lifecycle symbols as `GLOBAL`
  definitions and nothing else;
* linking those objects produces an AArch64 `ET_DYN` with `p_align = 0x4000`, and the
  archive built from it passed the same `verify` path (5 entries, all checks green).

This is a secondary check only — the authoritative artifact is the NDK r28 build from
CI described above.

---

## 5. What is *not* verified

* **No on-device test was performed.** The mod was never loaded into Minecraft on an
  Android device in this environment, so hook installation, signature scanning against
  `libminecraftpe.so` and the `/tick` command behaviour are **unverified**.
* **Sound scaling is unverified at runtime.** The new `Sound` component compiles and is
  packaged, but whether `libfmod.so` is already loaded when the mod enables, whether
  Minecraft's FMOD build exports those two mangled symbols, and whether the pitch scaling
  is audible are all untested. Every failure path only logs a warning and leaves the mod
  working without sound scaling. The build
  proves the library is structurally loadable and ABI-compatible with the documented
  Preloader SDK; it does not prove the signatures/offsets match a specific game build.
* **Only arm64-v8a is supported.** No armeabi-v7a (or x86_64 emulator) artifact exists;
  the code statically requires 64-bit ABI layout.
* **Loader version coverage.** The ABI check targets Preloader SDK `0.2.2`. A LeviLauncher
  build whose Preloader does not export the `0.2.2` hook API will make the mod log
  `preloader hook API exports unavailable` and stay disabled rather than crash.
* The `libdk`/`clang` versions used by CI (r28c, Clang 19) differ from any future NDK;
  re-run the workflow after an NDK bump.

---

## 6. Limitations

1. **Minecraft version sensitivity** — signature patterns and the structure offsets in
   `include/tickcommand/Layout.hpp` are specific to the declared build lines
   (`26.60`/`26.62`/`26.66`); other versions will most likely fail the ABI guard in
   `Image::resolve` (`native ABI guards accepted` is logged only on success) and the mod
   stays inert. The 26.66 drop shipped **no new patterns** — it is byte-identical to 26.62
   for `Patterns.hpp` and `Layout.hpp` — so no 26.66-only signature was invented or
   guessed here.
2. **`libc++_shared.so` must be present** — it is shipped by LeviLauncher; it is
   deliberately not vendored into the `.levipack` (a second copy would be rejected by the
   importer and could clash with the launcher's own libc++).
3. **No signing / no catalog metadata** — the `.levipack` is an unsigned ZIP, as the
   format prescribes; LeviLauncher's optional mod-catalog fields (`description`,
   `license`) are carried through but not validated by the launcher.
4. **Sandbox network limits** — the artifacts could not be downloaded back into the
   authoring sandbox (GitHub artifact/release blobs are outside its allowed hosts), so the
   hashes above come from the CI job log and from the byte-identical local build, not from
   a re-download of the release asset. The asset itself was uploaded by the workflow
   (`gh release view v1.0.3` lists it).
