# Engine inside a game's APK

Puts the shared graphics engine and an in-game menu into any game's APK, or into
a game split into several (`.apks`, `.apkm`, `.xapk`). The
patched game needs neither the app, nor the virtual environment, nor root.

```bash
tools/apk_patch/patch_apk.py game.apk               # writes game_turbo.apk beside it
tools/apk_patch/patch_apk.py game.apk other.apk --force
tools/apk_patch/patch_apk.py game.apks              # writes game_turbo.apks beside it
python3 tools/apk_patch/test_patch.py               # tests, no Android tools needed
```

Needs Python 3.9, a JDK, and the Android SDK with build-tools, a platform and the
NDK (`ANDROID_HOME`, or `sdk.dir` in `local.properties`). Signs with
`~/.android/debug.keystore`; another key: `--keystore`, `--alias` and the
password in `RGT_KEY_PASSWORD`. Use one key every time: Android only updates an
installed game signed with the same one, and uninstalling deletes its saves.

## Split games

The game stays split. Its base APK gets the menu and the manifest change, the
split with its libraries for each ABI gets the engine's, and every part is
signed with the one key, as Android demands. All else in the file, `.obb` data
included, is copied as it is.

Android does not open these files itself: install the result with an app for
split APKs, such as SAI, or unpack it and use `adb install-multiple`. Encrypted
`.apkm` files (the older kind) cannot be read.

## New features

The menu is built from [`settings.json`](../../shared/native/engine/settings.json),
beside the engine. Each group is a section in the bar at the side, with the
`icon` it names (drawn in `IconView.java`). Titles are string resources of the app (`@name`), so its
translations come along. Each run compares the file with the keys the engine
reads: an on/off key that is not described still gets a switch, under "New"; any
other is reported, as the script cannot know its range. The tests fail until it
is described. The engine itself is compiled from the current sources each run.

## What it changes

- `AndroidManifest.xml`: one provider for each process the game has activities
  in. Android creates it before the game's code, so the engine hooks the
  graphics calls before the first frame. The compiled file is edited directly.
- A DEX file (`java/`), the library for the ABIs the game has, and the menu.
- Everything else stays at its byte offset. The old signature goes.

Settings are kept for each game in its private files. The menu is a window of the
game's activity. Neither needs a permission.

## Limits

- ARM only, and the engine needs Android 7. A base APK of a split game alone is
  refused: pass the file with all parts.
- A game that checks its own signature may refuse to start. This tool does not
  get around that.
- At a lower resolution, touches of games that read them from their views are
  scaled by the size the engine sees the game draw at. Not tried in a game yet.
- Not in the menu, as they are the app's: the overview, device and GPU identity,
  DPI, touch sensitivity, CPU settings, the menu's looks, and
  every floating counter but FPS.
