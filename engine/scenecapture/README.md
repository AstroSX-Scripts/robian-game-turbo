# SceneCapture

Copies the depth buffer and the picture without the HUD out of a Vulkan game's
own frame, for frame generation.

The copies are matched to the frames the generator takes in. What it does with
them is in `../framegen/README.md`, "The game's scene".

## Turning it on

Off by default. Frame generation must be on, and the game restarted:

- `VIRTUAL_FRAMEGEN_SCENE=true` in the game's profile, or
- `su -c setprop debug.robian.scene_capture 1`

`adb logcat -s SceneCapture FrameGen` then shows, with the generator's report
(made-up numbers):

    scene: captured 40.0 of 40.0 presents/s, matched to 40.0 of 40.0 frames/s, used for 40.0, no buffer free 0.0/s, recorded apart 0.0/s; 1320x600, 93% of it as shown (31% as the frame before), depth 0.00012 to 0.41000, cleared to 0, sky or empty 21%

*As shown* is the check that a capture belongs to its frame: the share of
pixels with the shown frame's colour. Only the HUD should differ. A low number
in a moving scene means a wrong match, or a pass after the HUD that changes the
whole picture. *As the frame before* should be lower while the scene moves.
*Cleared to* is the depth of the far side, 0 or 1; -1 means that no clear was
seen, and the generator then uses the picture but not the depth. *Recorded apart* counts frames whose passes are spread over
command buffers; those are not captured.

## How it finds the HUD

1. The *final image* is the one the game copies or blits to a swapchain image.
2. A second render pass on it in the same frame, which loads both the picture
   and a depth buffer of the same size, is the start of the HUD.
3. Right before that pass both are copied into one shared buffer.

Verified on five city frames of GTA mapped by RenderLog. Its menus draw the
final image in one pass, so they have no capture. A game that does not draw
this way has none either, and frame generation works as without SceneCapture.

## Choices

- Transfer commands only: no pipeline, descriptor or dynamic state of the
  game's command buffer changes, so nothing has to be restored.
- One `AHardwareBuffer` blob holds both pictures. Depth formats cannot be
  shared as images between Vulkan and GLES, bytes can.
- The rule runs while the game records, not in GPU order, so it only holds
  within one command buffer; the picture's passes and its copy to the screen
  must share one.
- Captures are matched to frames by time (present start against the buffer
  queue's timestamp): frames can be dropped on the way, so counting fails.
- Nothing is copied unless a reader asked within the last 30 presents.

## Limits

Render passes made with `vkCreateRenderPass2` or dynamic rendering, multisampled
images and OpenGL ES games are not captured.

The device gets a few extensions the game did not ask for, and libvulkan is
hooked: anti-cheat in online games may object, as with every engine hook.

Tests: `tests/device/run.sh --suite=scenecapture`.
