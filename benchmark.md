# Adaptive Frame Generation benchmark

## Execution

| Check | Result | Evidence |
|---|---|---|
| `./gradlew :app:assembleDebug` | **Passed** | Built Bcore and the debug APK for `arm64-v8a` and `armeabi-v7a`. Termux's host `llvm-strip` could not run; Gradle packaged `libblackbox.so` unstripped. |
| Install/current-build run | **Passed for GLES Direct x2 and x16** | Installed debug APK on OnePlus PJD110 / Android 16. The x16 capture is [log-current.txt](</data/data/com.termux/files/home/root-game-turbo/log-current.txt>); the new x2 displayed-rate capture is [log-displayed-fps.txt](</data/data/com.termux/files/home/root-game-turbo/log-displayed-fps.txt>). |
| Displayed FPS overlay | **Passed for GLES Direct and supported In-Game GLES** | On the current OnePlus PJD110 / Android 16 run, In-Game log windows reported 59.4–59.5 displayed FPS at about 59.5 source FPS, then 76.1 during the x2 trial before switching to Direct. The Direct overlay showed 120 FPS and callback logs were about 120/s. See [rgt-fps-metric-installed.png](</data/data/com.termux/files/home/root-game-turbo/rgt-fps-metric-installed.png>) and [log-displayed-fps.txt](</data/data/com.termux/files/home/root-game-turbo/log-displayed-fps.txt>). |
| Direct output orientation | **Observed upright** | The current run's landscape screenshot is [rgt-direct-postfix.png](</data/data/com.termux/files/home/root-game-turbo/rgt-direct-postfix.png>). |
| Vulkan virtual-app Frame Generation | **Not implemented / not tested** | Bcore has no Vulkan Frame Generation path. |
| x2/x4/x8 current-build benchmark | **Partial** | A live x2 Direct run is captured separately; x4/x8 and controlled source rates remain untested. |
| Controlled fixed-load/Perfetto/GPU timing/latency | **Not run** | The run used Drift Max Pro (`com.tiramisu.driftmax2`), not a controlled renderer; GPU execution time and input-to-photon latency are unavailable. |

## Fresh GLES x16 run

Device-reported display refresh was 120 Hz. The selected FPS slider showed 121 FPS and Frame Generation was x16. The app initially measured source at 59.1 FPS; the in-game trial dropped to 42.4 FPS, then the selector transitioned to Direct Display. The Direct worker stayed active rather than entering a recurring disable/retry cycle.

Across 12 steady one-second Direct log windows from 02:32:06 to 02:32:17 UTC/local device time:

| Metric | Measured average | Meaning |
|---|---:|---|
| Real/source FPS | **60.3** | GLES source swap cadence entering the capture hook. |
| Captured source FPS | **60.3** | Frames copied to the bounded worker queue. |
| Generated GPU submissions | **904.1** | Interpolation phases actually computed by the worker, about 15 per source frame. This is above the display refresh. |
| Actual source-based total production | **964.4** | Real source plus computed generated frames (`60.3 × x16`). |
| Configured slider target × multiplier | **1,936 FPS** | `121 × x16`; this is the selected target, not a measured result. |
| Direct output submissions | **96.6** | SurfaceControl buffers submitted per second. |
| SurfaceControl presentation-completion callbacks | **96.7** | Completion callback rate, below the panel's 120 Hz maximum. It does not measure input-to-photon latency. |
| Physical refresh | **120 Hz** | Device-reported maximum for this run. |

The run confirms that x16 interpolation work continues above refresh and that Direct mode restores source cadence to about 60 FPS after the in-game trial. It does **not** meet the configured 1,936 FPS target: current generation produces `actual source FPS × multiplier`, so a game capped below the selected slider produces less than `slider × multiplier`. The direct presentation path also delivered about 97 completed buffers/s rather than filling all 120 Hz slots. Those are remaining implementation/performance gaps, not successful acceptance criteria.

At the final sample, cumulative worker counters were 0 dropped captures, 16,522 stale/deadline candidates, 539 output-ring misses, and queue depth 0. These counters accumulated over the worker session; they are not per-second rates. The system remained bounded and did not disable generation when a candidate missed a deadline or output slot.

The fresh log also contains `FATAL EXCEPTION` lines from `com.android.vending:background` (Play Store background processes). There was no `AndroidRuntime` fatal exception for the virtual game process during this run.

## Not measured

- x4/x8 and the 60/120 FPS controlled source matrix.
- Vulkan capture/generation/presentation.
- GPU kernel time, CPU/GPU saturation attribution, memory bandwidth, temperature/thermal drift, input-to-photon latency, and long-run FD/resource leaks.
- Verified scanout FPS independent of the SurfaceControl completion callback metric.

`surfacePresentedFPS` is the SurfaceControl transaction-completion callback count. Android defines the completion callback as notifying when a frame containing the transaction updates was presented. No end-to-end latency or independent hardware scanout trace was collected.

## Displayed-FPS overlay validation

Installed the current build and opened the virtual Minecraft GLES session on the OnePlus PJD110 / Android 16 device. The in-game path logged `displayedMetric=egl-display-present` and measured 59.4–59.5 distinct presented frames/s before generation, then 76.1/s during a source-regressed x2 trial. The selector moved to Direct Display while keeping generation enabled. The floating counter then showed `Displayed FPS: 120` at 120 Hz, matching Direct `surfacePresentedFPS` samples of 119.8–120.9/s. This confirms both the in-game EGL metric and the Direct callback metric are numeric on this device; it is not a controlled performance benchmark.

In Direct mode the displayed rate is the SurfaceControl transaction-completion rate for the child layer. In-Game GLES uses `EGL_DISPLAY_PRESENT_TIME_ANDROID` if the surface exposes it; this reports the frame's display-present timestamp, not input-to-photon latency. Unsupported EGL surfaces and the unimplemented Vulkan guest path still show unavailable.
