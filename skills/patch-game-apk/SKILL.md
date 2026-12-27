---
name: patch-game-apk
description: Put Robian Game Turbo's graphics engine and in-game menu inside a game's APK. Use for patching an APK or a split game, signing and checking the result; not for building the app or the Magisk module.
---

# Patching a game's APK

A provider added to the game's manifest is created before the game's code. It loads the engine, which hooks OpenGL ES and Vulkan and reads the game's settings. Only patch a game the user has the right to change.

## The tool

```bash
python3 tools/apk_patch/patch_apk.py game.apk [output.apk]
python3 tools/apk_patch/patch_apk.py game.apks              # also .apkm and .xapk
python3 tools/apk_patch/test_patch.py
```

Everything else is in [`tools/apk_patch/README.md`](../../tools/apk_patch/README.md).

## Rules
- **One engine**: built from `engine/SOURCES.txt` on every run. Do not copy engine files or add code for one game.
- **One menu**: it is the app's own, taken from the app's last build. If the app's sources changed since, the tool builds the app first.
- **Two implementations**: the app's "Patch a game" (`app/.../core/patch`) does the same work. Change both together.
- **The original APK**: an APK that already has the engine is refused, unless `--replace-engine` is passed.
- **One signing key**: Android only updates an installed game signed with the same key, and uninstalling deletes its saves.
- **Online games**: patching can get the account banned. Do not get around signature or integrity checks.

## Checking the result
- A patched and signed APK is not a tested one: say so if the game was not installed and run.
- In the game, read the log with the `RobianGameTurbo` and `FrameGen` tags.
