# Robian Game Turbo
![Logo](docs/images/logo.png)
<p align="center">
  <img src="https://img.shields.io/github/downloads/YasserNull/robian-game-turbo/total?label=Downloads"/>
  <img src="https://img.shields.io/github/v/release/YasserNull/robian-game-turbo?include_prereleases&label=Release"/>
  <img src="https://img.shields.io/badge/License-GPLv3-blue.svg"/>
</p>

## What is Robian Game Turbo?
*Robian Game Turbo* is an Android app that makes games run and look better. It adds frame generation, upscaling, anti-aliasing, image filters and on-screen counters to a game, and lets you change the resolution, frame rate and device identity the game sees, all per game.

## How does Robian Game Turbo work?
*Robian Game Turbo* puts its own graphics engine inside the game's process, between the game and OpenGL ES or Vulkan. The same engine reaches a game in one of three ways:

1. **Virtual environment**: the game runs inside the app, in a BlackBox virtual environment. No root is needed. Android 7.0 or higher.
2. **Magisk module**: a Zygisk module applies the game's settings to the normal, installed game. Root is needed.
3. **Patched APK**: the engine and the in-game menu are put into a copy of the game's APK, which then runs on its own. See [Patching a game's APK](#patching-a-games-apk).

## Features

- **Frame Generation**: Generates frames between the game's own, up to x16, with a cap on the total frame rate, Quality and Game first modes, and an experimental hardware motion search on Adreno 7xx GPUs. Android 8.0 or higher.
- **Frame Blending**: Merges the frames above the screen's refresh rate into the one it shows.
- **Upscaler**: Lowers the game's resolution and scales it back up with Snapdragon GSR, Snapdragon GSR with edge direction, or nearest for pixel-art games.
- **Anti-Aliasing**: FXAA or SMAA after the game draws, and a lower MSAA than the game asks for.
- **Texture Quality**: Texture filtering, anisotropic filtering and mipmap LOD bias.
- **Motion Blur**: Blur along the motion between frames.
- **Filters**: Filter profiles with Exposure, Contrast, Saturation, Vibrance, Temperature, Tint, Shadows, Highlights, Hue, Color balance and HSL for six colors.
- **Screen**: Resolution, refresh rate, DPI, game frame rate limit and low latency.
- **HUD**: Floating counters for FPS, generated frames, frame time, CPU and device temperature, RAM and ping, with a frame rate graph, rounded corners and a background blur.
- **Device**: The device model, CPU model, GPU name, vendor and versions the game sees.
- **CPU Tuning**: CPU governor and minimum and maximum frequency, with root.
- **Touch Sensitivity**: Faster or slower touch movement in the game.
- **In-game Menu**: A floating icon over the game opens the same settings, with live FPS, frame time and temperature.
- **ARM32 Games**: 32-bit ARM games run in the virtual environment through a translation runtime, on phones without 32-bit support.
- **Languages**: English and Arabic.

## Screenshots
<p align="center">
  <img src="docs/images/screenshot0.jpg" width="30%">
  <img src="docs/images/screenshot1.jpg" width="30%">
  <img src="docs/images/screenshot2.jpg" width="30%">
</p>

## Patching a game's APK
**Patch a game** on the home screen (Android 8.0 or higher) puts the graphics engine and the in-game menu into a copy of a game's APK, which it then installs or saves. The patched game needs neither this app, nor the virtual environment, nor root. On a computer, [`tools/apk_patch`](tools/apk_patch/README.md) does the same.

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
- **Android Version**: `6.0` or higher. The virtual environment needs `7.0`; frame generation and patching need `8.0`.
- **Shizuku or Root**: optional. Shizuku gives the virtual session log the full logcat of every process; root is used for CPU tuning and the Magisk module.

## Installation
You can download and install *Robian Game Turbo* via one of the following methods:
**GitHub Releases**: Download the latest APK from the [Releases page](https://github.com/YasserNull/robian-game-turbo/releases).

## License
*Robian Game Turbo* is licensed under the [GNU General Public License v3.0](LICENSE).

## Credits and Third-party projects

- BlackBox Reborn by [fdavids77](https://github.com/fdavids77/BlackBoxReborn), the virtual environment
- [Dobby](https://github.com/jmpews/Dobby) by jmpews, native hooks
- [LSPlant](https://github.com/LSPosed/LSPlant) by LSPosed, Java hooks in the Magisk module
- Zygisk API by [topjohnwu](https://github.com/topjohnwu/zygisk-module-sample)
- ARM32 translation runtime based on [translator](https://github.com/Chucny/translator) by Chucny
- [Snapdragon GSR](https://github.com/SnapdragonStudios/snapdragon-gsr) by Snapdragon Studios, the upscaler
- SMAA by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
- skia-motion-blur, the motion estimation shaders of the motion blur
- AMD FidelityFX Optical Flow and Frame Interpolation, the basis of frame generation
- Shizuku by RikkaApps
- Backdrop by Kyant, the in-game menu's glass look

Special thanks to all the developers involved in these projects.

## Donate
If you want to support me, I would be very grateful.

[**Ko-fi**](https://ko-fi.com/yassernull)
