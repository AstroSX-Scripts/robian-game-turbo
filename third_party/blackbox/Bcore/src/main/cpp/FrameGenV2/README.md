# Frame Generation v2

A rewrite of frame generation for the virtual environment. It shares no code
with the earlier implementation.

## Choice of algorithm

These open-source frame generators were compared for use on Android:

| Project | Method | Why it was or was not used |
|---|---|---|
| AMD FidelityFX SDK v1.1.4: Optical Flow + Frame Interpolation (MIT) | Hierarchical block matching on a luma pyramid, then a forward splat of the vectors and an occlusion-aware blend | **Used.** It needs no game data (no depth, no motion vectors), runs in compute shaders and works for any game (it is AMD Fluid Motion Frames). |
| RIFE / IFRNet / FILM | Neural networks | Far too slow on mobile GPUs at game resolutions, and too large to ship. |
| Lossless Scaling LSFG / lsfg-vk | Closed model weights driven through Vulkan | The weights are proprietary, it is Vulkan only and it costs too much on mobile. |
| NVIDIA Optical Flow / DLSS-FG | Hardware optical flow | NVIDIA hardware only. |
| FSR 3 FI with game motion vectors | Needs the engine's depth and motion vectors | A hooked game does not provide them. |

## Pipeline (GLES 3.1 compute)

1. **Capture.** The game's window is redirected into an `AImageReader`
   (`AIMAGE_FORMAT_PRIVATE`, GPU sampled). A presenter thread imports each frame
   zero-copy (AHardwareBuffer → EGLImage → external texture) after waiting on its
   acquire fence on the GPU. The image is released with a fence.
2. **Luma pyramid.** The frame is reduced to half-resolution luma, with up to 5 levels.
3. **Optical flow.** For each level and each direction (previous→current and
   current→previous) the flow is computed on 8x8 blocks:
   - One 64-thread workgroup per block, with the search window held in shared memory.
   - The top level searches ±8.
   - Lower levels test predictors (parent, neighbours, diagonal, zero) and then search ±3.
   - A smoothness penalty is added (λ = 4).
   - The finest level gets parabolic sub-pixel refinement.
4. **Filtering.** A 3x3 vector median is applied.
5. **Scene statistics.** One pass detects scene cuts (most blocks fail in both
   directions) and estimates the dominant motion.
6. **Occlusion fix.** A block that fails the forward/backward consistency check
   takes the confirmed 5x5 neighbour closest to the dominant motion.
   Still tiles: 16x16 tiles whose half-resolution luma did not change are
   marked once per real frame.
7. **Per in-between frame.** The heavy search runs on a small part of the
   frame; the full-resolution pass is light:
   - Vectors are splatted to time t with `atomicMax` on (confidence, block) keys.
   - A resolve pass fills holes.
   - Every 16x16 tile is classified as still, uniform motion (both fields
     agree over it and its 8 neighbours) or complex.
   - The motion decision is made per 4x4-pixel block (1/16 of the pixels), in
     complex tiles only; other blocks take their tile's answer. It scores the
     candidates against the luma of both frames: forward, backward, the most
     different neighbour of each, zero, and the forward and backward fields
     blended over the four nearest cells (overlapped block motion
     compensation, so pans and zooms have no 16-pixel block edges).
   - Occluded blocks take the side that sees them. A block no candidate
     explains is taken from the nearer frame alone, never as a blend of two
     mismatched images (a double image).
   - The final full-resolution pass blends still tiles, warps uniform tiles
     with the tile's motion, and in complex tiles chooses per pixel between
     the block's decision, the most different neighbour block and zero, so
     motion edges stay pixel-sharp.
   - Static pixels (HUD) are copied exactly.
   - Scene cuts are held, not blended.
   - Fast-motion response: when 30% or more of the blocks find no match, the
     motion is beyond what the flow tracks and the nearer real frame is shown
     instead of a garbled one (as in AMD Fluid Motion Frames 2.1).
8. **Pacing.** Frames are queued with `eglPresentationTimeANDROID` on one
   timeline (`Pacing.h`):
   - The game's frame rate comes first: it is never paced to the display and
     never waits for the presenter.
   - Every real frame gets up to the multiplier, spread over the game's own
     frame period.
   - Output cap ("Max generated fps", `VIRTUAL_FRAMEGEN_MAX_FPS`): real and
     generated frames together stay within it, 120 by default, 30 to 240,
     or no cap (`max`). The game's own rate is never limited; in-between
     frames fill what is left. A game at 60 fps under 120 gets x2, at 32 fps
     x3, at 120 fps or more none, and the analysis is then skipped. The phase
     count changes only once the rate is 0.1 of a phase past a boundary
     (`capPhases`).
   - While every frame fits on its own display refresh, each present is
     aimed at a refresh of its own (`vsyncTarget`), on the vsync grid read
     back with `EGL_ANDROID_get_frame_timestamps`. This gives even spacing,
     and no frame is replaced before it is shown. Above the display rate
     (no cap) presents do not wait for vsync and the compositor drops the
     excess.
   - The presenter asks for a high-priority GPU context
     (`EGL_IMG_context_priority`), so its short passes run ahead of a
     game's long frame on a saturated GPU. The driver may grant less; the
     log reports the granted level.
   - When the presenter falls behind, it takes the newest real frame and
     skips the older ones. Three skips within 30 real frames lower the
     number of in-between frames by one (`PhaseBudget`): a pair that spans
     several game frames has too much motion to interpolate cleanly. A lone
     skip is uneven game timing and changes nothing. The budget never goes
     below x2 and rises by one after 20 real frames without a skip, up to
     the multiplier (x1 to x16). A raise that is undone within 60 frames
     doubles the wait before the next one (up to 160 frames), so the level
     settles instead of swinging; 300 frames without a drop reset the wait.
   - Frames are never queued as a catch-up burst.
9. **Output effects.** Motion blur and frame blending (`../MotionBlur`) run on
   every frame the presenter shows, real and generated, just before it is
   queued (`setOutputEffects`). They are timed by when each frame is due on
   the display, not by when it was drawn. They do not run on the game's
   frames while a session is active: a blurred or blended source would
   smear the images the motion is estimated from. Frame blending merges
   frames that come faster than the display into the one it shows; it
   never changes the number of in-between frames.

## Changes from the reference

- Ported from HLSL/D3D12 to GLES 3.1, with mobile-sized groups and a half-resolution flow.
- A scene-cut hold replaces the cross-fade.
- An exact path for still pixels keeps HUDs sharp.
- A dominant-motion fill for occluded blocks replaces zero or garbage vectors.
- No back-pressure on the game: it never waits for the presenter.

## Validation

`src/test/cpp/framegen_v2_quality/` runs `Interpolator.cpp` on the host
with Mesa (surfaceless EGL, llvmpipe). It uses four synthetic scenes with
known in-between frames:

- a panning background with a moving object and a static HUD;
- a fast pan;
- two objects crossing;
- a camera pan alone.

It prints the PSNR at t = 0.25, 0.5 and 0.75 and the time per pass. Before
and after the tile and block split, at 960x544 (x4):

| | Before | After |
|---|---|---|
| PSNR, pan + object + HUD | 37.5 dB | 38.1 dB |
| PSNR, fast pan | 32.6 dB | 32.9 dB |
| PSNR, two objects crossing | 32.8 dB | 33.4 dB |
| PSNR, camera pan | 40.2 dB | 41.9 dB |
| Analysis, per real frame | 35 to 45 ms | the same, within run-to-run noise |
| Per in-between frame | 26.8 ms | 10 to 11 ms |

A plain blend scores 20.8 to 28.0 dB on the same scenes. llvmpipe renders on
the CPU, so the times are only relative to each other. At 1282x582 the time
per in-between frame went from 34.0 ms to 14.2 ms.

Earlier, a scene cut was checked to be held exactly.

Pacing is covered by `src/test/cpp/framegen_v2_pacing_test.cpp`.

## Limits

- Android 8.0+ (AImageReader with usage flags).
- Interpolation needs GLES 3.1. On GLES 3.0 frames pass through unchanged.
- Frame generation must be enabled before the game creates its surface. After
  that, the level and on/off apply live.
- As with every interpolator that has no depth buffer, small halos can appear at
  the edges of objects that cover each other.
