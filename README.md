# Robian Game Turbo

<p align="center">
  <img src="https://img.shields.io/badge/License-GPLv3-blue.svg"/>
</p>

## What is Robian Game Turbo
*Robian Game Turbo* is an Android game tuning app. It includes GPU controls and a BlackBox virtual app environment.
## Features
- **Virtual Motion Blur:** Enable Motion Blur in a selected virtual application's settings, then press Start to restart it with the effect. The guest processes raw consecutive frames before EGL/Vulkan presentation using motion-estimation shaders from `skia-motion-blur`. The first prototype supports OpenGL ES 3 and compatible SDR Vulkan swapchains; unsupported formats, queues, and incremental Vulkan presentations retain their original frames. The effect is off by default and stored per application as `VIRTUAL_MOTION_BLUR`.

## Patching a Game's APK
**Patch a game** on the app's home screen (Android 8 and later) puts the graphics engine and the in-game menu into a copy of a game's APK, which it then installs or saves. The patched game needs neither this app, nor the virtual environment, nor root. On a computer, [`tools/apk_patch`](tools/apk_patch/README.md) does the same.

> [!WARNING]
> This feature is meant only for:
> - offline games,
> - games that do not check their own signature,
> - open-source games,
> - launchers.
>
> Do not use it on online or competitive games: a patched APK has another signature and changed graphics calls, which can get your account banned. It does not get around signature checks or any other protection, so a game that has them may refuse to start.
>
> The patched game does not install over the original. Uninstalling the original deletes its saves, so back them up first. Patch only games you have the right to modify, and do not share the patched APK unless the game's license allows it.

## Requirements
- **Android Version**: `6.0` or higher.
- **Shizuku or Root**: optional. Shizuku gives the virtual session log the full logcat of every process; root is used for CPU tuning.
## License
Robian Game Turbo is licensed under the [GNU General Public License v3.0](LICENSE).
## Donate
If you want to support me, I would be very grateful. 

[**Ko-fi**](https://ko-fi.com/yassernull)
