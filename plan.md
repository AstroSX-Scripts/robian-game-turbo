# Adaptive Frame Generation implementation plan

## Progress

| Stage | Status | Evidence / remaining work |
|---|---|---|
| 1. Instrument source, generation, and presentation | **Partial** | GLES logs count source captures, computed phases, submitted output buffers, display refresh, and drops. Displayed FPS uses SurfaceControl completion callbacks in Direct mode and EGL display-present timestamps in In-Game mode when the extension is supported. Vulkan metrics remain unavailable. |
| 2. Shared frame runtime model | **Partial** | GLES Direct path has bounded source and output rings and a worker, but it does not yet have reusable cross-API FrameSource/FrameHistory/FrameScheduler components. |
| 3. Independent SurfaceControl output | **Implemented for GLES; device exercised** | API 36 PJD110 run created an opaque child layer and presented buffers. API 29–35 and additional GPU vendors remain unverified. |
| 4. Asynchronous GLES generation | **Implemented for Direct mode; tested on one workload** | Game swap captures and calls the original swap once; worker performs interpolation. In-Game trial remains synchronous before mode selection. |
| 5. Vulkan Frame Generation in the virtual guest | **Not implemented** | Bcore has no actual Vulkan frame interpolation or independent Vulkan/SurfaceControl presentation. The separate root/Zygisk path is not a substitute. |
| 6. Independent generation/presentation scheduling and adaptive selection | **Partial** | Direct GLES computes x16 phases above refresh, bounds queues, skips stale candidates, and transitions after sustained source regression. Target semantics when configured source FPS exceeds actual source FPS need resolution. |
| 7. Lifecycle and FPS overlay | **Partial** | Surface creation gets a warm-up, Direct output is hidden until a valid frame, and failure states are logged. Generated-submitted, Direct completion, and supported In-Game GLES display-present rates reach the overlay. Full context-loss/resize recovery and Vulkan metrics remain. |
| 8. Build and benchmarks | **Partial** | Debug build succeeded. GLES Direct x2 and x16 runs were measured on PJD110 / Android 16 / 120 Hz; x2 verifies the overlay callback rate. No controlled harness or Vulkan benchmark exists. See `benchmark.md`. |

## Decisions implemented

- The 8% source regression test now selects Direct Display; it no longer suspends generation.
- The two-second Recovery retry loop is removed. Direct mode stays selected per EGL surface. A one-time two-second surface warm-up filters startup bursts; this is not a repeating retry.
- Direct mode does not call the FPS pacer before the game's original swap.
- Generation computes multiplier phases from captured source frames. Display refresh is only used to schedule which completed candidate is handed to SurfaceFlinger; it does not clamp the interpolation multiplier.
- Direct output memory and capture work are bounded. A capture/output slot miss drops that frame candidate without taking down the generator.
- `AHardwareBuffer_isSupported` is interpreted according to its NDK return contract (1 means supported). The independent output buffer is flipped vertically only at the GLES-to-Android-buffer handoff.

## Remaining implementation gates

1. **Vulkan source capture and generation:** instrument device/swapchain capabilities; implement safe swapchain image capture, GPU frame history and interpolation, synchronization, multiple frames in flight, swapchain recreation, and an independent output stream. Preserve the original game present and Vulkan motion-blur behavior. Validate with Vulkan validation layers before claiming support.
2. **Target semantics:** define whether an FPS slider above the game's actual real cadence should cause extra interpolation phases beyond the multiplier. Current Direct output computes `actual source FPS × multiplier`; this can be below `configured slider × multiplier` when a game has a lower internal cap.
3. **Direct output quality/performance:** optimize selection and the AHardwareBuffer ring. The current x16 device run generated about 904 frames/s but presented about 97/s on a 120 Hz display; bounded-ring/deadline drops show the path did not fill the panel's 120 Hz capacity in that run.
4. **In-Game trial and adaptive selector:** reduce trial cost and distinguish GPU saturation from present backpressure. Current selector uses source cadence only and can temporarily lower source FPS during its trial.
5. **Lifecycle:** handle EGL context loss, activity pause/resume, orientation/resolution updates, Direct layer restoration, GPU errors, and session IDs. Validate API 29–35 and protected/unsupported surfaces.
6. **Metrics/overlay:** expose requested target, real FPS, generated GPU work, total produced, submitted, Direct GLES presented callbacks, In-Game GLES EGL timestamps when available, display refresh, drop counts, backend/API, GPU time, and latency in the overlay. Vulkan metrics and input-to-photon latency remain unavailable.
7. **Validation:** add a controlled GLES and Vulkan workload and repeat x2/x4/x8/x16 at 60 and 120 source FPS. Current evidence is one real GLES game at x16 only.

## Current implementation flow

```mermaid
flowchart TD
  M[Per-surface warm-up and source baseline] --> T[In-Game trial]
  T -->|source regression| D[Direct GLES worker and child layer]
  T -->|no sustained regression| I[In-Game GLES]
  D --> C[Capture source frame + fence]
  C --> R[Original game swap once]
  C --> W[Worker computes interpolation phases]
  W --> P[SurfaceControl candidate scheduling]
  P --> S[SurfaceFlinger]
  V[Vulkan guest present path] -. no frame generation .-> I
```

The implementation remains incomplete until Vulkan is implemented and both APIs, target semantics, and lifecycle behavior pass controlled device validation.
