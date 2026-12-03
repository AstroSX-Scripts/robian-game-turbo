# Motion-compensated frame generation

Virtual mode now defaults to motion interpolation for profiles that do not explicitly
set the blending option. Existing explicit preferences remain unchanged. Disable
Frame Blending for a previously saved profile to use the new path.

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

Validation checklist: compare x2 and x4 with blending off; pan a textured scene,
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

## Live algorithm comparison (Virtual Mode)

The floating settings panel writes VIRTUAL_FRAMEGEN_ALGORITHM: 0 Blending,
1 Balanced, 2 Ultra Dense, 3 Midpoint, 4 Temporal, 5 Predictive.
Explicit algorithm overrides legacy VIRTUAL_FRAMEGEN_BLEND. Choices are live.
Dense modes use an 8-output-pixel flow grid and extra patch hypotheses.
Midpoint uses symmetric block matching; Temporal uses the previous pair's
flow field as a seed (three real frames indirectly, not a neural model).
Predictive extrapolates after a real endpoint in compatible Vulkan and direct
GLES; GLES in-game fallback and Vulkan app-specific present extensions use
Temporal instead. Vulkan still submits one synchronous batch, so prediction
is not proof of lower input latency. Occluded content is not reconstructed
by a trained model. No DLSS/RIFE model or full image pyramid is included.

## Camera / UI / Layer-aware / Hybrid / Debug

Live modes 6–10 add a global translation consensus pass, local affine
motion approximation, contrast-based fade matching and a per-pixel
choice between camera and local hypotheses. They operate only on final
composited images: no true UI alpha, depth, camera matrices or separate
engine layers are available. Debug colors generated frames green for
accepted motion, blue for fade fallback and red for endpoint fallback;
a yellow corner marker identifies synthetic frames even if motion fails.
Native endpoints are not tinted. Record the display with a high-speed
external camera to distinguish actual presentation from submission counts.
The GLES in-game fallback now spaces swaps using absolute monotonic
deadlines; this is host submission pacing, not proof of display cadence,
and can reduce the source rate when the render thread is blocked.
Neural FG is explicitly unavailable until a model and runtime are integrated.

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
increase memory use and input latency. Predictive mode retains its own timing.

Direct GLES now counts unique kernel present-fence signal timestamps instead
of transaction completion callbacks. Devices without usable sync-file timestamps
report missing/untimestamped feedback rather than claiming exact displayed FPS.
VirtualFrameGenCadence logs native/synthetic presentation rates, interval min,
mean, max and deadline lateness; gpuLate and expired are cumulative counts.
VirtualFrameGenMotion samples 576 pixels asynchronously every two seconds in
non-Debug modes, comparing the candidate to both source endpoints. This is a
novelty proxy, not proof of correct motion (blending can score well too).
Vulkan and in-game GLES presentation mechanisms are unchanged by this revision.

## Low-source-rate cadence and weak motion

Vulkan uses the full source period for output spacing instead of capping it at
50 ms. At 15 FPS and x8 on a 120 Hz display, the target is one output per
8.33 ms. Timestamped batches have additional scheduling lead. The direct GLES
ring contains 12 slots, allowing eight outputs plus outstanding release fences;
this increases GPU memory usage and does not guarantee that every slot is free.

GLES and Vulkan probe nearby forward and backward vectors when the basic
interpolation match is weak. Uncertain pixels in the basic and midpoint modes
cross-fade rather than switch abruptly between the real endpoints. This reduces
hard jumps but may introduce ghosting and is not true motion reconstruction.
The implementation still uses two real endpoints, not recursive interpolation.
Vulkan still uses the game's presentation queue. Check actual displayed timing
and motion on hardware before claiming 120 FPS output.

## Sharp interpolation and isolated translation

The standard and midpoint modes no longer cross-fade unwarped endpoints or
mix a warped result with an unwarped silhouette. Low-confidence regions keep a
real endpoint. A new conservative rigid-translation hypothesis is computed once
per real pair: detect a stable flat background, refine the isolated foreground's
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
The coarse pass also evaluates distant hypotheses independently of its greedy
refinement, so an abrupt jump can cross a high-error interval. Compact flat
regions are checked against their visible bounds before zero flow is accepted;
small apparent displacements are left to the ordinary matcher because their
boundary measurements are too ambiguous. Cells matching all four image
corners skip that boundary search to avoid scanning a uniform background.
The resolve selects initial flow cells using endpoint color and proximity at
object edges. The isolated rigid-translation detector rejects sampled rows or
columns containing separate foreground runs. GLES and Vulkan use matching
flow estimation and edge selection logic. Detailed motion diagnostics can now
sample modes 6 through 9 without selecting the tinted Debug mode.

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
