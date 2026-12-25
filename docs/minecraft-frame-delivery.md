# Minecraft frame delivery investigation and changes

## Inputs and findings

Reviewed commits `5f75505` (motion recovery) and `e1daffe` (bounded diagnostic text
rendering). The latter changes UI rendering; its fix remains intact. `5f75505`
fixed the square's screen-contact rejection, but also added synchronous GLES
motion readbacks and enabled per-pair/per-phase diagnostics unconditionally.
Those readbacks could drain all previous GPU work on each frame pair.

Inspected `/storage/emulated/0/virtual-session.log` (SHA-256
`caa598114f1d0c61ad1a858c61024dd9103846a5a2f2d7c7e17287bf8f486296`)
and the 69.44-second recording
`Record_2026-12-02-14-30-54_52a49569c5ab99d18beced37e3a40c4c.mp4`
(SHA-256 `296a4c27fb99db796280c59c48b89a7533b77a8c961c36f9afb77d85f280ba3c`).
The video shows Minecraft's RenderDragon OpenGL ES renderer, camera movement,
terrain and foliage, and a submitted/displayed FPS discrepancy (for example
46 submitted / 42 displayed at recording second 16). It is a compressed screen
recording, not an independent high-speed measurement of panel scanout.

The log establishes actual scheduling losses separately from missing feedback:

- At 14:30:36.647, x2 records 28.6 captured FPS and 28.6 generated GPU submissions,
  but zero generated presentation submissions. The capture queue is full (3).
- At 14:31:43.158, x4 records about 43 generated GPU submissions, zero generated
  presentation submissions, and only about 22 native layer submissions.
- At 14:32:00.481, x8 records 29.9 source swaps, 14.9 captures, 61.7 generated GPU
  submissions, zero generated presentation submissions, and a full capture queue.
  The following cadence record's growing GPU-late/expired counters distinguish
  this from a missing presentation-fence record alone.

The old presenter rejected synthetic output that missed its precomputed deadline.
The worker computed that deadline before expensive motion estimation, synchronous
readback, and CPU waits for capture/history-copy fences. Hence GPU command counts
could increase while the presenter discarded those same images. The visible
child layer could then cover newer native frames with an old buffer. A 12-buffer
ring and three captures provided little slack, and rounding each output step to
an integer number of assumed maximum-refresh periods could permanently slow
playback (60 requested outputs become 45 on a 90 Hz panel).

Some all-zero DIRECT_PREPARING records come from another pipeline/thread while
an active pipeline is delivering frames. They must not be read as that active
pipeline dropping to zero. Missing transaction/present timestamps also remain
unknown coverage, rather than proof of dropped frames.

## Changes

- Detailed diagnostics are **off by default** for both GLES and Vulkan. Enable
  explicitly before launching a game with:
  `adb shell setprop debug.robian.fg.diagnostics 1`; disable with value `0`.
  Property changes are sampled once per second. GLES metadata/content readback
  uses a three-slot PBO ring and zero-timeout GL fence polling. Only signaled
  slots are mapped. Saturation skips diagnostics; failed slots are quarantined.
  Diagnostic errors are isolated from actual renderer errors. No CPU-destination
  `glReadPixels`, `glFinish`, or positive-timeout diagnostic fence wait is used.
  Metadata probes run at most once per second. The older content probe is also
  opt-in; enabling it at pipeline creation allocates its optional resources.
  Vulkan's existing coherent readback remains behind its completed slot fence
  and is also opt-in. The light cadence counters remain enabled.
- Capture capacity is eight shared textures; output capacity is 24 AHardwareBuffers.
  A capture remains owned until the worker's GPU history-copy fence signals.
  The producer polls that fence without waiting before reuse. The worker polls
  producer fences rather than blocking for capture/copy completion. Output
  buffers remain owned until the compositor release fence or an abandoned job's
  GPU acquire fence signals. Poll errors do not make a buffer reusable. One
  output slot is reserved for the native endpoint; the worker applies bounded
  backpressure before starting another complete batch. Stale captures retire
  behind their producer fence. Native AHardwareBuffer usage/extension fallbacks
  are preserved. Full-resolution buffers consume substantially more memory,
  especially at Minecraft's 2376x1080 surface size.
- The worker observes GPU completion age from the pair's GPU submission start,
  separately from capture queue age. Playback delay rises quickly under load
  and falls slowly, with a bounded GPU budget. Per-job expiry includes its planned
  playback delay, so intentional interpolation latency is not mistaken for lateness.
  Late ready frames are retimed monotonically to a real display slot. Old versions,
  stale jobs, and images older than the native rejoin point are retired safely.
- A dedicated Android looper receives preferred frame timelines on API 33+, with
  frame-callback and refresh-rate callback fallbacks. Period and phase come from
  actual display timing instead of repeatedly assuming the panel's maximum Hz.
  Optional newer symbols are resolved dynamically. Each deadline is quantized
  independently, permitting alternating slots on non-integral output rates.
  A missed capture keeps the full observed motion interval rather than compressing
  it into the smoothed source period. The configured multiplier and algorithm
  are not reduced under load; the existing physical-display output-count bound
  remains. Preparing and displaying are different counts.
- The presenter waits for **both native and generated** GPU fences without blocking
  its CPU thread. If output or compositor progress stalls, it temporarily uncovers
  the live game surface. Capture, estimation and synthesis continue. Rejoining
  occurs at a fresh native endpoint before generated frames resume. The playback
  schedule reanchors after a bypass without invalidating validated motion history,
  avoiding accumulating delay from already retired work, rather than
  displaying an older synthetic image over a newer native image. This is layer
  continuity protection, not disabling frame generation or changing its setting.
- Motion recovery and the pixel-center boundary fix remain. Reverse temporal
  history is now transported in the correct coordinate direction. Balanced gains
  the existing subpixel refinement; resolve checks symmetric photometric support
  and tighter bidirectional agreement, and tests a locally validated camera-consensus
  candidate. It never applies a global warp unconditionally. Rejected/occluded
  correspondence keeps the existing conservative endpoint behavior.

## Lightweight telemetry

`VirtualFrameGenDirect`, `VirtualFrameGenCadence`, and `VirtualFrameGenPipeline`
now identify the pipeline pointer (and surface dimensions in the Direct record).
The once-per-second Pipeline record includes capture/output/prepared high-water
marks, capture fence pending polls, capture age drops, capture wait maximum,
GPU completion maximum, playback delay, retimed deadlines, native-layer bypasses,
observed GPU/synthetic GPU completion totals, output backpressure polls,
  completion-callback age, playback reanchors, native
  swap period, actual refresh rate, and clock
source (`0` initial fallback, `1` vsync, `2` preferred frame timeline).
Drop/poll/bypass/completion totals are cumulative; high-water marks and time maxima reset
for each reporting interval. A pending-poll count is not a dropped-frame count.

Cadence continues to report exact fence-derived displayed intervals and separates
native/synthetic confirmations, missing fences, absent timestamps, and duplicate
fence times. Long observed gaps are retained instead of being silently excluded.
GPU completion time uses the sync-file signal timestamp when available, or
its polling upper bound otherwise. Completion-callback age is a CPU-side progress
signal, not a fabricated physical
presentation timestamp. Detailed motion/phase records require explicit opt-in.

## Validation and remaining uncertainty

- Debug build and Gradle unit tests pass for both Android ABIs; the pre-existing
  llvm-strip host-format warnings remain. Spotless is skipped to preserve the
  unrelated settings UI edit.
- Native scheduler/capacity/prediction tests pass. The new pipeline test checks
  8/24 capacities, 5 FPS x16 timing, 30-to-60 FPS output on 90 Hz, display-rate
  changes, adaptive delay, full motion duration across capture gaps, bounded
  retiming without chasing deadlines, pending native fences, version/staleness
  rejection, and native visibility/rejoin decisions.
- Mesa EGL executes the actual shaders: all fifteen square phases, screen
  contact/entry/exit, injected failures, history expiry, reversals/acceleration,
  scene cuts, unrelated motion, textured recovery, corrected reverse transport,
  and camera rotation with a static opaque occluder. All fifteen rotating-scene
  phases keep the occluder intact without duplicated or stretched blue pixels.
  Rotation uses analytical fields, so this is a resolve consistency test, not
  proof that image-only flow can recover all real-game 3D motion.
- On the connected PJD110 / Adreno 750, all five GLES programs link. The device
  test passes all boundary/recovery phases and the actual asynchronous PBO ring
  ownership/poll/map test. The native display clock reports preferred frame
  timelines (`source=2`) and a live 120 Hz period during this test.

A new Minecraft run is intentionally left to the next user test. No new visual
smoothness number or sustained displayed FPS is claimed from a build, a synthetic
GPU test, or submission counters. Arbitrary 3D depth/occlusion remains ambiguous
without engine motion/depth data, and extreme GPU overload can still exceed the
finite queues. The new telemetry separates those limits from diagnostic stalls
and stale-layer presentation.

An additional on-device Vulkan enable-after-swapchain regression was attempted,
but the prerequisite APK install stalled in the device package installer
(`installd` was in uninterruptible I/O state). The install client was interrupted;
the Vulkan instrumented test did not run. APK installation and new Vulkan runtime
behavior are therefore not claimed as verified. The built APK is available at
`app/build/outputs/apk/debug/app-debug.apk` for the next Minecraft session.
