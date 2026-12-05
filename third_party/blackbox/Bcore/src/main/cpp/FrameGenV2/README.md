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
   - Lower levels test predictors (parent, neighbours, diagonal, zero) and then search ±4.
   - A smoothness penalty is added (λ = 4).
   - The finest level gets parabolic sub-pixel refinement.
4. **Filtering.** A 3x3 vector median is applied.
5. **Scene statistics.** One pass detects scene cuts (most blocks fail in both
   directions) and estimates the dominant motion.
6. **Occlusion fix.** A block that fails the forward/backward consistency check
   takes the confirmed 5x5 neighbour closest to the dominant motion.
7. **Per in-between frame:**
   - Vectors are splatted to time t with `atomicMax` on (confidence, block) keys.
   - A resolve pass fills holes.
   - A final pass scores each pixel's candidates against the luma of both
     frames: forward, backward, the most different neighbour of each, zero,
     and the forward and backward fields blended over the four nearest cells
     (overlapped block motion compensation, so pans and zooms have no
     16-pixel block edges).
   - Occluded pixels take the side that sees them. A pixel no candidate
     explains is taken from the nearer frame alone, never as a blend of two
     mismatched images (a double image).
   - Static pixels (HUD) are copied exactly.
   - Scene cuts are held, not blended.
   - Fast-motion response: when 30% or more of the blocks find no match, the
     motion is beyond what the flow tracks and the nearer real frame is shown
     instead of a garbled one (as in AMD Fluid Motion Frames 2.1).
8. **Pacing.** Frames are queued with `eglPresentationTimeANDROID` on one
   timeline (`Pacing.h`):
   - The game's frame rate comes first: it is never paced to the display and
     never waits for the presenter.
   - Every real frame gets the full multiplier, spread over the game's own
     frame period. A game at 200 fps with x2 gives 400 frames a second.
   - Presents do not wait for vsync; the compositor drops frames the display
     cannot show.
   - When the presenter falls behind, it takes the newest real frame and
     skips the older ones. Three skips within 30 real frames lower the
     number of in-between frames by one (`PhaseBudget`): a pair that spans
     several game frames has too much motion to interpolate cleanly. A lone
     skip is uneven game timing and changes nothing. The budget never goes
     below x2 and rises by one after 20 real frames without a skip, up to
     the multiplier (x1 to x8).
   - Frames are never queued as a catch-up burst.

## Changes from the reference

- Ported from HLSL/D3D12 to GLES 3.1, with mobile-sized groups and a half-resolution flow.
- A scene-cut hold replaces the cross-fade.
- An exact path for still pixels keeps HUDs sharp.
- A dominant-motion fill for occluded blocks replaces zero or garbage vectors.
- No back-pressure on the game: it never waits for the presenter.

## Validation

The interpolator was run with Mesa (surfaceless EGL) on synthetic scenes: a
moving textured object over a panning background with a static HUD, and a
scene cut.

- In-between frames at t = 0.5 scored 31.2 dB PSNR, against 21.2 dB for a plain blend.
- The HUD was exact (99 dB).
- The cut was held exactly.

Pacing is covered by `src/test/cpp/framegen_v2_pacing_test.cpp`.

## Limits

- Android 8.0+ (AImageReader with usage flags).
- Interpolation needs GLES 3.1. On GLES 3.0 frames pass through unchanged.
- Frame generation must be enabled before the game creates its surface. After
  that, the level and on/off apply live.
- As with every interpolator that has no depth buffer, small halos can appear at
  the edges of objects that cover each other.
