# Virtual Apps frame generation

## Vulkan

NativeActivity games can use frame generation with motion blur disabled. On a compatible SDR swapchain, the first real frame seeds history. At x2, each subsequent pair produces one midpoint using the selected blending or motion interpolation mode. The midpoint and real frame go to the game's Vulkan presentation queue in that order. Generation can be toggled after swapchain creation.

The generator requests available drawables without waiting and limits the batch using the measured game cadence and display refresh. A 30 FPS source on a 120 Hz display targets 60 submissions per second at x2. The generated counter counts successful Vulkan presents. Physical display timing on the phone requires a separate measurement.

## OpenGL ES

Compatible window surfaces try the independent display worker immediately. It schedules candidates into display slots and drops stale or duplicate slots before rendering. GLES 3 can use in-game interpolation when the worker is unavailable. The FPS slider applies once per real frame.

## Previous GLES implementation and device measurements

The notes below describe the earlier adaptive trial and its device benchmarks.

### Adaptive GLES backend selection

- Removed the `Recovery` phase and the two-second disable/retry loop. The selector measures source cadence, tries in-game generation, then transitions to Direct Display after sustained source regression. The Direct state remains active for that EGL surface; it does not toggle generation off and on.
- Added a one-time two-second warm-up for each EGL surface before taking a source baseline. It filters startup bursts and surface creation from the mode decision; it is not a retry interval.
- If Direct Display setup fails for a genuine capability/resource error, the code logs that failure and latches that EGL surface to the in-game backend until generation is toggled or the surface is recreated. This avoids retry churn but means unsupported devices can still experience in-game source regression.
- In Direct mode, the hook captures source frames and calls the original game swap once. It no longer waits on the app FPS pacer, so the adaptive backend does not pace the game while it captures frames.

### Independent GLES output

- Added an EGL shared worker context and pbuffer with three source-capture textures and four bounded AHardwareBuffer output slots.
- The game thread copies the current GLES back buffer into an available shared texture, attaches an EGL fence, queues the capture, and returns after its original swap. It skips capture when no source slot is free.
- The worker waits on GPU fences, reuses the existing frame-blending / motion-estimation / interpolation shaders, computes the configured x2/x4/x8/x16 phases off the game thread, and writes candidates into AHardwareBuffer-backed EGLImages.
- An opaque `ASurfaceControl` child layer is created hidden under the game's window and shown with the first valid output. SurfaceControl transactions use acquire fences and buffer release/completion callbacks. The game surface remains active behind the child layer.
- Generation and physical presentation are separate: the worker computes every configured phase; the presentation scheduler uses the display period, skips stale candidates, and keeps the output ring bounded. An unavailable output slot drops that candidate without disabling the worker.
- Removed the repeated previous-endpoint submission that made x2 enqueue three output frames per source interval. The initial endpoint is sent once; each later interval queues its interpolation phases and new endpoint.
- Corrected the `AHardwareBuffer_isSupported` check: the NDK returns 1 when the allocation is supported. The old condition incorrectly rejected supported output buffers.
- Flipped the GLES blit only at the final AHardwareBuffer handoff. The in-game path and interpolation history stay in GLES coordinates. A screenshot from the current Direct GLES run is [rgt-direct-postfix.png](</data/data/com.termux/files/home/root-game-turbo/rgt-direct-postfix.png>); the game image is upright.

### Targets and measurements

- Generation phase count follows the selected multiplier and actual captured source cadence even when its output target exceeds display refresh. For example, x16 at about 60 source FPS computes about 900 synthetic frames/s plus the real source frames.
- Direct logs separate source and capture rate, actually computed synthetic frames, output submissions, SurfaceControl completion callbacks, physical refresh, and dropped capture/deadline/output-buffer counts. In-Game GLES now enables `EGL_ANDROID_get_frame_timestamps` when the surface supports `EGL_DISPLAY_PRESENT_TIME_ANDROID`, polls a bounded set of recent frame IDs without waiting, and counts only completed display-present timestamps. Duplicate timestamps across EGL surfaces are deduplicated.
- The overlay reports Direct SurfaceControl completion callbacks or In-Game GLES display-present timestamps as Displayed FPS. The latter is unavailable only when the EGL extension/present timestamp is unsupported or fails to enable. Neither metric measures input-to-photon latency; EGL timestamps indicate display-present events, while the Direct metric is the transaction-completion callback rate.

## Source references

- [VirtualScreen.cpp](/data/data/com.termux/files/home/root-game-turbo/third_party/blackbox/Bcore/src/main/cpp/Utils/VirtualScreen.cpp:141) — measuring/trial/active/direct selector; In-Game EGL timestamp setup, bounded timestamp polling, duplicate-event filtering, and Direct hook path.
- [Gles.cpp](/data/data/com.termux/files/home/root-game-turbo/third_party/blackbox/Bcore/src/main/cpp/MotionBlur/Gles.cpp:241) — runtime-loaded public SurfaceControl/AHardwareBuffer API, shared EGL worker, source/output rings, GPU fences, interpolation phases, final vertical flip, and per-second metrics.
- [VirtualOverlayService.kt](/data/data/com.termux/files/home/root-game-turbo/app/src/main/java/com/yassernull/rootgameturbo/service/VirtualOverlayService.kt:163) — reads per-process submitted/displayed metrics from Direct callbacks and In-Game GLES timestamps; shows unavailable when no valid presentation metric is active.
- [FrameGenerationShaders.h](/data/data/com.termux/files/home/root-game-turbo/third_party/blackbox/Bcore/src/main/cpp/MotionBlur/FrameGenerationShaders.h:1) — shared GLES blending and motion interpolation shader code.
- [MotionBlur.h](/data/data/com.termux/files/home/root-game-turbo/third_party/blackbox/Bcore/src/main/cpp/MotionBlur/MotionBlur.h:1) — native GLES/Direct pipeline interface.

## Limitations at the time of the GLES benchmark

- In-game GLES generation is still synchronous and can reduce source FPS. Adaptive selection moves to Direct after the measured trial; it does not remove that trial cost.
- The Direct worker implements the GLES path only. It has not been validated across API 29–35, different GPU vendors, protected content, multiple windows, or every resize/context-loss lifecycle. Surface dimension changes currently fail the Direct worker and require surface recreation.
- The current Direct generation phase count is based on actual source cadence times the selected multiplier. A game that produces fewer real frames than the configured source FPS target therefore produces fewer total frames than the slider target times multiplier; the logs expose actual rates, but this case still needs a product decision and implementation.
- x2 and x16 were exercised on the connected GLES device. x4/x8, controlled fixed-load workloads, Vulkan, GPU execution-time counters, input-to-photon latency, and long-run leak checks were not tested.
- Direct GLES contributes generated-submitted counts and SurfaceControl completion counts to the overlay; In-Game GLES uses the EGL display-present timestamp extension when provided by the driver. These measurements cover the GLES backends. The Direct metric is a transaction-completion callback rate; neither path measures input-to-photon latency.

## GLES worker flow

```mermaid
flowchart LR
  G[Game GLES render thread] --> C[Copy source to shared capture slot + EGL fence]
  C --> S[Original game eglSwapBuffers once]
  C --> Q[Bounded capture queue]
  Q --> W[Shared EGL worker: history + interpolation phases]
  W --> O[AHardwareBuffer output ring + acquire fence]
  O --> A[ASurfaceControl child transaction]
  A --> D[SurfaceFlinger: display-timed candidates]
  G -. remains active behind child layer .-> A
```

Vulkan uses the game's swapchain as described above.

## Vulkan hook executable-memory safety

The previous Bcore Dobby archive used `MAP_FIXED` when `OSMemory::Allocate` received a near-address hint. Its near trampoline allocator selects addresses from `/proc/self/maps`; a stale map snapshot or page-rounded reservation crossing a gap boundary could therefore replace an adjacent executable mapping. The checked-in arm64 archive disassembly confirmed that a non-null hint selected mmap flags `0x32` (`MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED`). The arm64 and armeabi-v7a Bcore archives are rebuilt from the patched Dobby source.

Near trampoline reservations use hint-only `mmap`, reject non-exact results, and validate that the rounded reservation stays wholly inside a free process-map gap. Executable patching snapshots touched pages, verifies the requested bytes, compares every byte outside the patch range, restores RX permissions, and logs page hashes plus `untouchedChangedBytes`. Patch failures propagate through hook installation; failed `DobbyDestroy` restoration retains the hook record. Hook logs include target, replacement, and trampoline addresses to correlate separately loaded components. No `MREMAP_FIXED` or `mremap` path was found in the audited native sources.

For the supplied crash address, the inspected Android 36 `libvulkan.so` has a valid `paciasp` at file offset `0x15848`; the branch at `0x1e268` targets it. The all-zero anonymous RX page therefore did not preserve the original ELF contents, consistent with fixed-address executable-page replacement. This evidence does not support attributing the SIGILL to BTI. No connected device was available for a post-fix reproduction, so ColorOS runtime behavior remains unverified.

### Short-branch initialization regression

The hardened ARM64 Dobby archive rejects patches larger than four bytes.
The virtual presentation installer previously enabled near branches only after
the native-window, EGL and GLES hooks had already been attempted. With the
four-byte policy those early hooks failed; Vulkan hooks installed after the
enable call could succeed. The guest's native initialization now enables
near branches exactly once before any presentation hooks, and graphics and
crash-capture entry points also initialize the same helper defensively.
The existing non-destructive allocator, four-byte guard and executable-page
verification remain unchanged. No static Dobby archive rebuild is needed
for this initialization-order correction. Validate on Android by checking
the initialization marker precedes successful eglSwapBuffers and
vkQueuePresentKHR hook installation and by measuring real frame generation.
