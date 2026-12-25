# Robian Game Turbo

![Logo](https://github.com/YasserNull/logcat-live-wallpaper/blob/main/docs/images/logo.png)
<p align="center">
  <img src="https://img.shields.io/github/downloads/YasserNull/logcat-live-wallpaper/total?label=Downloads"/>
  <img src="https://img.shields.io/github/v/release/YasserNull/logcat-live-wallpaper?include_prereleases&label=Release"/>
  <img src="https://img.shields.io/badge/License-GPLv3-blue.svg"/>
</p>

## What is Robian Game Turbo
*Robian Game Turbo* is an Android game tuning app. It includes GPU controls and a BlackBox virtual app environment, along with a customizable Logcat live wallpaper.
## Features
- **Virtual Motion Blur:** Enable Motion Blur in a selected virtual application's settings, then press Start to restart it with the effect. The guest processes raw consecutive frames before EGL/Vulkan presentation using motion-estimation shaders from `skia-motion-blur`. The first prototype supports OpenGL ES 3 and compatible SDR Vulkan swapchains; unsupported formats, queues, and incremental Vulkan presentations retain their original frames. The effect is off by default and stored per application as `VIRTUAL_MOTION_BLUR`.
- **Flexible Permissions:** Works with Shizuku, Root, or even without any special permissions.
- **Highly Customizable:** Customize the background color or use a background image, choose where Logcat is displayed, change the font, adjust the text size, select the scrolling style and speed, customize text colors, and even fully customize the Logcat command (it can be replaced with any other command).
- **Optimized Performance:** The wallpaper automatically pauses when the screen is turned off or when you're using another app, helping reduce battery and memory usage.
## Screenshots
<p align="center">
  <img src="https://github.com/YasserNull/logcat-live-wallpaper/blob/main/docs/images/screenshot0.jpg" width="30%">
  <img src="https://github.com/YasserNull/logcat-live-wallpaper/blob/main/docs/images/screenshot1.jpg" width="30%">
  <img src="https://github.com/YasserNull/logcat-live-wallpaper/blob/main/docs/images/screenshot2.jpg" width="30%">
</p>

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

## Usage Tips
### Lock Screen
It’s better to use this wallpaper only on the lock screen, since using it on the home screen may cause visual clutter while using the device.
### Text Size
Use a larger text size. Smaller text shows more characters and lines on the screen, which can make the wallpaper look more cluttered.
### Scroll Speed
Use a low scroll speed, around `0.1` to `5`, because fast-moving text can make the wallpaper more distracting.
## Requirements
- **Android Version**: `6.0` or higher.
- **Shizuku or Root**: *Robian Game Turbo* can use Shizuku or Root permission to access the full Logcat output, but they are optional. The wallpaper still works without them with limited log access.
## Installation
You can download and install Shappky via one of the following methods:
**GitHub Releases**: Download the latest APK from the [Releases page](https://github.com/YasserNull/logcat-live-wallpaper/releases).
## License
Robian Game Turbo is licensed under the [GNU General Public License v3.0](LICENSE).
## Donate
If you want to support me, I would be very grateful. 

[**Ko-fi**](https://ko-fi.com/yassernull)
