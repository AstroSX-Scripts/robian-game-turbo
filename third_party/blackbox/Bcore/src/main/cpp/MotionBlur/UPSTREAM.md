Motion estimation and resolve shaders are from `../skia-motion-blur/src/runtime` (GPL-3.0), revision c7480f93ee4e96ae61efc4a40faa3c829aa87fd8.

Only image processing is reused. The virtual backend runs in the guest EGL/Vulkan process and has no compositor, root, input monitor or system-module integration.

Regenerate the checked-in shader header with `python build_shaders.py` after changing GLSL; this requires glslangValidator.

Virtual profiles accept the following settings, applied by restarting with Start:

| Key | Default | Range |
| --- | --- | --- |
| VIRTUAL_MOTION_BLUR | false | true / false |
| VIRTUAL_MOTION_BLUR_STRENGTH | 4 | 0–8; zero bypasses processing |
| VIRTUAL_MOTION_BLUR_EXPOSURE_MS | 16.667 | 1–50 ms |
| VIRTUAL_MOTION_BLUR_HISTORY_SCALE | 1 | 1–4; motion history resolution divisor, preserving full output detail |
| VIRTUAL_MOTION_BLUR_TIMEOUT_MS | 150 | 16–250 ms |
| VIRTUAL_MOTION_BLUR_MEMORY_MB | 128 | 8–128 MiB; insufficient budgets retain raw frames |
| VIRTUAL_MOTION_BLUR_DEBUG | false | true / false; motion map on the left, normal processing on the right |
| VIRTUAL_MOTION_BLUR_LOG | false | true / false; processing diagnostics |

The source project’s package filters are represented by the controller’s existing per-app profiles. No system-wide application filter or compositor scheduling code is loaded.

## Spatial upscaler

`UpscaleShaders.h` adapts Snapdragon Game Super Resolution v1 (`sgsr/v1/include/glsl/sgsr1_shader_mobile*.frag`) from https://github.com/SnapdragonStudios/snapdragon-gsr, revision d926f074bcb9d714e179f1ce0fcb9ee2eeb5074e, under the BSD 3-Clause license in `SGSR-LICENSE`. `textureGather` is replaced by `texelFetch` so the pass runs on GLES 3.0.

With `SCREEN_RESOLUTION` below the window size and `VIRTUAL_UPSCALER` set, OpenGL ES 3 windows keep their full-size buffer. `GlesRaster` maps the game's window viewport into the reduced bottom-left region, and the swap hook upscales that region over the whole buffer before color correction, motion blur and frame generation. GLES 1/2 contexts, HWUI windows, Vulkan swapchains and failed passes keep the reduced buffer and system scaling.

`VIRTUAL_UPSCALER` is also read from the live config, so the floating panel can change it while the game runs: the window buffer is resized on the next swap. A window stopped by a GLES 2 context or a failed pass stays on system scaling until the game restarts.

| Value | Mode |
| --- | --- |
| Off | System scaling (bilinear) |
| SGSR | SGSR v1, RGBA mode |
| SGSR Quality | SGSR v1 with edge direction |
| Nearest | Nearest-neighbour, for pixel art |
