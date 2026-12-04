# Motion-compensated frame generation

Virtual frame generation has one fixed algorithm: Balanced. There is no
algorithm index, setting or runtime variable; older `VIRTUAL_FRAMEGEN_ALGORITHM`
and `VIRTUAL_FRAMEGEN_BLEND` entries are ignored. GLES and Vulkan always use
the same bidirectional motion estimation and interpolation path.

Vulkan and GLES estimate previous-to-current and current-to-previous block flow,
including subpixel refinement, then inverse-warp at each intermediate phase.
Stationary patches are valid matches. Inconsistent flow, out-of-bounds samples,
and photometric disagreement select a reliable endpoint instead of blindly
cross-fading two images. This is a coarse-to-fine block search, not a neural
model or a full image pyramid. It cannot guarantee recovery of hidden content,
HUD separation, or motion vectors from game engines. Vulkan still shares its
existing history-resolution and presentation limitations.

Gradle generates both Vulkan SPIR-V headers from source using the NDK glslc.
For a native build on Termux, set RGT_GLSLC to the executable path if needed.
Direct ndk-build users must generate both headers (see build_shaders.py) or pass
RGT_FRAMEGEN_SHADER_DIR pointing to a directory containing them.

Validation checklist: compare x2 and x4; pan a textured scene,
move across a foreground/background boundary, test stationary UI and scene cuts,
and compare sourceFPS, generatedSubmitFPS, timedGeneratedFPS and GPU cost on
real hardware. A successful submission alone does not prove a visible frame.

## Conservative warp validation

Both flow directions must agree at their corresponding endpoints, have low
matching error, and pass inverse-warp convergence and photometric checks.
Displacements above 48 output pixels and unverified or occluded regions use
an unwarped real endpoint. This deliberately prioritizes avoiding geometric
distortion over interpolating every pixel; rejected areas can still judder.

## Two-grid motion estimation

The coarse 64-output-pixel grid searches broad motion with a wide nine-tap
patch. The fine 16-output-pixel grid selects a coarse parent using its own
patch cost, then refines down to half a motion pixel. Both grids encode
vectors in half-resolution motion coordinates. Vulkan uses separate
half-resolution endpoint images; GLES estimates in the same coordinate
space using its full-size endpoint textures. This is hierarchical flow-grid
search, not a full image-mipmap pyramid or a dense neural flow model.

Resolve evaluates coherent forward and backward displacement hypotheses
with a local photometric patch and consistency at both endpoints. It uses
continuous quality weighting rather than the previous hard 60%/48-pixel
cutoff. Very unreliable pixels retain an original endpoint. Distortion and
ghosting are still possible; evaluate in actual games before increasing FG.

The additional history/flow images consume GPU memory and the second search
pass increases compute cost. No extrapolation or three-frame prediction is
implemented here.

## Fixed Balanced algorithm

Balanced uses the same two-grid bidirectional flow estimator in GLES and Vulkan,
then validates coherent forward and backward hypotheses at each output pixel.
The resolve includes endpoint refinement, local patch checks, global-motion
candidates, isolated-translation validation, and fallback handling for weak or
occluded matches. Diagnostic sampling inspects this production resolve; it does
not switch generated frames to a debug interpolation path. The estimator works
from captured images and has no access to game layers, depth, UI alpha or camera
matrices.

Presentation pacing remains backend-specific. It schedules generated output but
does not select or alter the motion-estimation algorithm.

When EGL display timestamps are available, VirtualFrameGenCadence reports
native vs synthetic actually timestamped presentations, min/mean/max frame
intervals, and invalid timestamp count. This metric applies to in-game GLES;
Direct SurfaceControl and Vulkan use their existing backend-specific logs.

## Independent GLES preparation and presentation

The shared-context GPU worker produces separate AHardwareBuffer images and
exports acquire fences into a bounded ring (eight output slots). A second
thread issues SurfaceControl transactions near the planned display slots,
never in a GPU-generation batch. Native endpoints reserve a ring slot; late
or stale synthetic images are retired behind their GPU fence. Interpolation
uses smoothed source cadence and estimated display-slot spacing, re-anchoring
late pairs. This is an estimated refresh-grid scheduler, not a hardware
vsync callback or a guarantee of display timing. Additional buffering may
increase memory use and input latency. All generated phases use Balanced.

Direct GLES now counts unique kernel present-fence signal timestamps instead
of transaction completion callbacks. Devices without usable sync-file timestamps
report missing/untimestamped feedback rather than claiming exact displayed FPS.
VirtualFrameGenCadence logs native/synthetic presentation rates, interval min,
mean, max and deadline lateness; gpuLate and expired are cumulative counts.
VirtualFrameGenMotion samples 576 pixels asynchronously every two seconds,
comparing the candidate to both source endpoints. This is a novelty proxy, not
proof of correct motion.
Vulkan and in-game GLES presentation mechanisms are unchanged by this revision.

## Low-source-rate cadence and weak motion

Vulkan uses the full source period for output spacing instead of capping it at
50 ms. At 15 FPS and x8 on a 120 Hz display, the target is one output per
8.33 ms. Timestamped batches have additional scheduling lead. The direct GLES
ring contains 12 slots, allowing eight outputs plus outstanding release fences;
this increases GPU memory usage and does not guarantee that every slot is free.

GLES and Vulkan probe nearby forward and backward vectors when the interpolation
match is weak. Uncertain pixels use the resolve's endpoint and confidence
handling; no alternate interpolation mode is selected. This may still introduce
ghosting and is not true motion reconstruction.
The implementation still uses two real endpoints, not recursive interpolation.
Vulkan still uses the game's presentation queue. Check actual displayed timing
and motion on hardware before claiming 120 FPS output.

## Sharp interpolation and isolated translation

The Balanced resolve avoids mixing a warped result with an unwarped silhouette.
Low-confidence regions keep a real endpoint. A conservative rigid-translation
hypothesis is computed once per real pair: detect a stable flat background,
refine the isolated foreground's
bounds, and validate its translated appearance. Accepted translations use
subpixel inverse warping of both aligned endpoints. Reject clipped objects,
changing shapes and textured backgrounds; those still use the local flow path.
This is not a general dense optical-flow replacement or recursive interpolation.
Vulkan now retains full-resolution FG endpoints independent of motion blur.
Its pre-recorded phases use exact fractions for the number of acquired images.
The game's WSI capacity still limits how many frames can be presented: five
spares at 15 FPS yield six outputs (90 FPS), not eight (120 FPS).

## Driver compatibility recovery

The Vulkan flow shader no longer embeds the large isolated-foreground image
scan. That scan has its own optional compute pipeline, dispatched only after
local flow and metadata initialization. If the driver refuses it, local motion
interpolation remains active. If the advanced resolve fails, the previous
compact resolve shader is attempted. Logs identify each shader/pipeline and
its VkResult. Both Gradle and the standalone shader builder generate all four
SPIR-V sources. The fallback is a compatibility path, not a guarantee of
correct motion or a solution to WSI image limits.

The GLES capture slot is released only after its history copy fence signals,
before interpolation dispatches. An interrupted wait during normal shutdown
does not report a backend error or return an unsynchronized slot to the
producer. Actual driver compatibility and presentation must be tested on
Android.

## Partial visibility at screen edges

The optional isolated translation detector now accepts clipped bounds when
at least one corresponding edge remains visible in each axis. It validates
the shift against overlapping image content rather than requiring the entire
foreground to be visible. At image boundaries the resolve samples the
available aligned endpoint instead of blending with an invented background
pixel. Both GLES and Vulkan use the same rule. Fully invisible objects and
discontinuous opposite-edge reappearances remain ambiguous with only two
source frames; the detector rejects these rather than inventing motion.
The optional Vulkan pipeline and existing compatibility fallback are retained.

## GLES driver recovery

The foreground detector is compiled as an optional fragment program, separate
from the local-flow program. Its failure no longer prevents initialization of
ordinary motion interpolation. A previously working compact resolve is tried
if the advanced resolve fails. Named program messages and driver link logs
identify the failing stage. The global pass clears isolated metadata before
each pair, including when the optional program is unavailable.

## Temporal edge recovery

The isolated-motion pass retains its previous validated displacement in
ping-pong metadata textures. For a stable flat-background scene, a newly
visible object near the predicted entry edge or a disappearing object near
the exit edge can use the preceding measured velocity. An opposite-edge
reappearance is accepted only if the orthogonal bounds, foreground color,
and travel distance are consistent. The resolve independently shifts the
visible endpoint pieces rather than moving a ghost across the screen.
No third image is buffered and no additional source-frame latency is added.
The heuristic deliberately rejects ambiguous or unrelated scenes and cannot
recover a new object's exact motion without valid history. It remains optional
on both graphics APIs.

## Timestamped Vulkan FIFO pacing

Sparse source tests can submit 15 generated images per source pair while
the driver reports only part of their presentation history. The Google
timing extension explicitly permits limited retained history. Do not
interpret an unreported ID as a proven dropped frame. Poll timing between
presents and during bounded waits; record real and synthetic IDs, pending
and expired/unreported records, maximum observed presentation gap, and
lateness relative to requested timestamps.

For timestamped FIFO batches of at least seven extra images, limit
enqueue lead to three refresh periods while a bounded wait budget remains
(one third of the observed source period, at most 80 ms). Retain requested
timestamps and original image ownership. This is a transitional pacing
experiment: it can add render-thread latency and the lead bound relaxes
when the budget expires. Short batches retain the existing policy.
No independent Vulkan SurfaceControl/AHardwareBuffer backend is implemented
by this change. The Android test must confirm source cadence, actual display
gaps and timing coverage before interpreting an FPS counter as smoothness.

## Motion estimation precision and complex-scene validation

The forward and backward flow fields now use RGBA16F in GLES and Vulkan.
The global metadata remains RGBA8 because its byte-encoded isolated-motion
protocol is shared with the diagnostics and recovery passes. Vulkan uses a
separate global compute shader so its storage-image declarations match that
metadata format. Local displacement is no longer rounded before storage and
the local search accepts candidates as far as 128 half-resolution pixels.
The coarse pass searches its whole range exhaustively (see "Exhaustive coarse
search" below). Compact flat
regions are checked against their visible bounds before zero flow is accepted;
small apparent displacements are left to the ordinary matcher because their
boundary measurements are too ambiguous. Cells matching all four image
corners skip that boundary search to avoid scanning a uniform background.
The resolve selects initial flow cells using endpoint color and proximity at
object edges. The isolated rigid-translation detector rejects sampled rows or
columns containing separate foreground runs. GLES and Vulkan use matching
flow estimation and edge selection logic. Detailed motion diagnostics sample
the same production Balanced resolve used to render frames.

These changes retain the existing two-grid block matcher. They do **not**
implement a four-to-five-level image pyramid, full-resolution dense flow,
an explicit occlusion image, or a general reconstruction of newly exposed
pixels. The existing forward/backward agreement, patch validation, and local
gap recovery remain in use. Rotation and scaling are still local similarity
hypotheses rather than a scene-wide deformable motion model. Two endpoints
cannot determine an unobserved direction change within a source interval;
the existing limited history only supports previously validated edge motion.

The Mesa GLES image test renders independent intermediate reference frames
and estimates flow from its two rendered endpoints. It reports RGB PSNR,
8-by-8-window SSIM, and foreground silhouette disagreement at 256x128. For
straight translation the previous and new variants both measured 50.46 dB,
0.9993 SSIM, and one silhouette pixel of error. Crossing objects improved
from 27.31 to 27.81 dB and 125.3 to 98.0 silhouette pixels. Deceleration
improved from 32.97 to 33.57 dB and 89.3 to 80.3 silhouette pixels. In eight
seeded random pairs, PSNR stayed equal or improved within the displayed
precision; one pair improved from 30.64 to 30.82 dB and 132.3 to 126.3
silhouette pixels. A textured camera scene with a static HUD measured only
about 12.47 dB, despite zero measured HUD error. These numbers do not
establish a general fix for unpredictable motion; the camera result and
remaining object-boundary errors need more algorithm work.

Validated with `RGT_GLSLC=glslc ./gradlew assembleDebug test -x spotlessApply`,
`glslc` for the changed compute shaders, and
`proot-distro login debian -- python3 third_party/blackbox/Bcore/src/test/cpp/framegen_isolated_translation_test.py`.
The EGL test uses Mesa and currently reads flow back through RGBA8, so it does
not measure the added half-float precision directly. The Adreno 750 format
probes are recorded in `answer.md`. The rebuilt `framegen_device_test.cpp`
passed on that device: all five GLES programs compiled, the recovery images
and 75 straight-edge intermediate images matched their references, and the
asynchronous readback ring passed. This test does not exercise the complete
production pipeline or measure random-scene image quality on the device.

`./gradlew connectedCheck` could not create its ADB bridge because this
Termux installation's Gradle SDK points to an incompatible host ADB binary.
Installing the built APKs and running the instrumentation runner through
Termux ADB executed 15 tests: 10 passed and 5 failed. The failures were a
Compose hierarchy test, two frame-generation cadence/throughput tests,
a raster-scaling viewport test, and a Vulkan checkerboard blending test.
The two frame-generation tests reported zero generated submissions or a
source-throughput decrease. A standalone retry of the playback test failed
after its EGL window was destroyed. After the uniform-background shortcut,
the standalone throughput test still failed during generation retirement
(reported source rate 60.3 FPS). These are unresolved device results;
the present change is not verified for production playback. Per-stage GPU
latency, GPU memory, and random-scene captures of the built app still need
measurement with a stable on-device session.

## Nonlinear motion: propagation estimator and trajectory resolve

### Why straight motion worked and curved/rotating motion did not

Straight motion of a single object on a flat background was handled by the
isolated rigid-translation detector, not by the local flow path. With that
detector disabled, a translating flat square fell from 68.8 dB to 25.5 dB in
the end-to-end test, the same level as the rotating cases. The local path had
these defects:

* Textureless blocks returned "zero motion, confidence 1.0", although a flat
  patch matches every displacement inside its region (aperture problem).
* Blocks were searched independently; the only tie-breaker was a penalty on
  vector length, so ambiguous and edge-aligned blocks drifted toward zero.
  Over half of the blocks of a moving flat object had more than 2 px error.
* The similarity (rotation/scale) retry stored the translation found under a
  rotated patch together with the rotated patch's cost as confidence. This
  wrote confident, unrelated vectors (e.g. (-7.7,-15.6) for true (6.8,2.5)).
* The resolve read the vector stored at the output pixel instead of the one
  at the trajectory's source point, chose one 8 px cell per pixel (no
  representation of a rotating, linearly varying field), required forward and
  backward fields, both confidences and a full 3x3 patch to agree, and
  otherwise switched to the nearer real frame. Every pixel revealed or covered
  by a moving object fails that test, so silhouettes tore and popped.

### Estimator

After the fine search, three ping-pong propagation passes (`fgFine==3` in
GLES, push-constant phase 3 in Vulkan) re-evaluate each block against its own
patch using: its vector, the vectors of nearby blocks, and a robust local
affine prediction (iteratively reweighted least squares over a 5x5 block
neighbourhood weighted by confidence and colour similarity). The affine model
is exact for rotation, scaling and shear. A small consensus bias breaks
near-ties toward the surrounding surface instead of toward zero; the winner
gets a half-pixel polish and a parabolic sub-pixel fit. Textureless blocks
now report zero confidence and are filled only by propagation. The rotated-
patch retry and the flat-region boundary heuristic were removed. The fine
search writes `flowRaw`/`fgForwardRaw` fields; the last propagation pass writes
the published fields. Flow encoding and all other passes are unchanged.

### Resolve

For each output pixel the resolve takes the best supported vector of the
surrounding forward/backward cells and the best supported vector that moves
differently (two motion layers). Each layer is projected to its trajectory
through the pixel by fixed-point iteration on the field (x0 + t*F(x0) = uv),
using only cells of the same layer, so rotating fields are interpolated and
objects are not averaged. Trajectories are verified photometrically with a
silhouette-tolerant test (centre plus the better two of four neighbours). If
none verifies and the layers differ by more than two motion pixels, occlusion
is resolved one-sidedly: a layer is shown from the endpoint where it is
visible when the other endpoint's pixel moves with the other layer and the
visible sample's own field confirms the trajectory. The isolated translation
path, stationary-gap recovery, camera candidate and nearest-endpoint fallback
are kept. The compatibility resolve is unchanged.

### Measurements

`src/test/cpp/framegen_motion_quality_test.py` runs the production GLES pass
sequence (RGBA16F fields, propagation, metadata history) on Mesa and compares
each generated phase with an independently rendered image. Before -> after,
motion-region PSNR / mean gross-error pixels per frame (pixels no 1 px
misalignment can explain):

| scene | before | after |
|---|---|---|
| linear flat / textured | 68.8 / 0.0, 51.9 / 0.0 | unchanged |
| curve (translation only) | 30.6 / 0.0 | unchanged |
| arrow on curve, turning with heading | 18.8 / 38.8 | 22.4 / 3.9 |
| textured rect on curve, turning | 21.2 / 63.3 | 26.1 / 3.5 |
| flat arrow spinning while moving | 20.8 / 19.1 | 23.7 / 0.4 |
| textured rect spinning while moving | 24.2 / 13.1 | 28.3 / 0.1 |
| accelerating, spinning arrow | 26.8 / 1.6 | 27.3 / 0.1 |
| irregular random walk with rotation | 20.0 / 9.2 | 19.5 / 5.1 |
| two objects, curve + spin | 21.9 / 30.9 | 23.3 / 7.6 |
| flat square on panning texture | 21.5 / 29.6 | 22.1 / 20.0 |

In-place rotation of a single flat shape is roughly unchanged in PSNR (about
-1 dB on rotate-flat) with fewer gross errors. On Mesa (CPU, not a GPU proxy
for absolute time) motion estimation costs about 2.5-3x and the per-generated-
frame resolve about 1.1-1.6x the previous implementation. Two extra
flow-sized RGBA16F images are allocated per direction set.

Remaining limits: a flat object moving over a textured background has motion
evidence only at its trailing edge, so its leading edge still errs; detail
smaller than one 8 px block (e.g. concave corners of a rotating shape) is
approximated; two frames cannot reveal a direction change inside one source
interval. Device GPU time and visual results in real games still need to be
measured with the existing GPU timers.

## Exhaustive coarse search

Several flat-shaded objects moving fast (the device recording showed torn,
block-notched squares and circles) broke the coarse search. Its nine-tap
patch samples a 64 px cell sparsely, so on flat-shaded content its cost is
piecewise constant: greedy descent (steps 32, 16, ... 1 from zero or from the
two 64/96 px jumps) stopped on a plateau and reported a wrong vector, often
the saturated 64 px jump, with full confidence. The fine search and the
propagation passes then spread it. With a single object the isolated
translation path hid this; with several objects, or motion beyond the fine
search's reach (about 30 output px per source frame), it showed directly.

The coarse grid now evaluates every shift on a 4 half-pixel lattice up to 60
half-resolution pixels in each axis, then refines at steps 2 and 1. Candidates
stop being sampled once their partial cost exceeds the best, so most of the
961 lattice shifts cost one or two taps; coarse cells are few (about 650 at
1080x2400). On
repetitive texture a distant alias can fit marginally better than the true
shift, so a lattice shift must beat the previous frame's motion by 0.01.

Measured with the scenes added to the quality test (gross-error pixels per
generated frame, before -> after): nine flat shapes at 3-9 px per frame
60.4 -> 47.8; six flat shapes at 25-35 px per frame 451.4 -> 314.1. Other
scenes stay within their limits. The remaining error in the fast scene is
mostly a 1-3 px offset of whole shape edges, not tearing: sub-pixel vectors in
textureless interiors come only from propagation.

## Frame rate collapse with frame generation (display hint feedback)

Symptom: a game running at about 25-30 fps fell to 10-15 fps with x2 on, and
kept falling over a minute (session log: sourceFPS 21 -> 16 -> 10 while the
game's own frame time stayed roughly constant). Most of each frame was spent
inside the present calls.

Cause: when no game FPS cap was configured, `applyFrameRate` hinted the
window with `measured source fps x multiplier`. The compositor honours that
rate and consumes buffers at it, and every real frame is followed by
`multiplier - 1` generated presents, so the game could not exceed
`hint / multiplier` = the rate it had just measured. Any dip, even a startup
hitch, became a fixed point: measured 10 fps -> hint 20 Hz -> 10 fps again.

The hint is now derived only from a configured cap. Without a cap, an active
generator requests the display ceiling, so the compositor never throttles the
layer below what generation needs. With a cap, the hint is cap x multiplier
as before. The same function serves the GLES and Vulkan paths.

Related changes in the same pass:
* The GLES in-game path no longer sleeps on the game thread between generated
  presents. It tags each present with `eglPresentationTimeANDROID` and
  continues the previous batch's timeline; without vsync bypass and where the
  extension exists. The sleep added about half a source period to every frame.
* The resolve evaluates trajectories lazily: a pixel with one motion layer
  whose first projected trajectory verifies is finished after that single
  test, and the stationary-shortcut field lookups run only for stationary
  pixels. Quality-test results are unchanged.
* The coarse search lattice is 4 half-pixels rather than 2.

