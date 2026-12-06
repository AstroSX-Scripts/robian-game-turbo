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

`UpscaleShaders.h` adapts Snapdragon Game Super Resolution v1 (`sgsr/v1/include/glsl/sgsr1_shader_mobile*.frag`) from https://github.com/SnapdragonStudios/snapdragon-gsr, revision d926f074bcb9d714e179f1ce0fcb9ee2eeb5074e, under the BSD 3-Clause license in `SGSR-LICENSE`. GLES 3.1/3.2 contexts and Vulkan use upstream's `textureGather`; GLES 3.0 contexts replace it with four `texelFetch` reads. The Vulkan SPIR-V in `upscale_spirv.h` is generated from the same body by `build_upscale_shaders.py`.

With `SCREEN_RESOLUTION` below the window size and `VIRTUAL_UPSCALER` set, the window still reports the reduced size (its buffer geometry, `ANativeWindow_getWidth`, the Vulkan surface capabilities and the GLES `EGL_WIDTH`/`EGL_HEIGHT`), so the game sizes all its rendering for it, while its buffers get the full size: through the window size set with `ANativeWindow_setBuffersGeometry` for GLES (never `ANativeWindow_setBuffersDimensions`, which the driver sets itself, swapped, for a pre-rotated window), through the swapchain image extent for Vulkan. OpenGL ES 3 windows thus keep a full-size buffer. The game renders into an offscreen redirect of the reduced size that stands in for framebuffer 0, `GlesRaster` maps its window viewport into it, and the swap hook upscales the redirect over the whole buffer before color correction, motion blur and frame generation; without a redirect it copies the reduced bottom-left region of the window instead. GLES 1/2 contexts, HWUI windows and failed passes keep the reduced buffer and system scaling.

Vulkan games create their swapchain at the reduced size the surface reports. Such a swapchain gets full-size images (with transfer usage); the game renders into their top-left corner, since a framebuffer may be smaller than its attachments. `vkQueuePresentKHR` copies the corner out bit for bit, scales it over the image (SGSR in a compute shader, or a nearest/bilinear blit) and presents after the pass. Requirements: one queue family with compute, an 8-bit RGBA/BGRA format, transfer usage on the surface and a non-shared present mode; otherwise the swapchain keeps the game's size and system scaling.

`VIRTUAL_UPSCALER` is also read from the live config, so the floating panel can change it while the game runs. GLES: the window buffer is resized on the next swap. Vulkan: switching between modes applies on the next present; switching the upscaler on or off reports the swapchain `VK_SUBOPTIMAL_KHR` once so the game recreates it at the new size, and until then a full-size swapchain set to Off is blitted bilinearly. A window stopped by a GLES 2 context or a failed pass stays on system scaling until the game restarts.

| Value | Mode |
| --- | --- |
| Off | System scaling (bilinear) |
| SGSR | SGSR v1, RGBA mode |
| SGSR Quality | SGSR v1 with edge direction |
| Nearest | Nearest-neighbour, for pixel art |
