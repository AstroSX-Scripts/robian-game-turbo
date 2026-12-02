# Temporal motion recovery investigation

## Evidence and attribution

Inputs inspected on 2026-12-02:

- `/storage/emulated/0/virtual-session.log`, SHA-256 `cfcf0f71f4e5a926607a87b438d67170cc55243398c22a302aceb843d1840aef`.
- `/storage/emulated/0/Pictures/Screenshots/Record_2026-12-02-13-45-50_52a49569c5ab99d18beced37e3a40c4c.mp4`, SHA-256 `feae1e0bf760064f11d292f99671a46d3a6340f6d26e5eecd74a3d93850c50a8`.

The video is 480x1056. Decoding its native timestamps and tracking the turquoise foreground along row 540 shows repeated content holds followed by endpoint jumps. At 2.919 seconds, x=384..479 remains stationary for 100 ms, then switches to x=336..431. At 8.115 seconds the same positions repeat with a 100 ms hold. At 4.321 seconds x=48..143 holds for 99 ms before switching to x=0..95. Coordinates here are recording pixels, not native surface pixels. The recording also contains longer intervals with the object entirely off screen; these are not evidence of presentation stalls.

The log confirms Vulkan Balanced, x16, 5 native FPS, about 75 generated submissions per second, and 15/15 extra acquisitions. At 13:46:01.212 it reports maxActualGapMs=99.44, timedGeneratedFPS=53.3 and timingUnreported=22. Presentation timing coverage is incomplete: a gap between returned timing records does **not** establish a gap between physical refreshes.

| Candidate | Finding |
| --- | --- |
| Rejected motion / invalid isolated metadata | Controlled replay confirms valid translations rejected at exact screen contact. Before the fix a 256x128 image sweep rejected x=0 and x=168 for a +48 pixel translation of a 40 pixel square. Both fail the last photometric check (reason 11). Adjacent positions succeed. |
| Repeated endpoints | The resolver explicitly returns the previous endpoint below phase 0.5 and the current endpoint above it when correspondence is weak. This explains the observed half-interval hold and jump. |
| Incorrect phases | The cache keys include acquisition count and ordinal. A complete 15-image batch uses 1/16 through 15/16. No phase-cache defect was found. Tests compare all fifteen actual synthesized images. |
| History invalidation | 200 ms source intervals are within the 500 ms history limit. Balanced previously did not consult prior local-flow candidates. There is no evidence of periodic history invalidation at these screen positions. |
| Scheduling | Existing bounded FIFO scheduling remains. Record gaps alone cannot establish dropped frames. Scheduling can still contribute residual cadence variation; this change does not claim to eliminate that possibility. |

The old image comparison sampled normalized coordinates 0 and 1. Those are outside the domain of pixel centers; edge clamping can return a full foreground color in one endpoint and a filtered boundary color in the aligned endpoint. Thirteen samples on one edge can exceed the eight-mismatch limit. Sampling within the common pixel-center domain fixes this rejection without relaxing the matching thresholds.

The old log has no motion-decision readback. Attribution of each individual recorded hold to that GPU branch is therefore an inference supported by matching video behavior and deterministic shader reproduction, rather than a directly logged per-frame fact.

## Implementation

Both APIs use the same isolated measurement and recovery logic. Fresh accepted estimates win. On failure, recovery rechecks historical displacement against the current endpoint images in both directions. It requires foreground evidence and rejects any sampled unexplained foreground mismatch. It retains the flat-background gate, excludes unobserved coordinates, and refuses indefinite reuse: at most two consecutive recovered source intervals may use the prior. Existing entry/exit reconstruction consumes that same budget. Failed validation clears the candidate rather than carrying stale metadata indefinitely.

Balanced and other optical-flow modes now consider confident historical local vectors, including transported candidates, before the ordinary search. These are candidates scored against the current patch, not unconditional warps. Fresh motion can replace them on acceleration or reversal. The isolated whole-frame fast path stays restricted to its existing modes and flat-background criteria; complex textured scenes continue through local flow.

The Adreno 750 driver silently refused to link a shader containing both the measurement scan and recovery scan, despite successful compilation. Measurement and recovery therefore compile as separate optional programs/pipelines. GLES uses a separate metadata target followed by a copy, avoiding framebuffer feedback. Vulkan orders the metadata image writes and reads with barriers. Mandatory local flow and compatibility resolves remain available when optional programs fail.

## Diagnostics

`VirtualFrameGenRecovery` reports each read-back pair's isolated acceptance, rejection reason, confidence, previous/current displacement in half-resolution pixels, recovery activation and age. Reason 1 is unstable background; 2 is insufficient bounds/prior; 3 is no shared edge; 4 is inconsistent edge displacement; 5..8 are clipping inconsistencies; 9 is displacement range; 10 is empty overlap; 11 is photometric/evidence failure. A rejected estimate may be recovered, so inspect acceptance and recovery together with the reason.

The same record includes actual resolver decisions sampled at phase 0.5 on a 32x18 grid: endpoint fallback count and mean flow quality. This is a spatial sample, not an exhaustive pixel count or a presented-frame drop counter. These metrics apply to Balanced, Quality and Temporal modes; unsupported probes report a zero denominator. Isolated confidence is binary for freshly validated measurements; recovered confidence is the ratio of matching sampled evidence. Neither is a calibrated probability. Vulkan reads coherent host buffers after the owning slot fence signals; GLES performs synchronous readback. The latter can add latency.

`VirtualFrameGenPhase` logs the actual submitted interpolation phases; Vulkan also logs pair timestamp, ordinal, acquisition count and presentation deadline. `VirtualFrameGenHistory` logs Vulkan cadence/algorithm invalidation. Existing actual presentation gaps and late presentation metrics remain, with their timing-coverage limitations.

## Validation

- `./gradlew assembleDebug test -x spotlessApply` succeeds, including both Android ABIs and the new Vulkan SPIR-V variants. Spotless is skipped to preserve the pre-existing settings UI edit. The local packaging tool emits existing llvm-strip host-format warnings; the APK still builds.
- The Mesa EGL Python regression executes production shaders: all fifteen phases at exact boundaries, entry/exit and clipping, injected detector failures, bounded recovery age, abrupt reversal, acceleration, scene cuts, unrelated foreground changes, textured local-flow recovery, and Vulkan/GLES recovery-body parity.
- Standalone native EGL test runs on connected PJD110 / Adreno 750, OpenGL ES 3.2 V@0762.41. Separate measurement/recovery, mandatory flow, full resolve and compatibility programs link. Five boundary positions times fifteen phases match reference pixels with maximum error <=2/255. A forced rejected-metadata pair recovers and all fifteen images also match.
- Existing display scheduler, swapchain capacity and prediction timing native tests pass.

The device test is `third_party/blackbox/Bcore/src/test/cpp/framegen_device_test.cpp`; compile with NDK clang++, C++17, `-static-libstdc++ -lEGL -lGLESv3 -landroid -ldl`, push to `/data/local/tmp`, and run through adb shell. The Mesa suite is `framegen_isolated_translation_test.py` and requires NumPy, EGL and GLES libraries.

These are shader-content and build results. A fresh Vulkan 5 FPS x16 recording, Vulkan validation-layer run, and extended Minecraft/racing-game sessions have not been performed. No new physical 80 FPS cadence or artifact-free complex-game claim is made. Very narrow features missed by the recovery grid, wholly unobserved motion, and ambiguous changes can still fall back; recovery deliberately requires evidence rather than inventing geometry.
