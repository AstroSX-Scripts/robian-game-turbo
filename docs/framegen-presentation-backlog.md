# Frame generation presentation backlog

Reviewed the latest `/storage/emulated/0/virtual-session.log` (SHA-256 `75f7880fc0e1b0eb98f27eb39305d224d5eb36f4bc2f5baef8744b7554ec1918`) and 20.99-second recording `Record_2026-12-02-15-49-39_52a49569c5ab99d18beced37e3a40c4c.mp4` (SHA-256 `cd49d64d512734b3692edeeab492f42978c724195eb664f2e48381bc67c672e7`). The old `FrameGenerationTiming` set playback to source period + measured GPU queue age + refresh slack. Queue residence and stalls therefore increased playback indefinitely. Presenter inspected only the FIFO head; an unsignaled fence blocked later ready images. Expiring or reanchoring output then hid the generated layer and reset its timeline, causing repeated native/generated changes. High GPU submission counts reflected work queued, not frames actually displayed.

The GLES pipeline now uses a source-cadence-selected bounded delay (160–320 ms), recalibrated only after three consistent source cadence samples. Capture history and native-copy admission queues coalesce to two queued captures. In-flight capture textures remain owned until producer and both reader fences signal. A dedicated shared GLES context copies native endpoints independently of motion work, reserving output-ring headroom. The motion worker polls its batch fence without waiting, estimates only near the fixed presentation horizon, and skips obsolete work before GPU submission. Presenter scans all ready outputs, bypasses pending older GPU fences, selects newest eligible media timestamp, and advances one monotonic media cursor on actual publication. It follows preferred display timelines and skips physical slots without retiming the source clock. The generated layer remains visible through ordinary estimator/GPU delays; inactivity and teardown still reveal the game. Vulkan source and compatibility paths are preserved. Buffer capacities remain 8 captures and 24 outputs; requested multiplier and image algorithms are retained.

Light diagnostics remain enabled for queue/fence/presentation counters; detailed motion diagnostics are off by default and use asynchronous PBO/fence readback. Pipeline telemetry distinguishes capture age/drop, output admission pressure, superseded frames, GPU completion age, playback delay, native copy completion, layer bypass, timeline reset, and exact presentation-fence intervals when available. Missing physical presentation timestamps remain unknown coverage.

Validation: `./gradlew assembleDebug test assembleDebugAndroidTest -x spotlessApply` passed. The on-device PJD110/Adreno 750 GLES playback test passed at 30 FPS x2 (~59 displayed), 30 FPS x4 (~116–120 displayed), and 5 FPS x16 (~80 displayed) on a 120 Hz display. Delay held near 160 ms at 30 FPS and 281 ms at 5 FPS; no bypasses or reanchors occurred. Test surface is 288x288, so this does not establish full-resolution Minecraft performance. Mesa shader regression tests passed, including boundary recovery, intermittent failure, reversal, unrelated movement, and rotation/occlusion. Native scheduler tests passed.

The existing Vulkan instrumented test was run but failed its checkerboard interpolation assertion; therefore Vulkan runtime behavior is not verified by this change. The Vulkan implementation itself was untouched. Full Minecraft visual smoothness and panel scanout on the game surface remain to be confirmed in the next user session. The built debug APK is `app/build/outputs/apk/debug/app-debug.apk`.

## Follow-up: zero generated submissions on 2 December

The 18:04 session log (SHA-256 `53eee0ac61e9c0d0ef53d90798c6e9920361dec04b5c089d5f7a6d13dd82e1a3`) showed the active x4 pipeline at 29.9–30.2 source FPS but zero generated submissions, while `droppedDeadline` and `admissionSkipped` climbed into the thousands. The 9.24-second recording `VID_20261202_174306.mp4` (SHA-256 `f0f3c3d929c1ddcf033106eb485b29adbe8841d9308dafa3de238c7cf9780bb9`) shows the settings panel over Minecraft; its sampled frame has frame generation toggled off, so it does not establish the visual behavior during the active log intervals.

The immediate code regression was the zero render lead: candidate admission ran only when `deadline <= now`, then rejected the same candidate as expired. Restoring early, nonblocking admission fixes that contradiction. Separately, output reservation used a rapidly varying swap interval; a short observed interval could reserve 22/24 buffers. Reservation now follows the cadence of captured source pairs. A focused predicate regression test covers future deadlines, expired deadlines and already displayed content. The 30→60/120 and 5→80 FPS device playback test passes with the rebuilt version. The supplied Minecraft session predates this correction, so gameplay confirmation remains pending.

## Follow-up: presentation lag in the 18:18 session

The newest `/storage/emulated/0/virtual-session.log` has SHA-256 `705f386c1a64b535d5968f42176048b419ca9f202c3ce45ba85fe2cee88a2189`. In the active 2376x1080 x4 pipeline, source swaps were near 30 FPS while captured FPS fell to 9–17 and displayed FPS to 9–23. GPU completion age peaked between 0.5 and 1.0 seconds; output ownership reached 20–22/24 buffers, with over 115,000 output backpressure polls. The capture hook also dropped hundreds of captures. This is real queue/GPU overload, distinct from missing presentation timestamps.

The candidate path previously polled output availability in 500 microsecond sleeps until its display deadline. That serialized the single history/estimation worker behind compositor buffer ownership, delaying later captures. It now attempts output admission once and skips that phase before GPU submission when the ring is saturated, allowing capture history and later pairs to progress. The fixed playback timeline and native endpoint path remain intact. Validation for this follow-up is a build and deterministic admission test; full-resolution Minecraft performance needs a fresh device session.

## Full-resolution camera movement: direct resolve and bounded GPU flight

The subsequent 18:26 Minecraft log shows zero confirmed synthetic frames during
continuous motion, with 1,738 output backpressure events and 1,752 admission
skips by 18:26:28. The maximum recorded completion age was 899.60 ms, not a
direct shader execution measurement.

The GLES direct presenter now resolves generated images into imported
AHardwareBuffer textures, flipping UVs in the final resolve only. This removes
one full-resolution intermediate-to-output blit per synthetic image. All
imported targets are checked for framebuffer completeness; the staged path
remains available for compatibility and detailed unflipped content diagnostics.
Native copies are unchanged. Generation uses normal EGL and CPU scheduling
priority; the native worker/presenter retain their optional higher priority.

GPU admission is limited separately from output ownership. At x4, up to six
unfinished synthetic commands may be in flight; x16 permits fifteen. Completed
images awaiting compositor release do not consume this budget. This safety
limit avoids arbitrarily deep obsolete GPU queues; it may discard phases under
contention and is not a guarantee of the requested display rate. The multiplier,
image resolution, shader algorithms, and playback delay are unchanged.

Completion age is measured from each output submission, not the beginning of
its source pair. Compositor release fences are no longer treated as GPU
completion; abandoned images retain their actual acquire fence. Added
gpuAdmissionLimited, syntheticFlightHigh, directAhbFrames and stagedAhbFrames
counters to distinguish the new path and GPU admission from output pressure.

Full-resolution device validation, per-stage GPU timer queries and inactive
surface lifecycle investigation remain outstanding.

## Correct native output reservation

The 20:57–20:58 Minecraft session confirms direct AHB rendering is enabled.
The final active pipeline reports 5,447 direct frames, no capture-hook drops,
1,233 output-buffer rejections, and just 11 synthetic-flight admission
rejections. During steady 30 FPS source playback, output occupancy is typically
18–19/24 and the synthetic rate is about 70 rather than 90. The previous reserve
required six empty slots even when the native frames that reservation was
intended to protect were already occupying five or six slots.

Count outstanding native ownership toward the total reservation, retain two
free slots for future native work/release slack, and allow native endpoints to
consume reserved slots. No ring enlargement, delay change or quality reduction.
Distinguish nativeReserveBlocked from outputRingFull and report nativeBusyHigh.

This corrects a demonstrated admission-policy defect; motion-heavy intervals
also show source cadence degradation and late GPU completions. The reservation
fix alone is not evidence that full-resolution 120 FPS playback is solved.
