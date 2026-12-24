# Render path check

Runs the engine's effects on the host over every way a game draws, and compares
each result with a reference: the same picture must come out of every path.

- GLES windows: RGBA8, RGBX8, RGB565, RGB10A2, sRGB and multisampled, ES 2 and
  ES 3 contexts, and with the game's own state and errors left behind.
- Vulkan swapchains: RGBA8 and BGRA8 (UNORM and sRGB), A2B10G10R10, RGB565 and
  half float, with damage regions, and with settings changed while they live.
- The frame generation presenter: color correction in each of its draws.

`Gles.cpp`, `Vulkan.cpp` and `Interpolator.cpp` are the engine's own files, on
Mesa's software drivers (llvmpipe and lavapipe). It shows that the passes are
right, not how a phone's driver behaves: a pre-rotated window, for one, exists
only there.

Needs `g++`, `libegl-dev`, `libgles-dev`, `libvulkan-dev`, `libx11-dev`,
`mesa-vulkan-drivers`, `xvfb`, and `vulkan-validationlayers` for `validate`:

```bash
./run.sh               # every check, about 20 s
./run.sh validate      # the Vulkan ones under the validation layer
./run.sh dump out.bin  # what each effect makes of a moving picture
```

The engine sees a clock of the test's own, so a dump is the same on every run.
To see what a change to the engine does to the picture, dump before and after
and compare the files (256x128 RGBA8 images: the GLES effects, then every
Vulkan format and effect, without and with color correction). `ENGINE=<dir>`
runs the check over another copy of `shared/native/engine`.
