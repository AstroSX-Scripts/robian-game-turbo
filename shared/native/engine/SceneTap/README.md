# SceneTap

Copies the depth buffer and the picture without the HUD out of a Vulkan game's
own frame, for frame generation.

**State:** the copies are made and matched to the frames the generator takes
in, and reported in the log. The generator does not use them yet.

## Turning it on

Off by default. Frame generation must be on, and the game restarted:

- `VIRTUAL_FRAMEGEN_SCENE=true` in the game's profile, or
- `su -c setprop debug.rgt.scene_tap 1`

`adb logcat -s SceneTap FGv2` then shows, with the generator's report:

    scene: captured 40.0 of 40.0 presents/s, matched to 40.0 of 40.0 frames/s, ...; 1320x600, depth 0.00012 to 0.41, sky or empty 21%

## How it finds the HUD

1. The *final image* is the one the game copies or blits to a swapchain image.
2. A second render pass on it in the same frame, which loads both the picture
   and a depth buffer of the same size, is the start of the HUD.
3. Right before that pass both are copied into one shared buffer.

Verified on five city frames of GTA mapped by RenderTap. Its menus draw the
final image in one pass, so they have no capture. A game that does not draw
this way has none either, and frame generation works as without SceneTap.

## Choices

- Transfer commands only: no pipeline, descriptor or dynamic state of the
  game's command buffer changes, so nothing has to be restored.
- One `AHardwareBuffer` blob holds both pictures. Depth formats cannot be
  shared as images between Vulkan and GLES, bytes can.
- Captures are matched to frames by time (present start against the buffer
  queue's timestamp): frames can be dropped on the way, so counting fails.
- Nothing is copied unless a reader asked within the last 30 presents.

## Limits

Render passes made with `vkCreateRenderPass2` or dynamic rendering, multisampled
images and OpenGL ES games are not captured.

The device gets a few extensions the game did not ask for, and libvulkan is
hooked: anti-cheat in online games may object, as with every engine hook.

Tests: `tests/device/run.sh --suite=scenetap`.
