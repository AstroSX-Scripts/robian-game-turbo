# Upstream and local adaptation

Source: https://github.com/FrankBarretta/lsfg-vk-android
Revision: 3e89e5439a98f55d5acb003d20039426ab24e69c
License: MIT, inherited from PancakeTAS / lsfg-vk 1.0.0.
Android port attribution: FrankBarretta. Original Lossless Scaling shaders: THS.

The 3.1 / 3.1P compute shader stages are retained. Local adapters borrow the
application VkDevice, input/output images and command buffer. They record into
the application's queue without another device, capture, AHB transport or UI.
Local phase uniforms are separated from shared constants and retimed for partial
batches. Image dimensions are clamped to at least one pixel at small mip levels.
Local image/buffer/pipeline wrappers use exception-safe ownership, an allocation
budget, per-device dispatch and legacy Vulkan barriers. No DLL or extracted
proprietary shader is distributed with this code.
