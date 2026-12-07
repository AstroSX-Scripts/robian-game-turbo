# Adaptive Frame Generation: Architecture Investigation

**Scope:** Source and `log.txt` investigation only. No source files were changed and no game was launched for this report.

## Executive findings

1. The current displayed Frame Generation implementation is an **OpenGL ES 3 hook on the guest game's rendering thread**. It captures the just-rendered back buffer into private GL textures, draws one or more interpolated images into the default framebuffer, then calls the game's original `eglSwapBuffers` again for each extra image. The game's native and synthetic buffers therefore share its EGL surface, `ANativeWindow`, BufferQueue, and SurfaceFlinger layer.
2. The synchronous path can lower the game's source rate: the frame interpolation draw and the extra swaps execute inline before the hook returns to the game. The logs show added hook work and the guard's source-rate drop, but do **not** identify the exact share of CPU, GPU, BufferQueue backpressure, or display scheduling. There are no GPU timestamps or SurfaceFlinger presentation/latch measurements in this implementation.
3. The log confirms that the current 8% guard is why generation turns off. At x2 it records source cadence falling from 60.8 to 51.3 FPS; at x4 from 60.6 to 54.8; x8 from 60.8 to 50.4; and x16 from 60.2 to 55.1. These are hook-entry/source submission estimates, not independent displayed-FPS measurements. See [`log.txt`](log.txt#L294) and the guard in `Pacer::decideGeneration` below.
4. A 60 FPS game cap is **not, by itself, a reason x2 cannot add a frame**. At 60 source frames/s, x2 can compute at most 60 midpoints/s. The current code requests swap interval 0 while Frame Generation is enabled and sends an extra swap. Its present weakness is that capture, interpolation, and presentation are coupled to the source thread and same queue; it cannot preserve source cadence when that inline work or its queueing blocks.
5. A rootless, independent output layer is technically plausible on Android 10+ using the public NDK `ASurfaceControl` child-of-window APIs and `AHardwareBuffer`, but it is **not a drop-in fix**. The current source does not use either API for Frame Generation; it does not expose the game's EGL/Vulkan swapchain buffers as shareable AHardwareBuffers. A capture handoff, independent scheduler/output ring, fences, lifecycle handling, and a Vulkan path would need design and validation.
6. Recommended direction: keep a common interpolation core and introduce presentation backends: current in-game submission as a low-overhead fast path, and an independent child-surface path where it is supported and measurements show same-queue contention. Use independent mode only when it actually preserves source cadence; it still competes for the same GPU and cannot promise a performance win when the source is GPU-bound. Keep a no-generation fallback.

## Current architecture

The virtual guest is hosted inside Root Game Turbo's BlackBox process model. The host configures the guest's live screen properties and native renderer before the guest application is created; its EGL/Vulkan hooks are installed in the guest process. The app requests the maximum physical refresh rate and the log shows a 120 Hz frame-rate **hint**, not proof that the display latched 120 unique buffers (`RootGameTurboApplication.kt:44-61`; `VirtualScreen.cpp:284-303`; [`log.txt`](log.txt#L50)).

For a supported GLES 3 context, `prepareFrameGenGles()` reads `GL_BACK` from framebuffer 0 and blits it to one of two private `GL_RGBA8` history textures. Once it has a prior frame, it draws the interpolation result back to framebuffer 0. In frame-blending mode the shader linearly mixes the two images; in motion-interpolation mode the code estimates flow and resolves an interpolated image (`Gles.cpp:171-225,236-269`). It does not read pixels back to the CPU.

The `swapped()` hook runs immediately before the original `eglSwapBuffers` / swap-with-damage call. If the frame is ready, the first original swap posts the generated image. It then draws the remaining phases and calls the same original swap again for each phase; the final phase is the current real frame (`VirtualScreen.cpp:437-512`). For x2, the output order is midpoint then real endpoint. For x4, it is three generated phases then the real endpoint. The `Window` remains the app's original `ANativeWindow`, and the EGL surface key is the same for each swap.

```mermaid
sequenceDiagram
    participant Game as Game render thread / GLES context
    participant Hook as Root Game Turbo EGL hook
    participant Q as Game EGLSurface BufferQueue
    participant SF as SurfaceFlinger / display
    Game->>Hook: render real frame B into default back buffer
    Hook->>Hook: blit B into private GL history texture
    Hook->>Hook: interpolate previous A and B into default framebuffer
    Hook->>Q: original eglSwapBuffers (generated midpoint)
    Hook->>Hook: draw final phase B into default framebuffer
    Hook->>Q: extra original eglSwapBuffers (real endpoint)
    Q->>SF: buffers on the same layer / queue
    SF->>SF: latch and present according to display scheduling
```

The native Vulkan present hook calls `virtual_blur::present()` and counts successful native presents, but there is no Vulkan Frame Generation path in this module. `MotionBlur/Vulkan.cpp` optionally records/blurs a swapchain image before the original `vkQueuePresentKHR`; `VirtualScreen.cpp:555-574` does not synthesize extra Vulkan presents. Thus current **Frame Generation is GLES-only**, even though general virtual rendering hooks also observe Vulkan.

## Findings by investigation question

### Current implementation

#### 1. How does the current Frame Generation pipeline work, from capturing a real frame to presenting a generated frame?

On each intercepted GLES swap, the hook first refreshes config and chooses a generation decision. `prepareFrameGenGles()` verifies a current GLES 3 context, valid surface dimensions, the per-frame pixel budget, and that no incompatible occlusion query or transform feedback is active. It blits the current default back buffer into ping-pong `GL_RGBA8` textures. After history has been seeded, it runs either frame blending or the flow/resolve shaders and writes the generated phase to framebuffer 0. The hook passes that buffer through the original swap function. It then draws any remaining phases and swaps each one, ending with the real current frame (`VirtualScreen.cpp:464-509`; `Gles.cpp:187-225,236-269`).

#### 2. Where exactly are generated frames inserted into the presentation pipeline?

Inside `swapped()` between the game rendering into its default framebuffer and return from the intercepted `eglSwapBuffers` call. The generated phase is drawn before the first original swap; more phases are drawn between further original swaps. No SurfaceFlinger-level post-composition insertion exists (`VirtualScreen.cpp:437-512`).

#### 3. Do real and generated frames share the same EGLSurface, ANativeWindow, BufferQueue, or Vulkan swapchain?

**GLES: yes.** They use the same `EGLDisplay`/`EGLSurface` key, default framebuffer, `ANativeWindow`, and underlying app window/BufferQueue; the code calls the same saved original swap function for real and generated images. They also share the same EGL context and render thread. **Vulkan: not applicable to current Frame Generation**; the Vulkan hook has no generated-frame submit path. The app's Vulkan motion blur uses its existing swapchain and presents through `virtual_blur::present()` (`VirtualScreen.cpp:437-515,529-574`).

#### 4. Does Frame Generation execute synchronously on the game's rendering thread?

**Yes.** `prepareFrameGenGles()`, `drawFrameGenGles()` / `finishFrameGenGles()`, and every extra original swap are called inline from the game's intercepted swap call. There is no Frame Generation worker thread, second EGL context, or independent output producer in this path (`VirtualScreen.cpp:469-500`).

#### 5. Does generating or presenting synthetic frames block the game's rendering thread?

**Yes, the CPU work is inline, and the swap calls are synchronous API calls on that same thread.** GL commands may execute asynchronously on the GPU, but the hook queues them before returning; each `eglSwapBuffers` may wait on driver/BufferQueue availability or other implementation constraints. The code has a `Pacer::wait()` before the primary source swap, but no independent generated-frame worker or generated-output queue. With Frame Generation enabled it asks EGL for swap interval 0; that is a request, not proof that all platform/driver pacing and backpressure disappear (`VirtualScreen.cpp:319-365,478-500`).

#### 6. What causes the real FPS reduction? Investigate VSync, BufferQueue backpressure, GPU workload, synchronization, swap intervals, and presentation timing.

**Confirmed mechanism:** per-source-frame interpolation work and one or more additional swaps are executed on the source render thread. The logs show average `hook` time growing with multiplier and nonzero `drawExtra` / `swapsExtra`: examples include x2 around 6-10 ms hook time, x4 around 8-12 ms, x8 around 10-12 ms, and x16 around 13 ms. The guard then measures lower source hook-entry rates and stops generation. This is enough to establish a real coupling and plausible frame-budget pressure.

**Not isolated by available evidence:** whether a particular slowdown is predominantly GPU execution, CPU/render-thread work, EGL/BufferQueue backpressure, SurfaceFlinger latch scheduling, thermal/load changes, or a combination. `FrameGenTiming` records hook wall time and swap-call time, not GPU timestamps, BufferQueue dequeue waits, acquire/release fences, or actual present times (`VirtualScreen.cpp:240-266`). `eglSwapInterval(0)` is requested while enabled (`:319-364`), but the logs do not show that all swaps are unthrottled or that the display changes refresh mode. Android documents `ANativeWindow_setFrameRate` as an intended-rate hint which may influence display mode and buffer release timing; it does not independently set the producer's actual output rate ([NDK reference](https://developer.android.com/ndk/reference/group/a-native-window#ANativeWindow_setFrameRate), [Surface.setFrameRate](https://developer.android.com/reference/android/view/Surface#setFrameRate(float,int,int))).

The BufferQueue is shared, so bursty extra submissions can encounter queue limits, be delayed, or be superseded by later buffers. Android's graphics architecture describes producer/consumer queueing and fence-controlled buffer ownership; it does not imply every submitted buffer is physically scanned out ([BufferQueue and Gralloc](https://source.android.com/docs/core/graphics/arch-bq-gralloc), [SurfaceFlinger and WindowManager](https://source.android.com/docs/core/graphics/surfaceflinger-windowmanager)). The current `swapsExtra` value is elapsed time in extra swap calls, not a count of buffers latched/displayed.

The logs do **not** show a consistent 60-to-30 FPS result. They do show repeated guard-triggering drops: e.g. x2 `60.8 -> 51.3`, x4 `60.6 -> 54.8`, x8 `60.8 -> 50.4`, x16 `60.2 -> 55.1` (`log.txt:315,346,294,298`). At startup, a separate x2 session sampled `1303.2` FPS, selected offscreen mode because this exceeded the reported 120 Hz maximum, then reported a 265.3 FPS source sample and suspended (`log.txt:68-71`). That bursty baseline is evidence that the sampler can see highly variable source submissions; it does **not** prove the generator alone caused the entire drop.

#### 7. How are real FPS, generated FPS, and displayed FPS currently measured? Are these measurements reliable and independent?

- `Pacer::decideGeneration()` estimates source/native FPS by counting hook entries over a short time window. `FrameGenTiming.real` is also based on calls through the Frame Generation swap path. These represent source swap cadence, not a game's internal FPS counter and not confirmed scanout (`VirtualScreen.cpp:181-186,211-220,240-266`).
- The optional floating overlay's `recordFps()` counts successful EGL swap return values as native or generated and writes per-process numbers. `VirtualOverlayService.readFpsMetrics()` sums recent files and labels generated separately (`VirtualScreen.cpp:41-56,488-504`; `VirtualOverlayService.kt:159-212`). These are **successful submissions**, not verified SurfaceFlinger latch/present/display counts. Vulkan only records native presents in this code (`VirtualScreen.cpp:562-574`).
- The code logs a 120 Hz `ANativeWindow_setFrameRate` hint, but has no present-time, SurfaceFlinger FrameTimeline, or independent displayed-FPS measurement. Thus displayed FPS is **not measured**. Source and generated submission counters are software-side and share the same pipeline; they are not independent ground truth.

#### 8. How does the existing 8% performance protection work, and what components depend on it?

Each `Pacer` keeps a phase (`Measure`, `Trial`, `Active`, offscreen variants, `Suppressed`). It estimates a baseline after at least 1.5 seconds and 12 calls. It trials generation, then checks source-rate windows (750 ms for trial; 1 second when active, with at least 6 samples). If `nativeRate < nativeBaseline * 0.92` **and** the absolute drop is over 3 FPS, it changes to `Suppressed` and returns no generation. After a successful window it updates baseline with `max(previousBaseline, nativeRate)`, so the reference can ratchet upward. A continuously-called suppressed state does not automatically retry; changing level, FPS interval, vsync-bypass state, or a >2 s gap resets it (`VirtualScreen.cpp:141-224`).

The decision gates the GLES path in `swapped()`; when suppressed, native swaps continue and generated swaps stop. The same decision logic also handles the x2 offscreen-only case. It is not a Vulkan Frame Generation safety mechanism because there is no Vulkan generator here. The log messages and repeated reactivation after config toggles match this state machine (`log.txt:294-321`). The short window, single-thread hook-entry count, changing workload, and max-updated baseline make it a safety heuristic, not causal proof that the generator caused a drop.

### Direct Display Frame Generation

#### 9. Can the project create an independent presentation surface using SurfaceControl without root?

**Potentially, with a strict parent-surface boundary.** Android's public NDK `ASurfaceControl` API (available from API 29) can create a child of an `ANativeWindow` (`ASurfaceControl_createFromWindow`) and submit buffers with `ASurfaceTransaction_setBuffer`. This is a plausible rootless route for a child layer owned by the app's own game window. It does not grant permission to create or manipulate arbitrary top-level/system layers, reparent onto a display root, or control another app's window. A child is lifecycle-bound to its parent. Android describes the app-window SurfaceControl/BufferQueue ownership model in its [SurfaceFlinger documentation](https://source.android.com/docs/core/graphics/surfaceflinger-windowmanager); NDK APIs are in the [SurfaceControl reference](https://developer.android.com/ndk/reference/group/native-activity).

#### 10. Can real game frames be captured or shared with the independent rendering pipeline without CPU readback?

**A GPU-local handoff is feasible in principle, but not already available from the current game's default surface.** The GLES hook can copy the just-rendered default framebuffer into an owned GPU texture with `glBlitFramebuffer`; this already avoids CPU `glReadPixels`, but it executes on the game thread and the destination is an ordinary GL texture. To hand off independently, the capture must be written to an AHardwareBuffer/EGLImage-compatible ring, or copied/imported into a worker context with a supported sync primitive. For Vulkan, swapchain images must be accessible with valid transfer/source usage and synchronized against presentation/reuse. The game did not allocate its default framebuffer as a shareable AHardwareBuffer in the current code, and the source does not retrieve one from the EGL surface.

#### 11. Can AHardwareBuffer, EGLImage, or Vulkan external memory provide zero-copy sharing in the current architecture?

They can provide **shared allocation/import**, not automatic zero-copy access to the game's current swapchain. AHardwareBuffer is available from API 26 and the NDK documents passing its handle cross-process and importing it into EGLImage or Vulkan when supported ([AHardwareBuffer reference](https://developer.android.com/ndk/reference/group/a-hardware-buffer), [NDK stable APIs](https://developer.android.com/ndk/guides/stable_apis), [Khronos Android EGL extensions](https://registry.khronos.org/EGL/extensions/ANDROID/)). Current GLES history textures are allocated with `glTexImage2D`; there are no `AHardwareBuffer`, EGLImage, or Vulkan external-memory imports in the Frame Generation source. Capturing from the app's default framebuffer into an AHardwareBuffer still requires a GPU copy/blit unless the renderer is redirected to render into that shared allocation. Whether formats/usages can be imported must be queried per device; protected buffers and unsupported formats cannot be assumed shareable.

#### 12. Can generated frames be presented independently of the game's FPS limit and swapchain?

**The output scheduling can be independent; source capture cannot be independent of source frames.** A worker/output surface may submit generated and real images on its own cadence, not through the game's swapchain. It still needs each new source image, and must not hold or read a game buffer after the game/driver may reuse it. It cannot manufacture reliable motion information from a single static image when the game submits no new source frames. If interpolation runs on the same GPU, output may still contend with the game and reduce its rate.

#### 13. How should real and generated frames be combined into a single correctly ordered display stream?

Use one presentation owner/child layer with a monotonic frame sequence: captured source frame IDs/timestamps, generated phase(s) between adjacent source IDs, then the newest real endpoint. Submit only frames that can meet the next display deadline; drop stale synthetic work first and never delay the next real endpoint. Associate each source and output buffer with acquire/release fences, dimensions, transform, dataspace, generation/session ID, and intended presentation time. On API 35+, `SurfaceControl.Transaction.setDesiredPresentTimeNanos` is a desired time (the system tries to present at or after it; fences can still delay it), not a hard real-time guarantee ([API reference](https://developer.android.com/reference/android/view/SurfaceControl.Transaction#setDesiredPresentTimeNanos(long))).

#### 14. Should the independent surface present both real and generated frames, or only generated frames? Explain the trade-offs.

Prefer **both real and generated frames in one opaque full-frame stream**. This gives one ordering/timing authority and avoids the parent game surface appearing between generated overlays. The game surface can remain active behind the full-screen child; this avoids needing permission to hide or reconfigure the WindowManager-owned parent. The cost is that real frames also need copying/importing and resubmission, plus the extra output buffers and one or more frame intervals of queue latency.

Generated-only presentation can reduce output bandwidth, but the original game surface is still visible and SurfaceFlinger composites it concurrently. A midpoint image is not a transparent overlay; it would cover or conflict with the real frame. To use generated-only mode safely, the parent source layer must be hidden/alpha-controlled in a supported atomic way and shown at the right phases. The virtual app does not own a general top-level SurfaceControl for the parent in the inspected Frame Generation path. This alternative is harder to order and easier to flicker.

#### 15. How can the original game surface remain active without visually conflicting with the independent presentation surface?

Create a full-screen opaque `ASurfaceControl` child of the game's `ANativeWindow`, place it above the parent's buffer, and present the complete output stream there. The game continues rendering into its original surface, which remains behind the child. Keep system bars, cutouts, display rotation, clipping, alpha, and z-order consistent with the activity. Atomically hide/release the child when the session ends. This is a feasibility design, not implemented or proven on the OnePlus device. A child surface cannot outlive its parent, and any higher system/overlay layer remains above it.

#### 16. How should GPU fences, buffer ownership, and synchronization be handled without blocking the game?

Use a small bounded ring (at least enough buffers to cover source capture, generated output, and compositor use). The source thread enqueues a GPU copy/import operation with a fence and returns without waiting for CPU completion. A worker waits on the fence **on the GPU** where possible, imports the source handle, interpolates, and sends the output AHardwareBuffer plus its acquire fence to `ASurfaceTransaction_setBuffer`. Do not overwrite/recycle input or output until the relevant release fence/callback signals; duplicate/close fence FDs exactly as the API contract requires. On API 36, `ASurfaceTransaction_setBufferWithRelease` adds a reuse callback; earlier APIs need transaction-complete/release-fence tracking. Android's sync framework explicitly supports acquire/release dependencies and GPU-side waiting ([Synchronization framework](https://source.android.com/docs/core/graphics/sync)). Avoid `glFinish`, `vkDeviceWaitIdle`, synchronous CPU fence waits, and unbounded queue growth on the game's render thread.

#### 17. Can the independent output operate at 120 Hz while the game continues rendering at 60 FPS?

**Yes in principle, if the panel is actually running at 120 Hz, the layer is accepted, buffers arrive on time, and GPU budget is sufficient.** A 60 FPS source supplies at most one adjacent pair every 16.67 ms; x2 can derive one midpoint for each pair, then output about 120 buffers/s as `generated, real`. An API frame-rate request is only an intended-rate hint. SurfaceFlinger/HWC may latch/drop/repeat according to display mode, fences, layer timing, power policy, and vendor behavior. The current log's “Display rate hint 120.0 Hz” alone does not verify 120 Hz scanout.

#### 18. What additional GPU workload, memory consumption, and input latency would this introduce?

The interpolation shader work remains; direct output additionally needs capture/import, synchronization, and output composition. Reusing a shareable source buffer can avoid CPU copies, but the game default framebuffer will still likely require at least a GPU copy into a safe ring. A second full-frame output surface can also add SurfaceFlinger composition if HWC cannot scan it out as an overlay.

At RGBA8, one 1920x873 image is about 6.4 MiB; three output buffers are about 19 MiB. Two similarly sized source-history buffers add about 13 MiB. At 2376x1080, one image is about 9.8 MiB; three output buffers are about 29 MiB, plus source history, temporary flow/scratch textures, and SurfaceFlinger/HWC allocations. These are estimates; actual stride, format, alignment, and queue depth change them. GPU work increases approximately with generated phases and pixels; x4/x8/x16 must be capped by display cadence and performance, not blindly submitted.

To interpolate between A and B, B must exist before a midpoint can be computed. A decoupled output scheduler can avoid stalling the game CPU but may add roughly a source interval of look-ahead (about 16.7 ms at 60 FPS) plus queue/fence latency. A short output ring may add further display intervals. The current inline mode has less queueing latency but blocks the render thread and still presents the generated midpoint after B was rendered. Latency must be measured end-to-end, including input-to-photon, rather than inferred from `swap1` time.

#### 19. Can the existing frame interpolation algorithm be reused without significant changes?

**The math/shaders are reusable; the surrounding resource and submission code is not.** Frame history, frame-blend shader, flow estimation, and resolve phases can be retained conceptually (`Gles.cpp:187-225`). Direct mode needs AHardwareBuffer/EGLImage imports, multiple contexts/queues or shared GPU resources, explicit fences, output buffer ring, timestamps, and a worker/presenter. GLES and Vulkan resource bindings differ. Existing `FrameGenState` is keyed to an `EGLContext` and `EGLSurface`, and current draws target framebuffer 0; it is not an independent-output abstraction (`Gles.cpp:171-180,236-325`).

### Adaptive mode selection

#### 20. How can the system distinguish presentation bottlenecks from actual GPU performance bottlenecks?

Collect synchronized per-frame metrics in a controlled A/B run:

- Game source interval and CPU render-thread time, separately from swap/present wait.
- `eglSwapBuffers`/`vkQueuePresentKHR` time, BufferQueue dequeue/queue waits, acquire/release fence readiness, and SurfaceFlinger latch/present timestamps.
- GPU timestamp duration for game work and interpolation work; queue busy/idle intervals where the driver exposes them.
- Whether missed deadlines rise while GPU is idle (CPU/presentation contention) or GPU stays saturated (GPU bound).
- Perfetto FrameTimeline/surface/buffer events on supported devices, plus `EGL_ANDROID_get_frame_timestamps` or `ASurfaceTransactionStats` where available.

This repo's `FrameGenTiming` has CPU wall-clock averages for the hook stages only. It cannot make this distinction. Android documents BufferQueue/fences and SurfaceControl latch callbacks as separate pipeline events ([BufferQueue](https://source.android.com/docs/core/graphics/arch-bq-gralloc), [SurfaceControl](https://developer.android.com/ndk/reference/group/native-activity), [sync](https://source.android.com/docs/core/graphics/sync)).

#### 21. How should the original game FPS baseline be measured?

Measure a warm, stable source-only interval before enabling generation, ideally 3-5 seconds or longer, using a median and p95 frame interval plus successful source submissions. Keep the same scene, resolution, refresh setting, and thermal state; exclude loading, menus, pause, orientation changes, and surface recreation. A single maximum-rate burst is not a robust baseline. Maintain a rolling baseline only when source rate and game scene are stable; do not continually ratchet it upward from a short noisy window.

#### 22. How can the system detect that Frame Generation itself caused the FPS reduction rather than normal game workload changes?

Use repeated paired windows or controlled short A/B toggles while tracking source and GPU/presentation telemetry, not just source swap counts. Compare at equivalent scene/load and temperature. Estimate the extra cost of the FG pass and present path separately; if source time worsens while game GPU work remains stable but extra-swap waits rise, suspect presentation/backpressure; if total GPU busy grows and the GPU becomes saturated, suspect compute contention. Record scene/loading markers where possible. The current code does only baseline-then-trial on the same render hook and has no independent load signal, so it cannot prove causation (`Pacer::decideGeneration`, `log.txt:76-83,294-321`).

#### 23. How can the system switch between In-Game and Direct Display modes without flickering, freezing, losing frames, or recreating the game's rendering context?

Pre-create and warm the child output surface and its buffers while hidden. Continue capturing a bounded history in the existing game context. Once the independent pipeline has two valid source frames and a signaled output fence, atomically submit a full-frame buffer and show the child in one SurfaceControl transaction. Keep the game EGL/Vulkan context untouched. During handoff, tag buffers with a session generation and sequence number; discard stale output. On fallback, wait for the next valid native frame, atomically hide the child, then retire buffers only after release fences. If the child cannot be created or a device capability probe fails, remain on in-game mode. Do not destroy/recreate the game surface as part of mode switching.

#### 24. How can frequent switching between modes be prevented?

Use hysteresis and minimum residence time. Require multiple windows below a source-time threshold before entering direct mode; require multiple healthy windows with headroom before returning to in-game mode; enforce a cooldown (for example, several seconds) and ignore transition/loading windows. Keep separate thresholds for x2 versus higher multipliers. Base the trigger on measured source deadline misses and GPU/queue attribution, not a single short FPS dip. The current state machine already avoids immediate retries while suppressed, but it does not select a second mode and its trial windows are short.

#### 25. What should happen if Direct Display mode also reduces real game FPS?

Do not claim independence means no performance cost. First reduce generated phases/resolution/quality or use cheaper blend mode; cap generated output at available refresh slots. If game source deadlines still regress, reduce generation duty cycle or disable FG for that session while preserving source frames. Keep a source-priority output policy: never wait on generated GPU work from the game thread, drop a late synthetic buffer, and display the newest valid real frame. A mode transition does not eliminate GPU/thermal contention.

#### 26. How should x2, x4, and x8 multipliers behave when the requested output exceeds the display refresh rate?

Never submit more output phases than the display can latch. Compute an effective output target as `min(sourceRate * requestedMultiplier, actualDisplayRefresh)` and schedule only the phases that fit the available display slots, preserving each real frame. For 60 source / 120 display, x2 is the useful maximum; x4 nominally requests 240 output buffers/s and at most half can be shown. x8/x16 at this source rate add GPU/queue work without extra scanout, so clamp to the display budget or explicitly report that effective factor. When source rate is above panel refresh, output cannot exceed refresh; choose a sane sampling/drop policy instead of creating an offscreen stream and calling it displayed Frame Generation. Current `Window::apply()` caps its frame-rate hint to physical max, but `swapped()` still loops to the configured multiplier; it does not clamp actual generated swap count to the panel rate (`VirtualScreen.cpp:284-303,488-500`).

### Compatibility and limitations

#### 27. Is the proposed architecture compatible with both OpenGL ES and Vulkan?

The **output surface** can in principle be fed by either API via AHardwareBuffer and native fences, if device extensions/usages are supported. Input capture is API-specific. GLES needs an EGLImage/AHardwareBuffer bridge or GPU copy from the intercepted default framebuffer; Vulkan needs valid swapchain image usage, command-buffer copy/import, semaphores/fences, and possibly `VK_ANDROID_external_memory_android_hardware_buffer`. The current generator is GLES 3 only. Vulkan code in `MotionBlur/Vulkan.cpp` implements a motion-blur pass and present, not Frame Generation. A common algorithm core is possible, but separate GLES/Vulkan backends are required.

#### 28. Does the virtual application environment introduce restrictions involving SurfaceControl, Binder, SELinux, UID, or buffer sharing?

Yes. BlackBox guest activities run through host-declared proxy components and native code is loaded into the host app's guest process; Android sees the host app UID/process ownership at Binder/SELinux boundaries, while BlackBox virtualizes package identity in framework hooks. The public child-of-window path can operate on a window the process owns, but the virtual app cannot thereby acquire SurfaceFlinger system privileges, change another app's layer, or access a surface handle it was never given. Binder transport of an AHardwareBuffer handle is possible, but recipient lifetime, usage flags, fence FDs, and permissions must be explicitly managed. Existing BlackBox `SurfaceControl` reflection only declares a screenshot method; no Frame Generation SurfaceControl/AHardwareBuffer path exists (`third_party/blackbox/Bcore/src/main/java/black/android/view/SurfaceControl.java:8-11`; `RootGameTurboApplication.kt:39-61`).

#### 29. How would the architecture handle orientation changes, resolution changes, surface recreation, backgrounding, and application switching?

Key input/history/output state by parent surface, context/device, dimensions, format, rotation, and session generation. On resize/rotation, stop output submissions, drain/release buffers by fence, recreate ring resources at the new extent/transform, reset interpolation history, then resume after two source frames. On EGL surface/context or Vulkan swapchain recreation, retire old state only after GPU and compositor release. Hide the child when the guest activity is paused/backgrounded; release it when the proxy activity/window dies or app selection changes. Handle cutouts/insets and app display bounds exactly as the parent window. Existing GLES state is keyed by `(EGLContext,EGLSurface)` and releases/invalidates on surface/context changes and extent changes (`Gles.cpp:171-180,236-255,319-343`), but there is no independent layer lifecycle yet.

#### 30. Which Android versions and GPU architectures can support this approach?

The project builds for `minSdk 23`, targets/compiles against API 36. `AHardwareBuffer` starts at API 26; public NDK `ASurfaceControl` and `ASurfaceTransaction_setBuffer` start at API 29. Thus a public NDK child-layer implementation needs API 29+; Android 6-9 would require the current inline path or a different supported route. API 36 adds a buffer-release callback API, but should be an optimization, not a requirement ([AHardwareBuffer](https://developer.android.com/ndk/reference/group/a-hardware-buffer), [ASurfaceControl](https://developer.android.com/ndk/reference/group/native-activity)).

GPU vendor names alone do not establish support. Require runtime probes for GLES 3, AHardwareBuffer format+usage allocation/import, required EGL/Vulkan external-memory and fence extensions, dimensions, protected-content status, and SurfaceControl transaction behavior. Adreno, Mali, Xclipse, and other GPUs may support the primitives differently; no broad device matrix or direct-output implementation exists in this repo to confirm compatibility. The log confirms only the current GLES path on the attached test device.

#### 31. What parts of the current implementation can be reused, and what parts would require redesign?

**Reusable:** frame history and phase math, blending/flow/resolve shader concepts, virtual live-config parsing, refresh-rate capability lookup, FPS overlay UI (after changing its metrics semantics), surface/context lifecycle hooks, and the source-priority policy.

**Redesign:** current `swapped()` control flow; `FrameGenState` ownership keyed to EGL surface; default-framebuffer output; extra in-thread swaps; rate guard and measurement model; current display-rate hint assumptions; per-process file counter as displayed FPS; Vulkan backend; resource allocation and synchronization; SurfaceControl child creation, output buffer ring, async worker/presenter, handoff/recovery, and capability probes. A `FrameSource`/`FrameInterpolator`/`FrameOutput` separation should be introduced before adding a second backend.

#### 32. Is maintaining two presentation modes actually beneficial, or would an independent presentation pipeline be a better universal architecture?

Two presentation backends can be beneficial because the existing path has lower complexity/latency and is adequate when its source rate remains stable; the independent path can isolate presentation pacing and CPU swap waits. A universal independent path is not automatically better: it needs a GPU capture handoff, extra memory and composition, broader API/vendor support, and can still lower source FPS when the GPU is saturated. Recommended: share one interpolation engine, support two outputs selected by measured capability/performance, and keep passthrough as a third fallback. Do not maintain two copies of interpolation logic.

#### 33. Is there a better architectural alternative to the proposed approach?

The better framing is **decoupled capture + one output scheduler**, rather than “another surface” alone. Capture each real frame into an owned GPU-shareable ring with a fence; process interpolation on a worker GPU context/queue; schedule the complete real/generated stream to one child `ASurfaceControl` output. This directly addresses same-thread swap and same-queue bottlenecks while retaining a well-defined output order. It still cannot prevent GPU contention. If the extra copy alone harms the source, platform-wide system compositor hooks or proprietary driver integration would be needed for deeper interception, neither of which is a rootless ordinary-app solution. MediaProjection is not a better general substitute for low-latency game-frame capture because it adds consent/capture/composition and does not expose the game's render buffers directly.

## Architecture diagrams

### Proposed adaptive dual backend

```mermaid
flowchart LR
    G[Game GLES/Vulkan render] --> C[API-specific capture / shared GPU ring]
    C --> F[Frame history + interpolation core]
    G -->|healthy source cadence| I[In-game backend: same surface, inline extra swaps]
    F -->|independent mode selected| O[Async output scheduler]
    O --> B[AHardwareBuffer output ring + acquire fences]
    B --> S[ASurfaceControl child of game window]
    S --> SF[SurfaceFlinger / HWC at display cadence]
    I --> SF
    M[GPU timestamps + swap waits + latch/present feedback] --> A[Adaptive mode selector with hysteresis]
    A --> I
    A --> O
```

In direct mode, the child surface should carry **both** real and generated frames as one full-screen stream; the original game surface remains active behind it. During mode transitions, keep the game rendering context/swapchain alive and atomically show/hide the child surface after a valid buffer/fence is ready.

## Confirmed findings, assumptions, unresolved questions

### Confirmed from source and logs

- Current visible Frame Generation is a GLES3 feature in `MotionBlur/Gles.cpp`; the Vulkan path is motion blur/presentation plumbing only.
- Current GLES generation is performed synchronously from `swapped()` on the guest render thread, then posted with extra calls to the same saved EGL swap function.
- Current protection suppresses generation under the threshold described above. `log.txt` contains repeated explicit suspension messages for x2, x4, x8, and x16.
- The logs show x2/x4/x8/x16 source rates and hook timings stated in Q6. They do not show independently measured display output.
- Existing generated FPS overlay counts successful swap submissions; current code has no reliable displayed-FPS metric.
- The current code already performs GPU-local framebuffer blits into private textures; it does not use CPU readback for GLES Frame Generation.
- No Frame Generation path in the inspected code creates `SurfaceControl`, `ASurfaceControl`, `AHardwareBuffer`, EGLImage imports, or Vulkan external-memory resources.

### Assumptions used for feasibility estimates

- Direct output would use an opaque child layer associated with the guest app's own current window and would present a complete output image.
- AHardwareBuffer dimensions/formats/usages and EGL/Vulkan import paths are runtime-probed, not assumed available.
- Memory examples assume 4 bytes per pixel and triple-buffered output; actual allocator stride and queue depth are device-dependent.
- The system is allowed to choose/maintain 120 Hz for the target window; a frame-rate hint alone does not guarantee it.

### Unresolved before implementation

1. Is the observed source slowdown mostly extra `eglSwapBuffers`/BufferQueue wait, interpolation GPU time, or unrelated game-scene/thermal variation? Current logs cannot attribute it.
2. Does the specific OnePlus device allow a child `ASurfaceControl` layer created from the virtual app's `ANativeWindow` and preserve it at correct z-order/rotation without root?
3. Which AHardwareBuffer formats/usages and EGLImage import extensions work on that device for sampled+color-output+composer use? What release-fence callbacks are available at runtime?
4. Can the game back buffer be copied to a shared buffer with one short, nonblocking GPU command without introducing source stalls? Can EGL fences be exported/imported across the chosen contexts?
5. What Vulkan capture strategy is acceptable when swapchain images lack transfer-source usage or the app uses protected content, incremental present, multiple swapchains, or unusual formats?
6. What is the acceptable added input-to-photon latency and memory budget? Should direct mode add roughly one source frame of look-ahead to get midpoint timing?
7. What exact telemetry can be read on the device for SurfaceFlinger latch/present and HWC display mode without privileged access?
8. How should protected-content games, DRM, overlays, HDR/dataspace, multi-window, foldables, and activity transitions degrade?
9. Which target devices/API levels form the supported compatibility matrix? The app minSdk is below the public NDK SurfaceControl path.

## Feasibility assessment and recommendation

| Area | Assessment |
|---|---|
| Rootless independent child layer | Feasible on API 29+ in principle, if parent `ANativeWindow` ownership and device behavior validate. Not a top-level SurfaceFlinger bypass. |
| Share/import GPU buffers | Feasible on API 26+ when allocation usage/format and EGL/Vulkan extensions support it. Sharing the handle is zero-copy; getting pixels from the game's current swapchain may still require a GPU copy. |
| Preserve source CPU FPS | Likely improved if current swap/BufferQueue waits are causal and capture handoff is short. Not guaranteed if GPU/thermal bound. |
| GLES reuse | High for interpolation shader/math; low for current EGL surface/state/output assumptions. |
| Vulkan reuse | Interpolation concepts may transfer; a separate capture/compute/present backend is required. Current Vulkan code is not FG. |
| 120 Hz output from 60 Hz source | Feasible if midpoint and real buffers arrive on display deadlines and panel actually runs at 120. Requires output scheduler and displayed-frame telemetry. |
| x4/x8/x16 above display budget | Extra submissions cannot create scanout slots. Clamp effective generation to display refresh and avoid wasting work on frames guaranteed to be dropped. |

**Recommended direction:** build a shared frame-source/interpolation/output design, then prototype the direct child-surface path on API 29+ with x2 at a fixed 60-to-120 workload. Keep the existing in-game path for supported cases where telemetry shows it does not reduce source cadence. Use measured switch criteria with hysteresis; if independent mode still drives the GPU into saturation, lower quality/factor or pass through native frames. Do not use current 8% hook-entry heuristic as proof of causality, and do not remove safety behavior until a source-priority fallback remains in place.

## External Android references

- [SurfaceFlinger and WindowManager (AOSP)](https://source.android.com/docs/core/graphics/surfaceflinger-windowmanager)
- [BufferQueue and Gralloc (AOSP)](https://source.android.com/docs/core/graphics/arch-bq-gralloc)
- [Synchronization framework and fences (AOSP)](https://source.android.com/docs/core/graphics/sync)
- [Native Hardware Buffer (Android NDK)](https://developer.android.com/ndk/reference/group/a-hardware-buffer)
- [Native SurfaceControl/ASurfaceTransaction APIs (Android NDK)](https://developer.android.com/ndk/reference/group/native-activity)
- [Android NDK stable APIs / EGLImage import overview](https://developer.android.com/ndk/guides/stable_apis)
- [EGL Android extension registry (Khronos)](https://registry.khronos.org/EGL/extensions/ANDROID/)
- [ANativeWindow frame-rate request](https://developer.android.com/ndk/reference/group/a-native-window#ANativeWindow_setFrameRate)
- [SurfaceControl.Transaction desired presentation time](https://developer.android.com/reference/android/view/SurfaceControl.Transaction#setDesiredPresentTimeNanos(long))

## Phase 0 addendum

This addendum assesses the proposed dense, bidirectional image-pyramid flow at HEAD `89444d4`. It does not change the generator. Evidence was collected from the connected PJD110 and the existing `/storage/emulated/0/virtual-session.log`. The archived session contains several algorithms and graphics APIs, but has no marker identifying the reported random-shapes or straight-line run. Consequently, session-wide observations below are not assigned to either test. Earlier sections of this document describe older revisions and are not evidence of the current implementation.

### 1–3. Test identity, backend, and persisted mode

**Backend for the failing test — UNKNOWN.** The archived session shows a Vulkan pipeline (`fg-flow` and `fg-resolve`) and a separate GLES independent worker. A Vulkan line reports `api=Vulkan x16 ... algorithm=1`; a GLES line reports `GLES independent worker ready ... 1152x1600`. These establish that both paths ran during that archive, not which path rendered the failing shapes. The installed external package `com.yassernull.boxmotion` is present. A logcat crash names its `BoxMotionVulkan` thread, which establishes Vulkan capability in that app, not the backend of the failing run. See `MotionBlur/Vulkan.cpp:543-553`, `MotionBlur/Gles.cpp:1646` and the raw archive excerpt in `answer_assets/phase0_session_excerpt.log`.

**Stored algorithm indices for both named profiles — UNKNOWN.** The real per-package config is under the app's private `files/config/` directory (`app/src/main/java/com/yassernull/rootgameturbo/ui/activities/MainActivity.kt:1381`). `adb shell cat /data/data/com.yassernull.rootgameturbo/files/config/com.yassernull.boxmotion` returned `Permission denied`; `run-as` reported the package is not debuggable. The archive contains runtime indices 1, 2, 3, 4, 6, 7, 8, 9 and 10 at different times. None is labeled as the failing or passing test. A profile export or an app-data read through the app, together with a timestamped fresh test session, would resolve this.

**Random-shapes generator — UNKNOWN.** A whole-repository search for random shapes and moving-square generators found no matching test source. The repo has a synthetic isolated-square regression at `third_party/blackbox/Bcore/src/test/cpp/framegen_isolated_translation_test.py:87-94`, which does not identify the user's random-shapes scenario. The external `com.yassernull.boxmotion` APK is installed, but its source, seed, shape count, velocities, reversal logic, background, source FPS and capture resolution were not available from the repository or archive. The generator source or its test settings and ground-truth export would reveal these. The archived GLES worker reports 1152×1600, and another reports 1080×2376. Neither is attributable to the failing test.

The settings UI writes `VIRTUAL_FRAMEGEN_ALGORITHM` (`app/src/main/java/com/yassernull/rootgameturbo/ui/components/FrameGenerationSettings.kt:41-57,114-127`). The virtual config parser accepts indices below `FG_ALGORITHM_COUNT` and calls `configureFrameGen` (`third_party/blackbox/Bcore/src/main/cpp/Utils/VirtualScreen.cpp:102-105,129`). `configureFrameGen` selects the stored value or a blend/Balanced default, and `frameGenAlgorithm()` returns its atomic value (`MotionBlur/Gles.cpp:1707-1717`). Vulkan reads it at `MotionBlur/Vulkan.cpp:896-903`; direct GLES reads it at `MotionBlur/Gles.cpp:1515-1521`. Root-mode settings choose LSFG through `FRAMEGEN_BACKEND=LSFG` (`FrameGenerationSettings.kt:63-74`), so the virtual algorithm index is not by itself proof that LSFG rendered a particular test.

### 4–6. Device capabilities

**Android Vulkan format flags:** A scratch probe outside the repository loaded `/system/lib64/libvulkan.so` directly and enumerated one physical device, `Adreno (TM) 750`, vendor `0x5143`, driver `0x802fa029`. `vkGetPhysicalDeviceFormatProperties` returned optimal-tiling flags `0x8001fd83` for `VK_FORMAT_R16G16_SFLOAT` (83), `0x8001fd83` for `VK_FORMAT_R16G16B16A16_SFLOAT` (97), and `0x800ffd83` for `VK_FORMAT_R8G8B8A8_UNORM` (37). All three include sampled image (`0x1`), storage image (`0x2`), color attachment (`0x80`), linear filtering (`0x1000`), transfer source (`0x4000`) and transfer destination (`0x8000`). The unparsed high feature bits are preserved in the raw flags. Successful allocation and shader execution under the app's selected physical device remain **UNKNOWN**. Raw output is `answer_assets/phase0_vulkan_probe.log`. Current Vulkan eligibility checks RGBA8 sampled, storage and linear-filter support (`MotionBlur/Vulkan.cpp:720-727`).

**GLES capability probe:** A scratch native executable outside the repository linked Android's `/system/lib64/libEGL.so` and `/system/lib64/libGLESv3.so` and ran through `adb shell`. It created an ES 3 context on Adreno 750, reporting `OpenGL ES 3.2 V@0762.41`, `GL_EXT_color_buffer_float`, `GL_EXT_color_buffer_half_float`, `GL_EXT_disjoint_timer_query`, and `GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS=1024`. RG16F (`0x822f`) and RGBA16F (`0x881a`) allocations returned GL error `0`, accepted `GL_LINEAR` parameters with GL error `0`, and each framebuffer returned `GL_FRAMEBUFFER_COMPLETE` (`0x8cd5`). This verifies texture parameter acceptance, not a sampled filtering accuracy test. The production generator creates ES 3 contexts (`MotionBlur/Gles.cpp:892,1109-1110`) and compiles fragment programs from `FrameGenerationShaders.h` (`MotionBlur/Gles.cpp:305-328`); its active context's extension state is **UNKNOWN**. Raw probe output is `answer_assets/phase0_gles_probe.log`. `FrameGenerationGpuTimers.h:60-70` checks the timer extension and entry points at runtime.

Current Vulkan descriptor layout uses eight bindings per set, five combined-image samplers and three storage images (`MotionBlur/Vulkan.cpp:336-340`), with an FG pool for eight sets, 40 sampler descriptors and 24 storage descriptors (`MotionBlur/Vulkan.cpp:569-598`). The same system Vulkan probe reports `maxComputeWorkGroupSize=(1024,1024,1024)`, `maxComputeSharedMemorySize=32768` bytes, `maxImageDimension2D=16384`, and per-stage/per-set sampled and storage descriptor limits of 16777216 each. These are advertised limits, not validated practical allocation counts.

### 7–9. Resource and integration scope

Vulkan's allocator hardcodes `VK_FORMAT_R8G8B8A8_UNORM`, one mip level, and a total image-memory budget from `settings.memoryMb` (default 128 MiB) (`MotionBlur/Vulkan.cpp:262-280`, `MotionBlur/MotionBlur.h:9-12`). Blur history allocates two images at `historyExtent`, plus optional full-size raw, small flow/guide and full-size output (`MotionBlur/Vulkan.cpp:328-332`). Frame generation adds two full-resolution endpoints; a half-resolution motion coordinate system; fine forward/backward fields of `ceil(halfWidth/4) × ceil(halfHeight/4)`; coarse fields of `ceil(halfWidth/32) × ceil(halfHeight/32)`; and three 4×1 metadata images (`MotionBlur/Vulkan.cpp:558-568`). GLES allocates RGBA8 textures with linear filtering (`MotionBlur/Gles.cpp:237-241`), two full-size frame textures, two fine and two coarse flow textures, and metadata (`MotionBlur/Gles.cpp:221-232,340-345`). The native driver may pad allocation sizes, so memory budget must use actual Vulkan requirements or GL allocation telemetry.

**Conditional size estimate at 1080×2376, which appears in an archived GLES line and is not confirmed as the failing capture:** one full-resolution image contains 2,566,080 pixels. A four-level half-float 2-channel pyramid uses `(1+1/4+1/16+1/64) × 2,566,080 × 4 = 13,632,300` bytes, or 13.00 MiB per endpoint. Two endpoints require 26.00 MiB if one such pyramid is stored for each. A full-resolution forward/backward RG16F flow pair adds `2 × 2,566,080 × 4 = 20,528,640` bytes, or 19.58 MiB. An 8-bit occlusion pair adds 4.89 MiB. This illustrative total is **50.47 MiB**, before extra pyramid levels, gradients, ping-pong flow buffers, alignment and output buffers. At five levels, the pyramid pair adds another 0.08 MiB. A real design needs new formats in `allocate`, sampler/storage views, pipeline descriptors, barriers and dispatches in `Vulkan.cpp:262-280,543-599` and parallel texture/FBO/program changes in `Gles.cpp:237-241,305-345`. The number of images and exact allocation budget are **UNKNOWN** until the algorithm's buffer lifetime is specified.

Adding index 11 while retaining 0–10 requires an appended label and selection range in `FrameGenerationSettings.kt:41-57,114-127`, an enum value and count 12 in `MotionBlur/MotionBlur.h:21-23`, acceptance by the parser's count check in `Utils/VirtualScreen.cpp:102-105`, and dispatch/selection in `Gles.cpp:1707-1717,1515-1521` and `Vulkan.cpp:896-904`. Vulkan's phase cache is dimensioned by the count at `Vulkan.cpp:116-117`; new pipelines/descriptors need setup at `Vulkan.cpp:543-599`. Direct GLES mode selection and program setup are at `Gles.cpp:305-328,1515-1521`. The existing root-mode LSFG engine is selected separately at `FrameGenerationSettings.kt:63-74`.

GLES fragment source is checked into `MotionBlur/FrameGenerationShaders.h`, while Vulkan compute source resides under `MotionBlur/shaders/framegen*.comp`. `MotionBlur/build_shaders.py:45-52` compiles Vulkan SPIR-V include files and `Vulkan.cpp:25-37` embeds them. The existing Mesa regression extracts four GLES strings from the checked-in header (`framegen_isolated_translation_test.py:77-79`) and compares the isolated recovery body plus flow estimator functions against Vulkan (`framegen_isolated_translation_test.py:245,478-483`). Adding a fifth GLES string breaks that `len(sources)==4` assertion and positional unpacking. A new Vulkan shader would need a build-list entry and corresponding compiled include. The current parity assertions cover selected functions, not whole-shader equivalence.

### 10–13. Time and image baseline

**Failing pair's time budget — UNKNOWN** because its source FPS, multiplier, actual display period and backend are unidentified. `FrameGenerationTiming.h:129-155` calculates output count from source-pair interval and display period, then spaces playback deadlines by `pairInterval/count`; `FrameGenerationDisplayClock.h:15-21,35-52` supplies measured display period. For an *illustrative* 5 FPS, x16, 120 Hz case, the pair interval is 200 ms, the display has 24 slots in that interval, and the configured output count is 16. Consecutive outputs are 200/16 = 12.5 ms apart. Total flow, resolve, copies and competing game work must fit the queue/deadline schedule; 200 ms is only the pair-level throughput bound, not a measured GPU allowance.

**Per-stage GPU timings for the failing mode — UNKNOWN.** The archived session contains no `VirtualFrameGenGpu` or `VirtualFrameGenMotion` lines. The GLES timer stages are `HistoryCopy`, `Flow`, `Isolated`, `Recovery`, `Resolve`, `OutputCopy` and `NativeCopy`; they emit only with `debug.rgt.fg.gpu_timing=1` and the timer extension (`FrameGenerationGpuTimers.h:17-54`). The requested Vulkan stage timings are **UNKNOWN** because this GLES timer class does not instrument Vulkan. The archived `VirtualFrameGen` lines give submission/presentation counters and CPU call times, which are not GPU stage times. `framegen_candidate_ab_test.cpp` and `framegen_device_test.cpp` are standalone tests and cannot attach their measurements to the unidentified failing session. The device test does report five boundary square positions × fifteen phases passing and a 120.000 Hz display-clock callback; its raw output is in `answer_assets/phase0_device_test.log`.

**Test-specific `VirtualFrameGenMotion` and `VirtualFrameGenCadence` lines — UNKNOWN.** Archived GLES cadence lines are present but lack a test marker and include idle `DIRECT_PREPARING` pipelines. Representative raw lines, including a nonzero direct-GLES interval, are in `answer_assets/phase0_session_excerpt.log`. A fresh run needs named start/end markers, real config export and logcat capture with GPU timing enabled.

**Three source PNGs, generated PNGs and ground-truth positions — UNKNOWN.** No lossless untinted frame sequence, per-pair generated image dump or generator ground-truth positions were found. The archived recording and `rgt-minecraft-frames.rgba` are different content. A test generator export plus capture of three consecutive source frames and every generated image for one named failing pair is required. No PNGs were fabricated.

**Isolated metadata acceptance over 30 multi-shape pairs — UNKNOWN.** `isolatedResolve` reads texel `(1,0)` of global metadata (`MotionBlur/shaders/framegen.comp:19-27`). Neither logcat nor the existing GPU diagnostics exports thirty consecutive metadata texels linked to shape count. The optional detector and its metadata must be read back in a dedicated named capture; its single-region bounds and stable-background criteria are in `MotionBlur/shaders/framegen_isolated.comp:35-73,131-166`.

### Remaining unknowns and feasibility risks

The blocking unknowns are the exact failing and passing profile configs, their backend and runtime mode, the random-shapes generator and ground truth, production-context GLES extension and FBO support, real capture dimensions, stage GPU cost, source/generated PNGs, and thirty-pair isolated acceptance. The needed access is a named live test session with config export and untinted captures, plus small device probes in the same graphics contexts used by the application. The current 128 MiB Vulkan image budget and eight-binding descriptor layout constrain extra pyramid buffers (`MotionBlur/Vulkan.cpp:269-270,336-340`). The proposal's full-resolution bidirectional flow and visibility maps have an unmeasured GPU cost. Those facts prevent a device feasibility verdict or a numerical quality baseline for the failing test.
