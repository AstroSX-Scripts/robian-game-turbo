# AGENTS.md

## Build & Run

```bash
./gradlew assembleDebug              # app (includes the virtual environment native libs)
./gradlew buildModule                # Magisk/Zygisk module zip (release, arm64-v8a)
./gradlew buildModule -PmoduleAbi=armeabi-v7a
./gradlew buildModuleDebug           # module zip, debug
./gradlew test                       # unit tests (JVM)
tests/device/run.sh                  # on the phone (Termux): frame generation tests on its GPU, no app
```

`buildModule` runs `module/build.py` (needs Python 3, Android SDK/NDK, cmake, ninja; SDK from
`ANDROID_HOME` or `local.properties`).

Tests that must run on the phone itself live in `tests/device/` (CMake, label `device`; Gradle task
`framegenDeviceTests`, group `device`). See `tests/device/README.md`.

## Architecture

- **App**: module `:app` (Compose UI). Settings are written to `files/config/<package>` as Java `Properties`.
- **Virtual environment**: `third_party/blackbox/Bcore` (ndk-build, `Android.mk`), defines `RGT_TARGET_VIRTUAL=1`.
- **Magisk module**: `module/` (CMake, Zygisk API v4), defines `RGT_TARGET_MAGISK=1` (`-DRGT_TARGET=MAGISK`).
- **Shared graphics engine**: `shared/native/engine/` — ONE code base for both targets
  (GPU identity, reduced resolution, FPS caps, upscaler, FPS counter, motion blur, frame generation).
  - Never copy engine files per target. Both builds read the file list from `shared/native/engine/SOURCES.txt`.
  - `shared/native/rgt_target.h` selects the target and exposes **capability macros**
    (`RGT_HAS_LIVE_CONFIG_FILE`, `RGT_HAS_FPS_FILE`, `RGT_DOBBY_TYPED_HOOK`). Branch on capabilities, not on target names.
  - Control API is `rgt::engine` (`Engine.h`); hooks go through `Hook.h` (hides the two Dobby `DobbyHook` signatures).
  - No JNI in the engine. The JNI bridge lives in `Bcore/.../Utils/VirtualEngineJni.cpp`; the module host is
    `module/native/src/engine_host.cpp` (companion process reads the profile and sends it to the app process).
- Target-specific host services stay in their target (module: property/cpuinfo spoof, Java display hooks via lsplant;
  virtual: BlackBox hooks).
- No LSFG / NullFG anywhere; do not reintroduce them.

## Key Config

| Setting | Value |
|---|---|
| Gradle | 9.4.1 |
| AGP | 9.2.1 |
| Kotlin | 2.2.10 |
| minSdk | 23 |
| targetSdk / compileSdk | 36 |
| Java | 17 |

## Dependencies

Version catalog at `gradle/libs.versions.toml` — always add new deps there.

## Notes

- UI: non-virtual mode shows the same frame-generation/motion-blur/screen/GPU controls as virtual mode; only the
  launch button, session log and virtual-only items are hidden when virtual mode is off.
- Module settings are read when the game process starts (restart the game after changing them).
- Floating FPS counter reads `files/config/<pkg>.fps.<pid>` written by the module companion.

## Git

- Work on `dev`. Do not create new branches unless asked.
- Commit messages must be generic: describe the change, never name a branch (no "Merge branch 'x' into dev" style titles).
- Do not mention the session in commit messages: no `Claude-Session:` lines or session links.
