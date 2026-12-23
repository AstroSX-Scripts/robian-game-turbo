# Frame generation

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
   - The top level searches ±22 (level pixels; the top level is 16 source
     pixels per level pixel, so a 20-30 degree turn per pair stays inside the
     window). Lower levels search ±3. The top radius was raised from ±8 when
     large per-pair camera turns (10 fps gameplay) fell outside the old
     window; adding a coarser pyramid level fixed reach too but regressed the
     fast-pan scene.
   - A smoothness penalty is added (λ = 4).
   - The finest level gets parabolic sub-pixel refinement.
4. **Filtering.** A 3x3 vector median is applied.
5. **Camera model.** One workgroup fits a global homography of the pair from
   the median flow: blocks whose best match costs more than 12 are skipped,
   and the fit needs at least 48 of the 256 sampled blocks. It is stored in a
   7x1 RGBA32F texture (forward rows to the current frame, backward rows to the
   previous one, and the valid/inlier ratio) and read by the next pass. A
   turning camera moves up to twice as fast at the screen edges as at the
   centre and bends rows, which no single translation/pan model describes;
   the homography seeds the flow search, fills occluded blocks near the edges,
   is a candidate for the per-block decision, and is evaluated per pixel at
   phase t in the final pass. A free 8-degree fit is close to a rotation but
   its perspective terms drift; when it explains almost as many samples as the
   free fit, its rows are orthonormalised (Gram-Schmidt) and the rotation
   family is used. For camera-decided blocks above about 3.4 degrees per frame
   the final pass then samples both real frames along the exact rotation arc
   instead of one linear pixel vector; smaller turns keep the linear path,
   which is slightly more accurate there. The rotation flag is stored in the
   camera texture beside the inlier ratio. The fit rides on the once-per-real-frame analysis
   and every in-between frame of the pair reuses it; at multiplier x1 the
   analysis (and so the fit) is skipped, like the rest of the flow.
6. **Scene statistics.** One pass detects scene cuts (most blocks fail in both
   directions) and estimates the dominant motion.
7. **Occlusion fix.** A block that fails the forward/backward consistency check
   takes the confirmed 5x5 neighbour closest to the dominant motion.
   Still tiles: 16x16 tiles whose half-resolution luma did not change are
   marked once per real frame.
8. **Per in-between frame.** The heavy search runs on a small part of the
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
     explains blends both frames along its best vector. Taking the nearer
     frame alone changed all those blocks at t = 0.5 at once: one jump per
     real frame.
   - The final full-resolution pass blends still tiles, warps uniform tiles
     with the tile's motion, and in complex tiles chooses per pixel between
     the block's decision, the most different neighbour block and zero, so
     motion edges stay pixel-sharp.
   - Camera-decided blocks of a strongly turning frame sample the previous and
     current frames through the exact rotation arc, not the linear block
     vector.
   - Static pixels (HUD) are copied exactly, except where something passes over
     them between the two frames. A line, a letter or the ring of the black hole
     test that moves further than it is wide leaves both frames showing the same
     background at its in-between place, and used to vanish there. Such a pixel
     takes the passing content when both ends of the vector show the same thing,
     it differs from the pixel, and each end shows the pixel's own colour in the
     other frame. The last condition keeps a HUD in front of a moving scene.
   - Scene cuts show the nearer real frame: more than 65% of the blocks find
     no match (80 to 90% between unrelated frames of a driving game) and less
     than 35% of the sampled blocks follow the camera model.
   - So do pairs the search lost: more than 30% of the blocks find no match and
     less than 42% of the vectors are confirmed by the other direction. In a
     driving game at 7 to 14 fps the camera went from the side of the car to
     its back within one pair (21% confirmed) and the in-between frames were
     torn. Pairs that interpolate well confirm 44 to 88%. Such a turn then
     shows the game's own rate, and its copies still count as generated.
   - Blocks without a match below these limits are interpolated with the vectors
     around them. Showing the nearer real frame from 30% on turned most
     in-between frames of a game at 10 to 25 fps into copies of real ones
     (20 to 35% of its blocks find no match, up to 46% with a game frame
     skipped): many frames, no motion.
9. **Pacing.** Every refresh of the display gets a frame of its own, at a
   constant delay behind the game (`Playout` in `Pacing.h`):
   - The game's frame rate comes first: it is never paced to the display and
     never waits for the presenter.
   - Frames are queued one at a time, three refreshes before their own, with
     `eglPresentationTimeANDROID` on the vsync grid read back with
     `EGL_ANDROID_get_frame_timestamps`. They used to go out as one burst per
     real frame: with swap interval 0 Android keeps one frame waiting and
     replaces it with the next one queued (`BufferQueueProducer::queueBuffer`),
     so the display got the first two or three and the last. In the pacing
     test a 15 fps game gets a new picture on 25% of the refreshes from
     bursts and on all of them this way.
   - A real frame is shown a constant time after the game queued it: the 85th
     percentile of what the last 32 pairs needed for their first in-between
     frame to be on time. In-between frames follow the content's own time, so
     uneven game frames do not show as uneven motion. The log line `playout`
     tells how many frames came on their refresh, late or never.
   - A pair taken in late still starts on the next free refresh, down to two
     refreshes ahead (`kLeadRefreshes`): its first frame may come late, but no
     refresh is given up in advance.
   - With a cap up to 120 or the display's rate, no more frames are drawn than
     the display has refreshes. With a higher cap, or none, the rest of the
     multiplier is drawn too (`Extras` in `Pacing.h`), up to four frames a
     refresh. The display shows one picture a refresh whatever is drawn: with
     frame blending on the frames of a refresh are averaged into it, over the
     part of the refresh its shutter sets; with it off only the last one is
     seen. They come one more a refresh at a time, none on a pair's first
     refresh, as long as the presenter keeps up.
   - Keeping up (`KeepUp` in `Pacing.h`), also with Force: a presenter behind
     the game loses game frames before it takes them in, and then interpolates
     between pictures far apart, late, while the game's own counter still shows
     its full rate (Stardew Valley and Hollow Knight at x16 without a cap:
     pairs 130 to 180 ms apart, touch 220 ms late). Game frames lost, not GPU
     timers, which miss most of the work on an Adreno 750, set the load:
     extra frames go first, then every second and third game frame while a
     pair spans 58 ms at most, then every other in-between frame down to x2,
     then real frames only. Extra frames also go when they slow the game itself
     by more than 20%. It climbs back a step at a time, after a wait that
     doubles when a step fails within 15 s. In the pacing test, where the game and the engine
     share the GPU, a 60 fps game that needs 3 ms a frame goes from 17 frames
     taken in a second to 33 and from 194 ms of delay to 62. The log says
     `Keep up:` at every change.
   - Output cap ("Max generated fps", `VIRTUAL_FRAMEGEN_MAX_FPS`): real and
     generated frames together stay within it, 120 by default, 30 to 240,
     or no cap (`max`). The game's own rate is never limited; in-between
     frames fill what is left. A game at 60 fps under 120 gets x2, at 32 fps
     x3, at 120 fps or more none, and the analysis is then skipped. The phase
     count changes only once the rate is 0.1 of a phase past a boundary
     (`capPhases`).
   - The presenter asks for a high-priority GPU context
     (`EGL_IMG_context_priority`), so its short passes run ahead of a
     game's long frame on a saturated GPU. The driver may grant less; the
     log reports the granted level.
   - When the presenter is behind, frames whose refresh has passed are left
     out; they are never queued as a catch-up burst.
10. **Output effects.** Motion blur and frame blending (`../MotionBlur`) run on
   every frame the presenter shows, real and generated, just before it is
   queued (`setOutputEffects`). They are timed by when each frame is due on
   the display, not by when it was drawn. They do not run on the game's
   frames while a session is active: a blurred or blended source would
   smear the images the motion is estimated from. Frame blending merges
   frames that come faster than the display into the one it shows; the
   presenter does that itself for frames it generates (9).

## Changes from the reference

- Ported from HLSL/D3D12 to GLES 3.1, with mobile-sized groups and a half-resolution flow.
- A scene-cut hold replaces the cross-fade.
- An exact path for still pixels keeps HUDs sharp.
- A dominant-motion fill for occluded blocks replaces zero or garbage vectors.
- No back-pressure on the game: it never waits for the presenter.

## Validation

`src/test/cpp/framegen_v2_quality/` runs `Interpolator.cpp` on the host
with Mesa (surfaceless EGL, llvmpipe). It uses synthetic scenes with known
in-between frames (`ONLY=<substring>` filters by name, `NOISE=<amp>` overrides
the grain of the noisy scene):

- a panning background with a moving object and a static HUD;
- a fast pan;
- two objects crossing;
- a camera pan alone;
- a camera turning 3, 6, 10, 15, 20 and 30 degrees per frame (forward flight
  inside a textured sphere: edges move up to twice the centre speed and rows
  bend, i.e. a game camera turn; the large angles are 10 fps gameplay);
- the 6 degree turn under heavy per-frame grain (almost every block fails the
  match test, so the scene-cut test would otherwise replace every in-between
  frame with the nearer real one).

It prints the PSNR at t = 0.25, 0.5 and 0.75 and the time per pass. For turning
scenes it also prints an oracle: the score of an exact rotation-only
reprojection of the pair (the static HUD is copied from the first frame). The
oracle is a conservative ceiling because it samples one real frame per output
pixel, while the engine blends both.

Before and after the tile and block split, at 960x544 (x4):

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

The camera model was measured the same way, against the same binary built
from the commit before it (mean over t, 960x544 x4, llvmpipe):

| | Before | Camera model |
|---|---|---|
| pan + object + HUD | 37.86 dB | 37.77 dB |
| fast pan | 32.70 dB | 33.15 dB |
| two objects crossing | 33.49 dB | 33.49 dB |
| camera pan | 41.51 dB | 41.72 dB |
| turn 3 deg/frame | 36.41 dB | 37.80 dB (+1.39) |
| turn 6 deg/frame | 28.64 dB | 30.21 dB (+1.57) |
| turn 10 deg/frame | 24.00 dB | 25.48 dB (+1.48) |
| turn 6, heavy grain (held before) | 16.07 dB (= nearest) | 19.37 dB (+3.30) |

The non-turn scenes stay within 0.45 dB (run-to-run noise on this throttled
device is about that large); the turns improve by over 1.4 dB. In the noisy
scene the old build held every in-between frame to the nearer real one (hence
exactly the nearest-frame score); the camera model keeps interpolating. The
fitted 3 degree homography matches `tan(3 deg)` to the third decimal, and the
static two-object scene fits identity with high trust, which validates the
fit itself; the temporary readback used for that was removed before commit.
The heavy analysis runs once per real frame and grew by about 2% (one extra
1x1 workgroup and a 7-texel read). The per-in-between pass on llvmpipe grew by
about 42% over the pre-camera build at first; reusing the stored per-block
camera vector instead of evaluating the homography per pixel cut that to about
23%, with no quality change beyond 0.05 dB.

Large camera turns were measured after the reach and rotation-arc change,
against the same binary from the commit before it (mean over t, x4):

| scene | 960 before | 960 final | 1282 before | 1282 final |
|---|---|---|---|---|
| pan + object + HUD | 37.77 | 37.78 | 38.79 | 38.79 |
| fast pan | 33.15 | 33.19 | 34.47 | 34.47 |
| two objects crossing | 33.49 | 33.49 | 35.04 | 35.04 |
| camera pan | 41.72 | 41.72 | 42.10 | 42.10 |
| turn 3 deg/frame | 37.80 | 37.73 | 36.96 | 36.95 |
| turn 6 deg/frame | 30.21 | 33.21 | 30.31 | 33.71 |
| turn 10 deg/frame | 25.48 | 27.46 | 24.86 | 27.76 |
| turn 15 deg/frame | 19.66 | 26.50 | 15.91 | 26.12 |
| turn 20 deg/frame | 15.74 | 24.18 | 15.67 | 24.06 |
| turn 30 deg/frame | 15.77 | 22.77 | 15.84 | 22.24 |
| turn 6, heavy grain | 19.37 | 19.42 | 19.94 | 20.11 |

The non-turn scenes stay within 0.05 dB. The 3 degree turn is 0.07 dB below
the old build (inside the 0.3 dB run-to-run allowance); 20 degrees reaches
24 dB at both resolutions and 30 degrees is far above the nearest-frame score
(15.8 dB). The oracle for these scenes is 28.2/27.7 dB at 20/30 degrees at 960
and 30.5/29.5 dB at 1282, so the remaining gap is in the per-block
decision/mixing, not in the rotation geometry. Host timing on llvmpipe is
noise-dominated; paired runs gave analysis 1849 to 1764 ms and in-between 412
to 371 ms at 960, and analysis 2309 to 2544 ms and in-between 536 to 484 ms at
1282. The larger top radius runs only on the smallest pyramid level and the
arc is evaluated only for camera-decided blocks of turning frames.

The research, hypotheses, alternative approaches and sources are in
`RESEARCH-camera-turn.md`.

Earlier, a scene cut was checked to be held exactly.

Pacing is covered by `src/test/cpp/framegen_v2_pacing_test.cpp`.

`tests/device/framegen/` runs these scenes, GPU timings per pass, frame drops
at 60/90/120 Hz, the pacing code against measured costs and long runs on the
phone's own GPU, in Termux with no app (`tests/device/run.sh`).

## Modes

The app's frame generation settings (and the in-game panel) have a Mode
drop-down, saved as `VIRTUAL_FRAMEGEN_MODE` and applied live like the level
and the cap (`setMode` and `Mode` in `Pacing.h`). Neither mode changes the
resolution of the in-between frames. That is the Generated frame resolution
slider (`VIRTUAL_FRAMEGEN_SCALE`, 50 to 100 percent of the window's width
and height, 100 by default, `setGeneratedScale`): below 100 the in-between
frames are composed smaller and scaled up; real frames keep full size.

- **Quality** (default, the key absent, or a value from an older build):
  every in-between frame the multiplier and the cap allow.
- **Game first**: keeps the game's own frame rate (`GameFirst` in `Pacing.h`).
  Generation pauses for 30 real frames to measure the game's frame rate on
  its own, when the mode is chosen and every 1800 real frames after. Every 30
  real frames the game's rate is compared with that: more than 8% slower takes
  one in-between frame away (never below x2); within 3% for a few checks in a
  row gives one back. The load guard is not used in this mode.

In Game first the presenter adds a line to its 5 second log: the baseline
rate, the steps taken, and the real frames spent measuring per second. With the existing `timing ms` line (game frame, the
game's waits in acquire and present, the presenter's busy time, GPU ms per
stage) this tells whether generation slows the game through GPU time or by
keeping it waiting.

## Hardware motion search

A Hardware motion search switch under frame generation (in the app and the
in-game panel), saved as `VIRTUAL_FRAMEGEN_HW_MOTION` and applied live
(`setHardwareMotion`), off by default. On GPUs with
`GL_QCOM_motion_estimation` and 8x8 blocks (Adreno 7xx), the half-resolution
luma of both frames is copied into textures padded to a multiple of 8, the
GPU's motion engine gives a vector per block in each direction, and one +-3
pixel search per block refines it. That replaces the coarse pyramid levels
and the +-22 pixel top search. The extension does not say which way its y
axis runs, so the flipped vector is also a candidate. Elsewhere, or after a
GL error (logged once, for the rest of the session), our own search runs.
The first use logs the centre vectors.

## Force generation

A Force generation switch under frame generation (in the app and the
in-game panel), saved as `VIRTUAL_FRAMEGEN_FORCE` and applied live
(`setForceGeneration`), off by default. While it is on, the load guard and
Game first (its measuring pauses and its steps down) are skipped, so the game
can slow down for the frames of the display's refreshes; extra frames still go
when they slow it by more than 20%. `KeepUp` never goes below a frame for every
refresh, except in a game faster than the display: once the presenter falls
behind it, its own frames are shown and none are generated. Above about 1.7
times the display's rate (`RealOnly`) that holds from the start, with one frame
a refresh: drawing every one took the GPU from the game (black hole scene: 1000
fps instead of 1800). With a cap above the display's rate, or
none, only every second frame of a 60 fps game is taken in (pairs up to 40 ms
apart): the analysis saved goes to more frames. In the pacing test a 60 fps
game that needs 3 ms a frame gets about 265 generated frames a second with
Force and 70 without, at 1.8 ms a frame, for 16 to 45 ms more delay. The 5
second log shows `forced` after the multiplier.

## Following the finger

For a slow game: at 10 fps the finger waits for the next game frame, and
in-between frames wait for one more. With "Follow finger" on (in-game panel and
test screen, `VIRTUAL_FRAMEGEN_FOLLOW`, applied live by `setFollowFinger`, off by
default) every frame shown is also turned from the camera it shows to where the
finger has the camera now (`kView`). Generation stays on: things that move by
themselves stay smooth, and at strength 0 the picture is the usual one.

- **Touches**: the host hands them over (`touched`). The virtual environment
  does, from the input queue of native games and from the activity's touches.
  The Magisk module hands over none, so there it does nothing. Only fingers that
  went down on the right half count. The log never holds a position.
- **Learning** (`Follow.h`): the camera's turn per finger movement, sign
  included, for each axis, and how many game periods after a touch the frame
  showing it comes (0 to 4). It takes a few swipes. The strength follows how well
  the finger explains the camera: a menu fades it out within a few frames, and a
  game that reads its touches over 40 ms late is not followed.
- **The camera's turn** (`Turn.h`): from copies of the frames some 150 pixels
  wide, matched as a whole on the CPU in another thread, and only while the
  finger moves. The block search loses fast turns and takes flat areas for still
  ones. It also finds the lens and how far the camera looks down.
- **Buttons** (`kHold`): pixels that stay the same while the camera turns are
  not moved. See-through buttons move with the picture.
- **Edges**: what a frame does not show comes from the newest real frame. In a
  fast turn neither has it, and the last pixels are stretched.

The look-around scene with an artificial delay of one game frame, on the phone's
GPU without a display, inside PRoot (which slows every GL submit, so the frame
rates are lower than in the app). Delay behind the finger at the time a frame is
due:

| Game | generation | with following | off the finger, following |
|---|---|---|---|
| 10 fps | 230 to 300 ms | 9 to 21 ms | 3 to 6 px of 1188 |
| 20 fps | 148 ms | 7 to 22 ms | 3 to 6 px |
| 30 fps | 86 to 107 ms | 0 to 16 ms | 3 to 11 px |
| 40 fps | 91 ms | 0 to 7 ms | 4 to 10 px |

At 30 and 40 fps this setup cannot keep up (`KeepUp` drops frames), and the
picture jumped by up to 11 px against the finger between two frames shown, 1 to
2 px at 10 and 20 fps. Showing only the newest real frame while following was no
smoother (1.0 to 1.3 px against 1.0 to 1.4), so generation stays on.

While generation pauses (`KeepUp`, the load guard, Game first) the last real
frame goes on following (`followOn`), and the pairs are still analysed for the
buttons and the learner.

Not tried in a real game yet. Only a camera that turns where it stands is exact:
one that circles a character shifts the character too. A jump or a shot still
needs the game's frame. The 5 second log is preceded by `Follow the finger: ...`
whenever the state changes, with the reason when nothing is followed.

`framegen_v2_follow_test.cpp` simulates games (delay, inverted axis, smoothed
camera, uneven frames, menu, late touches) and drawn pictures (lens, tilt, dark).

## Switches (complex motion, phase 1)

Four switches in `Switches.h` turn individual changes on and off. The app's
frame generation test screen (three taps at the bottom right of the home
screen, then the gear) and, while frame generation is on, the in-game panel
set them live as buttons; they travel in the profile
text as `VIRTUAL_FRAMEGEN_CAMERA_MODEL`, `_CAMERA_EDGE`, `_MEDIAN`,
and `_ONE_SIDED` (`true` or `false`), so the
module reads them too. A game that does not set them runs the defaults:
everything on. None of them has run on a phone yet. On the
host the same switches are the environment variables `FGV2_CAMMODEL`,
`FGV2_CAMEDGE`, `FGV2_MEDIAN` and `FGV2_ONESIDE`.

- **cammodel**: off, the camera model (a homography fitted to the whole frame
  pair) is never used: not for the search start, the occlusion fill, the block
  decision or the final pass.
- **oneside**: off, content a vector carries off screen blends both real
  frames instead of taking one alone.
- **camedge**: at the screen edges during a turn, a block keeps a flow
  vector instead of the camera model when that vector moves at least 2 px
  unlike the camera and matches closely in both frames (an object on its own
  path). Elsewhere the camera model wins ties, as before. Letting the flow win
  ties, or keeping any flow match below the occlusion threshold, lost up to
  1.9 dB on the turn scenes in the host test.
- **median**: the 3x3 median vector replaces a block's own vector only when
  it matches about as well. A block whose own vector matches well (mean luma
  difference at most 6) and clearly better (by 1.5x plus 1.5) keeps it.

Host quality test (mean PSNR x4, 960x544, all three on vs all off; object
PSNR in brackets): square line 37.98 to 38.40 (19.59 to 19.92), random
shapes 20 27.59 to 28.53, two objects crossing 33.60 to 33.73, turn 15 +
edge object 24.56 to 24.70, fast pan 33.41 to 33.36, every other scene within
0.04 dB. At 1282x582 the gains are smaller (square line +0.42, shapes +0.44)
and no scene loses more than 0.02 dB. With all switches off the output
matches the code before them exactly.

## Fades and things that appear

A change of brightness breaks block matching, so a fade used to jump from one
real frame to the other. Switch **fades** (on by default,
`VIRTUAL_FRAMEGEN_FADES`, `FGV2_FADES`) does two things:

- the previous frame's luma gets the current frame's brightness (one gain and
  offset for the whole picture, from the two histograms) before the search;
- a tile that changed colour where it stands, with no match in either
  direction, blends its two frames.

Host quality test, mean PSNR x4, 960x544, off to on: screen fades 21 to 26 dB
to 46 to 55 dB, an object fading in 46.2 to 57.1 dB, many fading shapes 43.3 to
52.1 dB; the straight square over a flat background is unchanged. Not yet run on
a phone.

Cost, on every real pair: the histograms read pyramid level 3 (1/16 of the half
resolution), and the previous frame's pyramid is drawn a second time, fade or
not. Not measured on a phone.

## Limits

- Android 8.0+ (AImageReader with usage flags).
- Interpolation needs GLES 3.1. On GLES 3.0 frames pass through unchanged.
- Frame generation must be enabled before the game creates its surface. After
  that, the level and on/off apply live.
- As with every interpolator that has no depth buffer, small halos can appear at
  the edges of objects that cover each other.
