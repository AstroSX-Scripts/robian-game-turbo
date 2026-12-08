# Camera turns at very low game frame rate — research and fix

Status: research report for the Frame Generation v2 engine. Host measurements were taken on
Termux/Android with Mesa llvmpipe (software GLES 3.2); they are relative comparisons, not device
timings. The implementation that follows from this report is in the same commit series on `dev`.

**Evidence scope.** PSNR and timing are from the host harness; the pacing and path experiments are
deterministic host simulations. Perceived judder, real-device GPU cost, shader compile time and
driver behaviour were not measured and remain UNVERIFIED.

## 1. Problem

The engine receives the game's real frames and generates the in-betweens. At 10 source fps and a
large multiplier (x12) one pair of real frames spans a long time. When the game camera turns
quickly, the screen displacement between the two real frames is large (hundreds of pixels at the
edges) and non-uniform: a pure camera rotation reprojects through a homography, not a single
screen-space translation. The current pipeline matched 8x8 blocks on a luminance pyramid, fitted a
free 8-degree homography to the block flow, and composed by moving each pixel along one straight
line between the two frames.

Two independent failures appear at large turns:

1. the coarsest pyramid level cannot reach the true correspondence, so the flow and the camera fit
   fail and the frame falls back to a hold/plain blend (PSNR drops to "nearest frame");
2. even when the model is found, interpolating along a straight screen-space line is geometrically
   wrong for a rotation (the path is an arc; the error grows towards the edges).

## 2. Harness and scenes

`third_party/blackbox/Bcore/src/test/cpp/framegen_v2_quality/framegen_v2_quality.cpp` renders
synthetic frame pairs with known in-between frames and measures PSNR at t = 0.25, 0.5, 0.75 against
the truth. Turning scenes are a textured sphere seen through a 90-degree horizontal-FOV pinhole
camera with yaw/pitch; a static HUD (stripes) is drawn on top, like a game HUD. Two resolutions are
used: 960x544 and 1282x582.

New scenes added: `turn 15`, `turn 20` (yaw 20, pitch -3), `turn 30` (yaw 30, pitch 2). The harness
also computes an **oracle** ceiling for turning scenes: it reprojects the two real frames with the
exact known rotation (the HUD is copied from the previous frame, because a static HUD must not be
reprojected). The oracle is a lower bound on a perfect rotation-only interpolation; it is
deliberately conservative because it samples only one real frame per output pixel, while the engine
blends both.

## 3. Baseline

Mean PSNR over the three phases, 960x544 (nearest frame in parentheses):

| scene | 3 deg | 6 deg | 10 deg | 15 deg | 20 deg | 30 deg | 6 deg + grain |
|---|---|---|---|---|---|---|---|
| baseline | 37.80 (21.17) | 30.21 (18.50) | 25.48 (16.85) | 19.66 (16.08) | 15.74 (15.74) | 15.77 (15.77) | 19.37 (16.07) |
| oracle | 31.39 | 31.51 | 27.54 | 28.42 | 28.20 | 27.73 | 20.84 |

At 1282x582 the baseline collapses already at 15 deg:

| scene | 3 | 6 | 10 | 15 | 20 | 30 | 6 + grain |
|---|---|---|---|---|---|---|---|
| baseline | 36.96 | 30.31 | 24.86 | 15.91 | 15.67 | 15.84 | 19.94 |
| oracle | 32.16 | 32.56 | 28.97 | 29.73 | 30.45 | 29.54 | 20.92 |

The non-turning scenes are the regression guard: `pan+object+HUD` 37.77, `fast pan` 33.15, `two
objects crossing` 33.49, `camera pan only` 41.72 (960). At 1282: 38.79, 34.47, 35.04, 42.10.

The oracle values answer the first question: there is 12-14 dB of headroom at 15-30 deg. A
geometrically correct rotation interpolation can reach the high twenties, so the observed 15.7 dB is
not a fundamental limit of two-frame interpolation.

## 4. Root cause measurements

A temporary read-back of the engine's own state (flow confidence, camera validity, trust, fitted
matrix; removed before the commit) produced these observations at 960:

* Flow confidence degrades around 12 deg and collapses after ~14 deg. The camera fit is valid up to
  14 deg and invalid at 16 deg; the global hold engages at 20 deg.
* The free fitted homography at 20 deg is already close to the true rotation in the normalized
  coordinates used by the engine (principal point 0, focal 1): its rows differ from the exact
  rotation by about 0.001 after Gram-Schmidt, but the raw perspective terms carry ~6% error.
* Forcing the compose pass to use the fitted camera homography for every confident camera block
  (instead of the per-block flow) *reduced* quality (20 deg: 18.63 dB). Even a perfect free
  homography is only an approximation to the rotation path; a straight line between the two
  projected points is wrong for a turn.
* Increasing the number of camera-fit iterations (2 -> 4) changed 20 deg by +0.09 dB; the
  regularisation weight (1e-3 vs 1e-5) changed nothing.
* Extending the pyramid with one coarser level and a top search radius of 12 fixed the reach
  (camera valid to 30 deg) and, with a relaxed corner test, raised 20/30 deg to 20.60/18.72 dB. But
  the extra level also cost `fast pan` 33.15 -> 28.64 dB: a 30x17 top level has only 12 blocks and
  the coarse flow seed locks the fine refinement onto a wrong (object/background) match. That
  regression is not acceptable.
* Orthonormalising the fitted rows (Gram-Schmidt) on its own changed turning scores by less than
  0.1 dB. The fit was not the dominant error; the path model was.

Two separate conclusions: (a) reach must be extended without adding a harmful extra pyramid level;
(b) compose must follow the rotation arc, not a straight line.

## 5. What the industry does (verified sources)

* **Engine motion vectors + depth.** DLSS 3/4 Frame Generation uses the game's motion vectors and
  depth plus an optical-flow field; DLSS 4 replaces the hardware optical-flow accelerator with an
  AI flow model and paces generated frames in the display engine. It is explicit that large motion
  is hard and that motion vectors/depth do not make it trivial (UI, particles, specular). FSR 3
  uses FidelityFX Optical Flow together with game motion vectors. These are the highest-quality
  route but require cooperation from the game/engine; a generic module or virtual environment
  cannot count on them. [1][2]
* **Pyramidal block flow.** FidelityFX Optical Flow works on 8x8 blocks, builds a 7-level luminance
  pyramid, searches a 24x24 window (8 px radius) around the previous estimate, median-filters, and
  upsamples with 4 candidates; the documented maximum tracking movement is 512 px. Our engine is
  the same family (8x8 blocks, pyramid, prediction + 4 candidates, median), so the failure at high
  angular velocity is the documented large-displacement limit, not a different algorithm. [3][4]
* **Recursive search / MEMC.** 3-D recursive search block matching (3DRS) reaches large motion with
  a small candidate set from the spatio-temporal neighbourhood; hierarchical variants use
  coarse-to-fine block matching and large search ranges to avoid local minima. This supports
  candidate/prediction-based reach rather than a brute-force full search. [10][11]
* **Rotation estimation without engine data.** Log-polar/pseudopolar Fourier phase correlation can
  recover arbitrary rotation and scale from the images alone. It is a valid alternative for the
  global camera term, but it needs an FFT/log-polar path and a second translation stage; the
  homography fit already available in the engine is cheaper and also handles translation/zoom. [4][5]
* **Reprojection / timewarp.** Asynchronous orientation-only timewarp is a pure rotation warp and is
  cheap; it is exactly the geometry needed for a turning camera. Positional timewarp adds depth for
  translation and needs disocclusion handling. The rotational part is well established and is the
  basis of the fix here. [10][11]
* **Neural VFI.** RIFE targets real-time interpolation on desktop GPUs; ExtraNet/ExtraSS
  extrapolate instead of interpolating to cut latency but need G-buffers and trained networks.
  None of this is viable inside a per-frame mobile GLES engine that shares the GPU with the game,
  and published latency figures are for desktop GPUs, not this device class. [6][7][12]

## 6. Hypotheses and outcome

| # | Hypothesis | Test | Result | Decision |
|---|---|---|---|---|
| H1 | Use game motion vectors/depth | literature + engine capabilities | best ceiling, but no engine integration in virtual/module path | out of scope for this engine |
| H2 | A coarser pyramid level fixes reach | add level, radius 12 | reach fixed (20/30: 20.6/18.7 dB) but `fast pan` 33.2 -> 28.6 dB | rejected |
| H3 | Real pair interval pacing beats a smoothed period | host simulation (§7) | smoothed RMS timing error 7.75 ms, max 31.1 ms, speed sd 13.8%; real interval exact | keep as next step |
| H4 | A curved path (Hermite/cubic) beats linear | host numeric test (§7) | linear max position error 0.075; exact-velocity cubic 0; cubic with +/-20% velocity error 0.065 | use a *reliable* path model, not noisy vectors |
| H5 | Fit a rotation and reproject along the exact arc | implement, measure | 20/30 deg: 24.18/22.77 dB at 960, 24.06/22.24 at 1282; no non-turn loss | **adopted** |
| H6 | Neural VFI/refinement | literature | 16-250 ms on desktop GPU at low res | not viable on-device |
| H7 | Log-polar phase correlation for rotation | literature | valid, more machinery than homography | fallback only |
| H8 | Intercept camera matrices/touch | scope | requires engine/game cooperation | out of scope |

## 7. Host experiments for the remaining hypotheses

### H3 — pacing with a smoothed vs the real pair interval

2000 pairs, nominal 10 fps, interval jitter +/-30%, x12, constant-velocity content. A generated
phase k/12 shows content at `prev + phase*realInterval`; with a smoothed period it is presented at
`prev + phase*m*(period/m)`. Numbers from `framegen_v2_pacing_test.cpp`:

| pacing | RMS timing error | max error | apparent-speed sd |
|---|---|---|---|
| smoothed period (`updatePeriod`) | 7.750 ms | 31.133 ms | 0.1378 |
| real pair interval | 0.000 ms | 0.000 ms | 0.0000 |

At 10 fps a 31 ms error is about a third of a real frame: generated frames are shown at the wrong
wall-clock time even when their geometry is right, which is perceived as judder. The engine already
has `updatePeriod`/`planPhases`; using the current pair interval for the phase step is a small,
host-testable change and is recommended next.

### H4 — linear vs curved interpolation path

One pair of an accelerating motion `d(t) = t + 0.3 t^2` (`d'(0)=1`, `d'(1)=1.6`):

| model | max position error | velocity jump at pair end |
|---|---|---|
| linear | 0.0750 | 0.3000 |
| cubic Hermite, exact endpoint velocities | 0.0000 | 0.0000 |
| cubic Hermite, velocities +/-20% error | 0.0650 | - |

The cubic is only a little better than linear when endpoint velocities are noisy. This is why the
fix uses a *rotation fitted from many blocks* (a reliable global model) rather than trying to fit a
curved path to per-block flow.

## 8. Adopted fix

Two changes in the shared engine (`Interpolator.cpp`, `Shaders.h`), no target-specific code:

1. **Reach the large motion.** The coarsest top search radius is increased from 8 to 22 level
   pixels. This is the same "extend the search, not the pyramid" idea used by hierarchical block
   matchers [8][9], and it keeps the existing 4-level pyramid so the `fast pan` regression from an
   extra coarse level does not occur. At 960 the top level is 16 full-resolution pixels per level
   pixel, so 22 covers ~352 px (a 20-30 deg turn at the tested FOV); at 1282 it covers the larger
   pixel displacement. This replaced the earlier failed extra-level experiment.
2. **Follow the rotation arc.** The free homography is projected onto the rotation family by
   Gram-Schmidt on its rows when it explains almost as many samples as the free fit (rotation
   inliers >= min inliers and >= 80% of the free inliers). A new `cameraRotation` path reconstructs
   the axis-angle of that matrix and, for a camera-decided block, samples the previous frame at
   `R(-t*theta)` and the current frame at `R` of the same ray, with the existing visibility rule.
   This is the orientation-timewarp geometry [10][11], applied per pixel. Below ~3.4 deg/frame the
   arc sag is under half a pixel and the old linear path is kept (it is slightly more accurate
   there because it uses the per-block fit); above that threshold the exact arc is used.

The camera texture gains one flag (rotation vs free) in texel 6; the decision pass is unchanged.

## 9. Final measurements

960x544, same harness and scenes (mean PSNR, nearest in parentheses):

| scene | baseline | final | delta |
|---|---|---|---|
| pan+object+HUD | 37.77 | 37.78 | +0.01 |
| fast pan | 33.15 | 33.19 | +0.04 |
| two objects crossing | 33.49 | 33.49 | 0.00 |
| camera pan only | 41.72 | 41.72 | 0.00 |
| turn 3 | 37.80 | 37.73 | -0.07 |
| turn 6 | 30.21 | 33.21 | **+3.00** |
| turn 10 | 25.48 | 27.46 | **+1.98** |
| turn 15 | 19.66 | 26.50 | **+6.84** |
| turn 20 | 15.74 | 24.18 | **+8.44** |
| turn 30 | 15.77 | 22.77 | **+7.00** |
| turn 6 + grain | 19.37 | 19.42 | +0.05 |

1282x582:

| scene | baseline | final | delta |
|---|---|---|---|
| pan+object+HUD | 38.79 | 38.79 | 0.00 |
| fast pan | 34.47 | 34.47 | 0.00 |
| two objects crossing | 35.04 | 35.04 | 0.00 |
| camera pan only | 42.10 | 42.10 | 0.00 |
| turn 3 | 36.96 | 36.95 | -0.01 |
| turn 6 | 30.31 | 33.71 | **+3.40** |
| turn 10 | 24.86 | 27.76 | **+2.90** |
| turn 15 | 15.91 | 26.12 | **+10.21** |
| turn 20 | 15.67 | 24.06 | **+8.39** |
| turn 30 | 15.84 | 22.24 | **+6.40** |
| turn 6 + grain | 19.94 | 20.11 | +0.17 |

Regression gate: every non-turning scene is within 0.05 dB; turn 3/6/10 are not worse (3 deg is
-0.07/-0.01 dB, inside the 0.3 dB allowance); 20 deg reaches the >=24 dB target at both resolutions
and 30 deg is clearly above the nearest frame (22.8/22.2 vs 15.8). Host timing on llvmpipe is
noise-dominated; representative paired runs were analysis 1849 -> 1764 ms and in-between 412 -> 371
ms at 960 (final actually lower on that run), and analysis 2309 -> 2544 ms, in-between 536 -> 484 ms
at 1282. The only added per-pixel work is the rotation path on camera blocks of strongly turning
frames; the larger top radius runs on the smallest grid of the pyramid.

## 10. Residual gap and ranked next work

At 20 deg the final is 24.2/24.1 dB against an oracle of 28.2/30.5 dB; at 30 deg 22.8/22.2 against
27.7/29.5. The rest is not the arc any more:

1. **Use the exact arc in the decision/match cost too.** `kDecide` still scores the camera
   candidate with the linear `cameraAt`; a rotation block can be rejected or mixed with flow
   candidates that are themselves wrong at 20-30 deg. Scoring the exact rotation residual should
   close part of the gap. (Highest value, small change.)
2. **Real-interval pacing (H3).** 7.75 ms RMS / 31 ms max timing error and 13.8% speed variation at
   10 fps +/-30% jitter; the phase step should come from the current pair interval, not only the
   smoothed period. Pure change in `Pacing.h`/`Presenter.cpp`, host-testable.
3. **Rotation-aware local objects.** The global rotation is exact now; moving objects still rely on
   the flow, which is poor at >=20 deg/frame. A per-block residual on top of the rotation (warp by
   rotation, then search a small residual) is the natural extension of the camera candidate.
4. **Neural refinement / engine motion vectors.** Highest ceiling per the literature, but a shared
   GLES engine on-device cannot pay RIFE/AMT latency, and the virtual/module path has no engine
   matrices or depth; keep as a research track, not a near-term change.

## 11. References (verified while writing this report)

1. NVIDIA, "DLSS 4: Transforming Real-Time Graphics with AI" — https://research.nvidia.com/labs/adlr/DLSS4/
2. AMD GPUOpen, "FidelityFX Optical Flow" — https://gpuopen.com/manuals/fidelityfx_sdk/techniques/optical-flow/
3. "Large displacement optical flow: coarse-to-fine, occlusion and motion segmentation" (PMC) — https://pmc.ncbi.nlm.nih.gov/articles/PMC9668979/
4. J. N. Sarvaiya et al., "Image registration using log-polar transform and phase correlation" — https://doi.org/10.1109/tencon.2009.5396234
5. B. S. Reddy, B. N. Chatterji, "An FFT-based technique for translation, rotation, and scale-invariant image registration" — https://doi.org/10.1109/83.506761
6. J. Guo et al., "ExtraNet: real-time extrapolated rendering for low-latency temporal supersampling" — https://doi.org/10.1145/3478513.3480531
7. S. Wu et al., "ExtraSS: A Framework for Joint Spatial Super Sampling and Frame Extrapolation" — https://doi.org/10.1145/3610548.3618224
8. G. de Haan et al., "True-motion estimation with 3-D recursive search block matching" — https://doi.org/10.1109/76.246088
9. A. Heinrich et al., "Optimization of Hierarchical 3DRS Motion Estimators for Picture Rate Conversion" — https://doi.org/10.1109/jstsp.2010.2063014
10. Meta, "Asynchronous Timewarp Examined" — https://developers.meta.com/vr/blog/asynchronous-timewarp-examined/
11. Meta, "Introducing ASW 2.0: Better Accuracy, Lower Latency" — https://www.meta.com/blog/introducing-asw-2-point-0-better-accuracy-lower-latency/
12. Z. Huang et al., "Real-Time Intermediate Flow Estimation for Video Frame Interpolation (RIFE)" — https://arxiv.org/html/2011.06294

All quantitative claims above are either from the cited pages or from the host harness/simulations
in this repository. Claims about device behaviour and about engines that require per-game
integration (DLSS/FSR use of motion vectors) are marked in the text as out of scope for the generic
virtual/module path rather than as measured results.
