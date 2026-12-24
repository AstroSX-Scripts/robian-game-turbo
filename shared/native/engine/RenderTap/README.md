# RenderTap

Experimental, branch `depth`. RenderTap puts a wrapper in front of every EGL,
GLES and Vulkan function a game calls and writes what it sees to the log. It
changes nothing the game draws. The goal is to find out, game by game, what
frame generation can take from the game itself: the depth buffer, the camera
matrices, which pass is the 3D scene and which is the HUD.

## What is hooked

`tools/render_tap/generate.py` reads the Khronos headers and writes one
wrapper per function into `generated/`:

| API | Headers | Functions |
|---|---|---|
| GLES | `GLES3/gl32.h` and 12 extensions | 371 |
| EGL | `EGL/egl.h` and 9 extensions | 53 |
| Vulkan | 1.0 to 1.3, `VK_KHR_surface`, `VK_KHR_swapchain` | 230 |

The wrappers reach the game two ways:

- **Exports.** At start-up each exported symbol of `libEGL.so`,
  `libGLESv2.so`, `libGLESv3.so` and `libvulkan.so` gets a Dobby hook
  (`RenderTapInstall.cpp`). A symbol the engine already hooked (the swap,
  `glBindFramebuffer`, texture and MSAA hooks) is left to the engine: the
  hook registry in `Hook.h` refuses a second hook on one address and logs
  who hooked it first.
- **Pointers.** `eglGetProcAddress`, `vkGetInstanceProcAddr` and
  `vkGetDeviceProcAddr` hand out a wrapper in place of the driver's pointer
  (`route()`, called from `virtualScreenProc`). This is how Vulkan device
  functions and most GLES 3 games are reached.

Calls made by frame generation itself (the presenter thread) and by the
app's own `RenderThread` are not counted or logged.

To change the list of functions, edit `generate.py` and run it again:

```sh
python3 tools/render_tap/generate.py --khronos <dir with GLES3/, EGL/, KHR/, vulkan/>
```

## Turning it on

Off by default. Either:

- in the game's profile: `RENDER_TAP=true`, or
- for every app, until the phone restarts: `su -c setprop debug.rgt.render_tap 1`

Then start the game and read the log in Termux:

```sh
su -c logcat -s RenderTap
su -c logcat -s RenderTap > /sdcard/rendertap.txt   # keep it in a file
```

Profile keys:

| Key | Default | Meaning |
|---|---|---|
| `RENDER_TAP` | `false` | on or off |
| `RENDER_TAP_FIRST` | 3 | calls of each function logged with their arguments, so every function the game uses shows up |
| `RENDER_TAP_CAPTURE_EVERY` | 10 | seconds between two captured frames (0: never) |
| `RENDER_TAP_CAPTURE_LINES` | 20000 | most lines in one captured frame |
| `RENDER_TAP_SUMMARY` | 5 | seconds between two summaries |
| `RENDER_TAP_FILE` | none | also write the log to this file (the game must be allowed to write it) |

## Reading the log

A frame ends at the swap or the present. Every line that belongs to a frame
carries its number, `f<frame>`, and the thread, `t<tid>`.

| Line | Meaning |
|---|---|
| `installed: N functions wrapped, N left to the engine's hooks, N not exported ...` | how many exports were hooked; `engine hooks:` names the ones the engine keeps |
| `summary: 300 frames in 5.0 s (60.0 fps), ...` then `  per frame: glDrawElements 812.0, ...` | the most called functions per frame |
| `first f0 t123 glDrawElements(...)` | one of the first calls of that function, with its arguments |
| `call f40 t123 ...` | a call inside a captured frame |
| `=== capture begin f40` / `=== capture end f40 (N lines)` | every call of one frame, in order |
| `frame f40: 3 passes` then `pass 0: fbo 5 COLOR0=tex 7 DEPTH24_STENCIL8 ... [3D scene?]` | GLES: each framebuffer the frame drew into, its size, draws, vertices, depth test, clears, programs and invalidated attachments |
| `shader N vertex source, X bytes:` then `shader N \| line` | the GLSL of each shader, once |
| `program P uniform uViewProj loc 3 type 0x8b5c size 1` | each uniform a program has |
| `uniform prog P loc 3 uViewProj mat4 x1[0..] ... (projection?)` | uniform values; a matrix that looks like a projection is marked |
| `depth texture N WxH ...` / `depth renderbuffer N ...` | depth storage, the thing frame generation needs most |
| `fbo: fbo F COLOR0=... DEPTH_STENCIL=rb N WxH DEPTH24_STENCIL8` | a framebuffer as it is put together |
| `vk image ... DEPTH`, `vk render pass ...`, `vk pipeline ... depth test 1 write 1` | the Vulkan side of the same: depth images, load and store ops, depth state |
| `frame f40 vulkan: recorded 4 render passes (2 with depth), 900 draws ...` | Vulkan per-frame totals |
| `engine cannot hook 0x...: render_tap hooked it first` (or the other way) | two hooks on one function; the engine's wins |

The swap line of a frame shows after the frame's end lines, because the frame
is closed before the swap runs.

What to look for in a game, for frame generation:

1. a pass marked `[3D scene?]` with a depth attachment the size of the
   screen or a fixed fraction of it, and whether its depth is invalidated
   (then it never reaches memory, and keeping it costs bandwidth);
2. a `mat4` uniform marked `(projection?)`, or a uniform block, that changes
   every frame: the camera;
3. the pass after it that draws on the window: the HUD.

## Testing it on the phone

```sh
tests/device/run.sh --suite=rendertap
```

draws the black hole scene of the app's test screen (the grid twice, with
depth, then the hole and a HUD bar) through RenderTap and checks that the log
holds the shaders, the uniforms, the depth attachment, both passes, one whole
frame and the camera values of every frame. The log is kept in
`build/device/runs/`.

In the app, the black hole test screen turns RenderTap on when
`debug.rgt.render_tap` is 1. That scene draws its grid at z = 0 with no depth
buffer, so its camera reaches the log as uniforms (`uView`, `uCamera`), not
as depth.
