# Frame Generation v2: plan for distortion under complex motion

Status: investigation and plan only. No engine code is changed by this document.
Base: `dev` at 1cb78bb (9 December 2026), `shared/native/engine/FrameGenV2`.
Line numbers refer to that commit.

## Problem

A square moving in a straight line interpolates smoothly. Random shapes, direction
changes and objects moving independently of each other show distorted shapes and
objects at the wrong position, even though the generated frame rate is high. The fix
must not make the straight-line case worse.

## Summary

The engine is built for one dominant motion (a moving or turning camera) over large
textured areas. The recent camera-model work (camera homography, top search radius
±22, exact rotation arc, hold skip) solved that case well: camera turns gained up to
8 to 10 dB and the non-turn scenes stayed within 0.05 dB (`RESEARCH-camera-turn.md`).
It does not touch independent object motion, and `RESEARCH-camera-turn.md` §10 item 3
already notes that moving objects still rely on the block flow.

The strongest likely causes for the reported distortion:

1. **The hierarchical search loses small, fast, independent objects.** A small object
   disappears in the coarse levels; finer levels only search ±3 around predictors that
   all come from the background or the camera model.
2. **The 3x3 vector median erases minority vectors.** One vector covers a 16x16 cell, so
   an object that covers three or four of nine cells takes the background motion.
3. **Global hold and uniform phase timing.** The frame-wide hold and the uniform `t`
   make the counter show a high FPS while the content repeats or jumps. Since the
   camera model, the hold is also skipped during turns, so a failing independent object
   is now drawn wrong instead of held.

Suggested order: measure first without changing the algorithm, then cheap fixes
(real-interval timing, local instead of global fallback, confidence-aware filtering,
colour matching), then a stronger search (spatial, temporal and camera-residual
predictors, finer blocks, two-layer occlusion), then curved paths and dense
refinement. Every step passes the straight-line gate before it is merged.

## Why the straight line passes and complex motion fails

The straight-line square meets every assumption of the pipeline at once; each complex
test breaks at least one.

| Assumption in the code | Straight-line square | Complex motion |
|---|---|---|
| One vector per 16x16 cell is enough | one object, one motion | several objects and motion edges inside one cell |
| A child block moves like its parent in the pyramid | object is large and visible at every level | small object vanishes at coarse levels |
| One dominant motion (or one camera model) describes the background | background still, dominant motion zero | independent objects; the hidden region may belong to another object |
| Motion is linear between two frames | constant speed, the line is the true path | direction change: the in-between frame lands on the chord, not the curve |
| Luma is enough to match | clear contrast with the background | random colours can share the same luma |
| Most blocks find a match | almost no occlusion | heavy occlusion pushes the failed fraction over 30% and the nearer real frame is shown |

## Likely causes

Ranked from most to least likely. There is no on-device read-back of the vectors yet,
so each cause is a hypothesis to confirm by measurement.

| # | Cause | Where | How it shows | How to confirm |
|---|---|---|---|---|
| 1 | Hierarchical search loses small, fast objects | `kFlow` Shaders.h:225; top radius 22 at Interpolator.cpp:207; finer levels test parent, two parent neighbours, diagonal, zero and the camera model, then search ±3 | object lags, tears or moves with the background | read back L0 `flowF` for a 32 to 64 px object moving 40+ px per frame and compare with the truth |
| 2 | 3x3 median erases minority vectors | `kMedian` Shaders.h:370, on 16 px cells | an object covering four of nine cells or fewer takes the background motion | compare vectors before and after the median for 16, 32 and 48 px objects |
| 3 | λ=4 pulls vectors toward the prediction | `kLambda` Interpolator.cpp:13 | on flat surfaces the background or camera prediction wins | run λ = 0, 2 and 4 on the same scene and compare position error |
| 4 | Matching on luma only | `kLuma` Shaders.h:57; all matching on R8 | shapes whose colours have equal luma are invisible to the estimator | same scene with equal-luma colours against different-luma colours |
| 5 | Occlusion assumes one dominant background; splat priority follows match confidence, not depth | `kOcclusion` Shaders.h:644; `kSplat` Shaders.h:726 | two crossing objects swap which one is in front; halos; pieces of one shape dragged with another | crossing scene in both orders (A over B, then B over A) |
| 6 | Limited decision resolution and candidate set; camera shortcut near edges | `kDecide` Shaders.h:901 (per 4x4, three luma samples); `kCompose` Shaders.h:1047 (one of four neighbours, no diagonal) | stair steps on edges, curved shapes break, flicker between phases; objects near the screen edge during a turn take the camera motion | render the decision map (z and side) per phase as an image |
| 7 | Global hold and timing | hold at Shaders.h:1094 (`kHoldFraction` 0.3, skipped when `kCameraTrust` ≥ 0.35, Interpolator.cpp:24 and :38); `kUnexplained` Shaders.h:1073; `t = phase/phases` at Presenter.cpp:658 | high FPS but content repeats or jumps; during turns, wrong objects drawn instead of held | log `stats.a`, camera trust, the share of one-sided pixels per pair, and real-frame timestamp gaps |

Details worth attention:

- **Bias toward zero.** In `kDecide` the best error starts at the zero error minus 0.005
  (Shaders.h:984); in `kCompose` zero wins when it is 0.02 better (Shaders.h:1158).
  Inside flat shapes the errors tie, so zero wins, and at the edges this leaves
  remnants of the other frame.
- **Camera shortcut.** In `kDecide`, when the camera model is valid, the camera motion
  makes the block visible in only one of the two frames (it enters or leaves the
  screen, `edge > 0.5`) and the zero error is above 0.02, the block stores the camera
  vector and returns before any flow candidate is tested (Shaders.h:990). The camera
  candidate is also scored before the flow candidates and wins ties. In `kCompose`,
  unexplained pixels try the camera vector before falling back to the nearer frame
  (Shaders.h:1159). All of this is right for the background of a turn and wrong for an
  object that moves on its own, above all near the screen edges.
- **Timing.** When the presenter is late, `acquireAll` takes the newest frame and skips
  older ones, so one pair can span two or more game frames while the phases are spread
  over one interval. Vsync alignment in `presentAt` moves the display time while `t`
  stays uniform. `RESEARCH-camera-turn.md` H3 measured 7.75 ms RMS and 31 ms maximum
  timing error at 10 fps with ±30% jitter, and recommended real-interval pacing; it is
  not implemented yet (`Pacing.h` is unchanged on `dev`). The result is an uneven
  apparent speed: a wrong position with no shape distortion.
- **Linear model.** With two frames, any direction change puts the in-between frame on
  the chord, not the curve. This is not a bug, but it adds to the measured position
  error and has to be separated from the other causes. H4 in `RESEARCH-camera-turn.md`
  shows that a cubic path only helps when the endpoint velocities are reliable.
- **No temporal predictor for objects.** Each pair is estimated from scratch, apart
  from the previous camera model, so object decisions can change from pair to pair
  and edges flicker.

## Motion-estimation approaches on Adreno 750

Keep the current base (bidirectional hierarchical block matching, the same family as
AMD FidelityFX Optical Flow) and strengthen it rather than replace it: most causes are
in how the search and filtering work, not in the idea. Costs are relative estimates
against the current path; real numbers come from GPU timer queries on the device.

| Approach | Fixes | Relative cost | Risk to the straight line | Recommendation |
|---|---|---|---|---|
| Real-interval timing: `t` from the actual display time after vsync alignment and from frame timestamps, adjusted when a frame is skipped (H3) | 7 | almost none (CPU) | low | phase 1 |
| Local fallback instead of global: nearer frame or blend only in failed tiles; global hold only for scene cuts | 7 | low | low | phase 1 |
| Confidence- and edge-aware filter instead of the 3x3 median (keeps a minority vector when its match is good) | 2 | low | low | phase 1 |
| Colour matching (RGB or YCoCg) with a gradient term or census for lighting changes | 4 | 2 to 3 times the SAD reads | low | phase 1 |
| Treat the camera vector as one candidate among others: no early return near the edges, no tie priority | 6 | none | low (turn scenes are the guard) | phase 1 |
| 3DRS/EPZS-style predictors: same-level neighbours, previous pair's vector, dominant motion, zero, and a small residual search on top of the camera model (`RESEARCH-camera-turn.md` §10.3) | 1, 3, temporal flicker | low to medium | low, the parent vector stays a candidate | phase 2 |
| Finer blocks at L0: full-resolution 8x8, or overlapped blocks with stride 4 | 2, 6 | about 4 times the L0 flow work | low | phase 2 |
| Two hypotheses per cell (forward and backward) with layer order from bidirectional consistency | 5 | medium | medium | phase 2 |
| Quadratic motion from three frames (previous and current pair flow), falling back to linear when acceleration is near zero | linear model | low, no extra latency because it uses the past | medium unless it locks to linear at zero acceleration | phase 3 |
| Dense refinement of block vectors (DIS or pyramidal Lucas-Kanade) | 6, part of 1 | medium to high | low | phase 3 |
| Adreno hardware motion engine: `GL_QCOM_motion_estimation`, or `textureBlockMatchSADQCOM` in `VK_QCOM_image_processing` | speed, search offload | very low if supported | low as an extra candidate | short trial: check the extension list on the device first |
| Small flow network on the NPU (RIFE or IFRNet at low resolution) | 1, 5, 6 | high, unknown latency | medium | later exploration only |

Notes on the hardware options:

- `GL_QCOM_motion_estimation` gives one vector per block from an R8 texture, with an
  RGBA16F result. The specification leaves the block size and search range to be
  queried on the device. Being in the Khronos registry does not mean that the
  V@0762.41 driver exposes it, and `answer_assets/phase0_gles_probe.log` has no
  extension list.
- Qualcomm documents `textureBlockMatchSADQCOM` in Vulkan from SM8550 onward; the
  Snapdragon 8 Gen 3 is SM8650. The current path is GLES, so using it means a Vulkan
  analysis path.
- Both options work on luma only, so neither fixes cause 4 by itself.

## Phased plan

One change per experiment, each behind a switch (for example a `debug.rgt.fgv2.*`
property) so it can be compared on the device without a rebuild. Record the evidence
as before/after tables, like `RESEARCH-camera-turn.md` does.

1. **Phase 0: measure without changing the algorithm.** Asynchronous read-back
   (PBO + fence) of `flowF`/`flowB` before and after the median, `fieldF`/`fieldB`,
   tiles, blocks, stats and camera trust, plus a colour debug view of vectors and
   `side`. Extend the Mesa harness with the new scenes and position metrics below.
   **Exit:** each cause in the table is confirmed or ruled out with evidence, and the
   straight-line output is saved as the reference.
2. **Phase 1: cheap fixes.** In order: real-interval `t`, local instead of global
   fallback, camera vector as a plain candidate, confidence-aware filter, colour
   matching. **Exit:** position error in the random-shape scenes drops clearly, the
   held-frame share drops, the turn scenes stay within the allowance, and the
   straight-line gate passes.
3. **Phase 2: stronger search.** Predictors (same-level neighbours, previous pair's
   vector, dominant motion, camera residual), then finer L0 blocks, then two hypotheses
   per cell for occlusion. **Exit:** the small fast object and crossing scenes improve,
   and the analysis time per real frame stays within the budget of the chosen
   multiplier.
4. **Phase 3: extra quality.** Quadratic paths for curves, dense refinement, the
   hardware motion engine trial. **Exit:** direction-change scenes move toward the true
   path rather than the chord, with no regression in any earlier scene.
5. **Later:** a small NPU network, only if the earlier phases are not enough.

## Test plan

The straight-line test becomes a fixed gate: save its current output as the reference
before any change, and reject any change that scores below it.

**Straight-line gate (every change):**

- Save the current generated frames for every phase at x2, x4 and x8 as the golden
  reference.
- PSNR may not drop more than 0.1 dB below the reference in any phase, compared in
  paired runs of the old and new binary (host run-to-run noise on llvmpipe is about
  0.3 dB, so unpaired runs cannot resolve 0.1 dB).
- Square centre error at most 0.25 px, and its size (IoU with the true mask) does not
  drop.
- Zero held frames and zero one-sided pixels inside the square.
- On the device: the spacing of presented frames (standard deviation) and the
  vsync-aligned share do not change.
- The existing scenes keep the allowance used in `RESEARCH-camera-turn.md`: non-turn
  scenes within 0.05 dB, turn scenes within 0.3 dB.

**New scenes (host Mesa harness and device).** The current harness moves every object
at a constant velocity (`Obj` has a fixed `vx, vy`), so none of these exist yet:

| Scene | Exposes cause |
|---|---|
| 10 to 50 random shapes, 12 to 200 px, speeds up to 80 px per frame | 1, 2, 6, 7 |
| Small fast object over a panning background | 1, 2, 3 |
| Small fast object during a camera turn (6 and 15 degrees per frame) | 1, 6, 7 (camera shortcut and hold skip) |
| Two objects crossing, in both orders | 5 |
| Shapes with equal-luma colours | 4 |
| Direction change: zigzag, circle, bounce with acceleration | linear model |
| Flat shapes against textured shapes | 3, 6 |
| Thin lines 2 to 4 px, rotation and scaling | 6 |
| HUD over motion, and a scene cut | regression in current paths |
| Frame time jitter ±30% and skipped frames | 7 |

**Metrics per scene:** PSNR per phase; centre error of each object against the truth;
mask IoU of each object (for distortion); share of held frames; jitter of the apparent
speed between presented frames. In curved scenes the error is measured twice, against
the true path and against the chord, to separate the linear-model error from estimation
errors.

**Running:** the host test with every experiment (`ONLY=` keeps runs short), the device
test (PJD110) for every phase, with a video recording of the hard scenes. The harness
already prints PSNR and an oracle for turning scenes; it needs position metrics and the
scenes above.

## Open questions

- What exactly is the straight-line test (square size, speed, colour and background),
  and are the complex test shapes flat-coloured or textured? The answer changes the
  weight of causes 3 and 4.
- Does the distortion show with a still camera, during camera turns, or both? With the
  camera model, causes 6 and 7 behave differently in the two cases.
- Do Vulkan games go through the same FrameGenV2 through AImageReader, as the README
  says? Older `docs/` files describe a separate Bcore path.
- `answer.md` is not in the repository (only `answer_assets/`), so the other agent's
  evidence on the complex tests was not available for this plan.
- What analysis time per real frame is acceptable at x4? It sets how far phase 2 can go.

## Sources

- [QCOM_motion_estimation (Khronos specification)](https://skia.googlesource.com/external/github.com/KhronosGroup/OpenGL-Registry/+/d6b528643f82f668bea08b8a347e962ff6614fed/extensions/QCOM/QCOM_motion_estimation.txt)
- [Qualcomm: High-order filtering and block matching in Vulkan](https://www.qualcomm.com/developer/blog/2024/02/high-order-filtering-and-block-matching-new-image-processing-extension-vulkan-optimizes)
- `shared/native/engine/FrameGenV2/README.md` and `RESEARCH-camera-turn.md` on `dev`
- Code: `shared/native/engine/FrameGenV2` at 1cb78bb
