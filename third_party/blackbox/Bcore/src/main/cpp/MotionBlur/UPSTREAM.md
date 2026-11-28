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
