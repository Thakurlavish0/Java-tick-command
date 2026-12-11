# TickCommand

Java-style `/tick` controls (`rate`, `freeze`, `unfreeze`, `step`, `sprint`, `query`) for local Minecraft Bedrock 1.26.70 worlds on Android ARM64, with tick-scaled particles, FMOD audio pitch, and first-person item holding animation.

## Installation

1. Install LeviLauncher.
2. Download the latest `TickCommand.mcmod` release (or install via LeviMC / `lip`).
3. Import `TickCommand.mcmod` from LeviLauncher's mod manager and enable it.
4. Launch Minecraft 1.26.70 through LeviLauncher.

## Building

Build for Android ARM64:

```sh
xmake f -y -p android -a arm64-v8a -m release --ndk=/path/to/android-ndk-r28c --ndk_sdkver=28
xmake -r -y
```

The release build produces `TickCommand.so` and `TickCommand.mcmod` in `bin/android/`.
