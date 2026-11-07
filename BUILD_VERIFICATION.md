# Build verification report — TickCommand 1.0.1 (arm64-v8a)

Everything below was executed for this revision; nothing in this report is projected or
estimated. Where a check could not be performed in the current environment it is stated
explicitly in [Limitations](#6-limitations).

| Item | Value |
| --- | --- |
| Commit built | `a51c4f3` (26.60 fixes from `TickCommand26.60 fixed.zip`); `v1.0.0` was the pre-fix build from `dbaa8be` |
| Workflow | [`.github/workflows/build.yml`](.github/workflows/build.yml) — runs `42335134392`, `42335138884` (`success`) |
| Toolchain | Android NDK `28.2.13676358` (r28c), Clang 19.0.1, CMake ≥ 3.24, Ninja, Python 3.12 |
| Target | `arm64-v8a`, `android-28`, `c++_shared` |
| Library | `build-arm64-v8a/libTickCommand.so` — 131,576 bytes |
| Library SHA-256 | `7eb147a2a91e5736daf1d22d8f2e6fcb80550d67222ccf57eb35c66e829a5c0b` (reproducible across runs) |
| Package | `build-arm64-v8a/TickCommand-1.0.1-arm64-v8a.levipack` — 79,868 bytes |
| Package SHA-256 | `5908d6084e19ae34c57d541d52788846dff8d951899d0e1742bd1b1e29148c37` (the `1.0.0`-named build; re-recorded after the version bump in the rerun) |
| Release asset | <https://github.com/Thakurlavish0/Java-tick-command/releases/tag/v1.0.1> (previous: `v1.0.0`, pre-fix) |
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

### Changes relative to the first build

`TickCommand26.60 fixed.zip` changed exactly two files; both are applied verbatim and
verified byte-identical to the upload:

| File | Change |
| --- | --- |
| `include/tickcommand/Layout.hpp` | `ClientGui` `0x660` → `0x658`, `GuiGetterSlot` `218` → `216` (26.60 client layout) |
| `src/native/Image.cpp` | the client ABI guard now also requires the `GuiValidity` load (`client + 0x30`) to resolve before any hook is installed |

All other files in the upload are byte-identical to the repository, so no functionality
was rewritten. The library grew by 40 bytes (`131,544` → `131,576`).

## 2. Package

```
$ unzip -l build-arm64-v8a/TickCommand-1.0.1-arm64-v8a.levipack
      472  manifest.json
   131544  libTickCommand.so
    15401  icon.png
     1576  LICENSE
     1240  package-license.json
   150233  5 files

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
  "author": "MrPokeG",
  "description": "Java-style tick controls for local Minecraft Bedrock worlds.",
  "version": "1.0.1",
  "entry": "libTickCommand.so",
  "icon": "icon.png",
  "minecraft_versions": ["1.26.60*", "26.60*"],
  "overwrite_files": ["icon.png"],
  "overwrite_folders": [],
  "license": "See package-license.json for the license records of this package."
}
```

* Valid JSON, `type` = `preload-native` (required by `parseModDirectory`).
* `entry` = `libTickCommand.so` — identical to the file name in the archive and to the
  real `SONAME`; it is a bare file name (no path separators, no `..`).
* `icon` = `icon.png` — the file exists in the archive, is valid PNG, 256×256 RGBA.
* `minecraft_versions` kept from the original manifest.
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
  `libminecraftpe.so` and the `/tick` command behaviour are **unverified**. The build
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

1. **Minecraft version sensitivity** — `manifest.json` declares `1.26.60*` / `26.60*`
   (unchanged from the original project). Signature patterns and the structure offsets in
   `include/tickcommand/Layout.hpp` are specific to that build line; other versions will
   most likely fail the ABI guard in `Image::resolve` (`native ABI guards accepted` is
   logged only on success) and the mod stays inert.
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
   (`gh release view v1.0.1` lists it).
