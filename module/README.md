# Root Game Turbo (Magisk Zygisk)

The current build selects applications by their individual Root Game Turbo
configuration files on ordinary Android. It uses the public Magisk Zygisk API v4 (`zygisk.hpp`,
`REGISTER_ZYGISK_MODULE`) and statically linked Dobby hooks for public GLES,
EGL and Vulkan identity queries, plus optional Java screen hooks. Magisk loads the module through
`zygisk_module_entry` from `zygisk/<abi>.so`.

Properties use the real values unless an explicit `prop>` rule is configured.
Extension lists, feature flags,
limits, unsupported function pointers and invalid/no-context results remain
actual. Configured version reports are capped to the real driver/context version.

ARM64 hooks explicitly activate Dobby's near-branch plugin and reject entry
patches wider than four bytes. This preserves adjacent short Vulkan dispatch
functions; if a nearby trampoline cannot be allocated, that hook is skipped.

## Current build: version 41, complete GLES scenes at reduced resolution

Resolution overrides now scale the window framebuffer's viewport and scissor
coordinates together. Previously the buffer shrank while the renderer kept its
original pixel coordinates, cropping the scene and making it appear zoomed.
The same raster mapping is used by virtual mode and the Magisk module, including
GLES1/2/3 entry points. HWUI also scales its root drawing node to fit the output
buffer, preserving the view layout and input coordinates. Renderers already using
the target resolution keep those coordinates, and offscreen framebuffers retain
their own dimensions. Native Vulkan rendering is unchanged by this correction.

An on-device EGL/ImageReader test reproduces the crop before the fix and verifies
all four scene corners, scissor placement, offscreen framebuffer coordinates and
target-size coordinates afterward. A HardwareRenderer test also verifies all four
UI corners in the smaller buffer, and CPU-Z was inspected on-device at 720x1584.
The module is compiled and packaged separately;
the Magisk path has not been exercised on a rooted device for this correction.

Virtual frame generation now has one fixed algorithm: Balanced. Algorithm
indices, blending flags and alternate mode implementations were removed from
the runtime and settings UI. The virtual engine applies the same bidirectional
motion interpolation for every generated phase. NullFG's independent x2 path
also always runs its motion estimator; `NULL_FG_FRAME_BLENDING` is no longer a
supported setting.

## Version 40, fresh deficit measurements and no blocking output spacing

The supplied `11_11-09-27-59_482.log` contains ten accepted generated requests.
Generation then stops in `native_rate_regressed` cooldowns. Native-only rates
also vary substantially, so the log cannot attribute every slowdown to generation.
The preceding build adds approximately 14 ms before some original requests;
this injected CPU wait is removed in version 40 on both GLES and Vulkan paths.
The original native FPS limiter and driver presentation behavior remain.

NullFG now observes two 250 ms native-only deficit windows, uses the newest
window as its baseline, and rechecks after 500 ms instead of a three-second
cooldown. A failed trial is compared with fresh native-only throughput. If native
throughput recovers, the next generation quota is halved (minimum 1/16). If the
source remains slow, its latest baseline is measured again. This is evidence of
possible generation overhead versus a persistent source slowdown, not proof of
causality. The permanent previous-regression hold is removed for NullFG; existing
native regression and definitive physical-display rejection guards remain.
The target tolerance is now 1% (minimum 0.5 FPS). Low quotas get a longer output
evaluation window to allow fractional credit to produce a frame. NullFG remains
x2 maximum and can still fail to reach a target because of GPU or presentation
costs. This build does not implement an asynchronous presenter or guarantee
separate display scanouts.

When physical display timestamps are unavailable, EGL optionally tracks
`EGL_COMPOSITION_LATCH_TIME_ANDROID`. New `composition_latched` and `not_latched`
outcomes have separate counters in `[NullFG.Composition]`. These indicate
compositor selection, never physical display confirmation or displayed FPS.
Missing feedback remains unknown.

## Presentation feedback and detailed NullFG logs

The submission overlay still measures accepted native/generated swap requests.
It cannot establish that every request was displayed, that pixels differ, or
that interpolation looks smooth. The supplied 30+30 report needs platform
presentation feedback and cadence data to distinguish these cases.

New global controls in `/sdcard/settings.prop` (also accepted in profiles):

```properties
null_fg=true
FPS_LIMIT=60
NULL_FG_PRESENT_LOG=true
NULL_FG_PRESENT_PACING=false
```

Verbose logging defaults to false. `NULL_FG_PRESENT_PACING` is retained for
configuration compatibility but no longer enables blocking CPU spacing, even
when an existing settings file sets it to true.
Profiles override matching global keys. Restart the application after editing.
The module continues using the ordinary Magisk Zygisk API. LSFG/legacy backend
selection, NullFG motion estimation, Motion Blur and the SUBMIT/S overlay remain.

### Presentation feedback

On eligible EGL surfaces, the module optionally enables
`EGL_ANDROID_get_frame_timestamps`, obtains the ID immediately before each
swap, and asynchronously polls `EGL_DISPLAY_PRESENT_TIME_ANDROID` for that ID.
A positive display timestamp confirms that buffer's presentation event;
`EGL_TIMESTAMP_INVALID_ANDROID` means that event did not occur. Pending, expired,
unsupported, failed or inconsistent-clock queries remain unknown. IDs equal to
zero are valid when successfully obtained. Compositor interval information,
when supported, provides diagnostic refresh interval information.
See [the EGL extension specification](https://registry.khronos.org/EGL/extensions/ANDROID/EGL_ANDROID_get_frame_timestamps.txt).

For Vulkan, a supported `VK_GOOGLE_display_timing` extension is added to the
module's device-creation attempt without changing the app's other configuration.
If creation fails it retries without that addition. Each tracked present receives
an ID, and `vkGetPastPresentationTimingGOOGLE` correlates returned
`actualPresentTime` values with native/generated submissions. A missing or zero
timestamp is unknown, never proof of a dropped frame. If the application already
requested this extension, the module does not consume its one-shot timing history;
feedback is explicitly unavailable for that case. Existing app present extension
chains continue to bypass generation. See [the Vulkan timing structure](https://docs.vulkan.org/refpages/latest/refpages/source/VkPastPresentationTimingGOOGLE.html).

Tracking is bounded to 256 pending records per surface and a two-second timeout;
EGL polling checks at most 16 records per call and does not wait for completion.
Vulkan consumes at most 64 timing records per poll. Polling is throttled to at
most once per two milliseconds and only runs while the app presents or retires a
tracked surface. No background presenter, image readback or runtime test is used.
Expiry, capacity limits and surface retirement produce unknown outcomes.
Presentation IDs and state are per surface/swapchain, and detailed records retain
native/generated identity. The APIs are dynamically resolved and optional.

### Output spacing and native priority

Generated and original requests are no longer separated with CPU sleeps.
`NULL_FG_PRESENT_PACING` has no behavioral effect in this version. The native
FPS limiter is unchanged. The app's EGL swap interval, Vulkan present mode and
presentation timestamps are preserved. Driver buffer queues can still block a
swap; `[NullFG.Submit] callMs` records that cost. Closely submitted buffers can
still be replaced in MAILBOX mode. This change removes a measured source of
native delay and does not establish that both requests reached separate scanouts.

The controller still bypasses generation
when the original rate reaches the target and never divides the native cadence
by the multiplier. EGL feedback showing eight definitively unpresented generated
buffers, zero confirmed generated buffers and at least four confirmed native
buffers suspends generation for that surface until restart. Unknown feedback
does not trigger this rule. Timestamp feedback cannot diagnose all interpolation
quality problems: rejected motion regions can retain current-frame pixels, and
50/50 blending can show overlapping images even when its buffer is displayed.

### Reading the detailed log

All lines retain tag `RTX_SPOOF_ZN`. These prefixes identify the evidence:

- `[NullFG.Decision]`: source interval, target phase, warmup, native-only baseline,
  fractional credit, budget, valid history and whether capture was selected.
  A selected capture with zero requested frames primes the adjacent pair.
- `[NullFG.Pacing]`: diagnostic interval and submission gap; `waitedMs=0`
  confirms that the module added no output-spacing sleep. This is not display confirmation.
- `[NullFG.Submit]`: surface, serial, frame ID, native/generated kind, method,
  API result, enqueue time and swap-call duration.
- `[NullFG.Feedback]`: matching ID/kind and outcome `presented`, `not_displayed`
  or `unknown`, with actual display timestamp, age and reason. EGL can also report
  `composition_latched` / `not_latched`, which are not physical display outcomes.
- `[NullFG.FeedbackDetail]`: Vulkan earliest/desired time and presentation margin.
  Desired time remains zero; application presentation timestamps are preserved.
- `[NullFG.Display]`: cumulative submitted/confirmed/not-displayed/unknown/failed
  counters for each kind, pending count and feedback-arrival rates.
- `[NullFG.DisplayCadence]`: unique recent presentation timestamps, their average,
  minimum and maximum gaps, timestamp age and estimated `recentDisplayUpdateHz`.
  `-1` means insufficient or stale feedback. This is a buffer-update estimate,
  not a measurement of unique motion content or the game's rendering rate.

For example, a confirmed average gap near 33 ms suggests roughly 30 buffer
updates per second. A near-16.7 ms average suggests roughly 60. Confirmation of
generated buffers alongside those timestamps establishes presentation events;
`contentUnique=unverified` still applies. The detailed log can generate several
lines per frame and affect performance. After capturing diagnostics, set
`NULL_FG_PRESENT_LOG=false` to keep periodic summaries with less log overhead.

Settings IPC is protocol 14; install and reboot before opening the game. The
ARM64 Release library was compiled and the packaged ELF/payload hashes were
inspected. No app/device tests, `adb` or `su` were run. Visual improvement and
platform feedback support on the reported device are still unverified. The
previous delivered ZIP is backed up at `/sdcard/root-game-turbo-v39-backup.zip`.

## Version 38: optional NullFG frame blending

NullFG can now generate its x2 midpoint with a 50/50 blend of the two adjacent
captured native frames. Enable it in `/sdcard/settings.prop`:

```properties
null_fg=true
NULL_FG_FRAME_BLENDING=true
FPS_LIMIT=60
```

`NULL_FG_FRAME_BLENDING=false` is the default and selects the existing
bidirectional motion algorithm. The flag alone does not enable NullFG, and it
has no effect on LSFG or legacy generation. The same key is supported in an
application profile, where it overrides the global value. The profile must
still be enabled. Restart the application after changing the setting.

Blending is itself a way to create an intermediate frame; it does not need a
second frame generator. In this implementation it uses NullFG's existing target
controller, adjacent-pair captures, x2 limit, extra presentation, successful
submission counters and native regression guards. A native rate already near
the effective target still produces no generated frames. Only the requested
midpoint is blended; captured native frames are restored and presented intact
before any independently selected postprocessing.

Both eligible GLES and Vulkan paths use the new blend shader. Blend mode skips
flow images, motion estimation and history mipmap allocation/generation. This
reduces that part of the work, but capture, full-resolution resolve, extra swap
and display backpressure still have costs. It is not motion-compensated
interpolation: fast movement can show overlapping images or trails. It does not
guarantee doubled native FPS or improved displayed smoothness. Motion Blur and
the submission overlay can remain enabled; they run after the generated/native
image is selected and are never fed back into NullFG captures.

Logs include `[NullFG] frameBlending=1 method=blend`, and the EGL/Vulkan ready
and first-midpoint messages include `method=blend`. Setting the flag false
restores `method=motion`. With blending enabled, zero motion-estimation time is
expected and does not mean the blend shader was bypassed.

Settings IPC is protocol 13 because the flag extends its payload. Install and
reboot before opening the game. ARM64 Release and the GLES/Vulkan shader variants
were compiled; library architecture, package payloads and SHA256 sidecars were
inspected. No app/device tests, `adb` or `su` were run. The previous delivery is
saved at `/sdcard/root-game-turbo-v37-backup.zip`.

## Version 37: sparse deficit capture and Motion Blur diagnostics

The supplied v36 Minecraft log confirms the effective target is 60, Motion Blur
strength is 1 and its resolve shader is enqueued on the game surface. It also
shows repeated startup warmups following short source gaps, then a trial with a
57.6 native baseline, zero generated submissions and a 31.3 native rate when the
regression guard stops it. The log cannot prove visible blur or complete GPU cost.

The controller previously restarted its two-second startup warmup on every
250 ms source gap. Startup warmup now runs once per surface state. Gaps longer
than two seconds restart native measurement without another startup warmup;
shorter gaps still invalidate interpolation history when needed. This allows a
sustained deficit with intermittent stalls to reach measurement.

Previously even a two-to-three-frame-per-second deficit caused generator
capture and mipmap work on every native frame while fractional credit
accumulated. The controller now starts capture only when a generated submission
is due or due on the following native call. That following call can interpolate
the adjacent captured pair; intervening native frames bypass generator work.
The same target policy applies to Vulkan and GLES. Successful generation still
debits credit; failed attempts never count as generated frames. Positive-target
LSFG/legacy paths also use sparse capture; their uncapped policies are retained.

One-time CPU resource initialization now restarts the trial timing window after
setup. Subsequent capture, GPU work, swap backpressure and native regression
remain subject to the guards. Small-deficit output evaluation allows enough time
for roughly two expected generated submissions, within a 0.5-to-2-second window;
severe native regression is still checked after 250 ms. The original native-only
baseline and at-most-x2 NullFG policy are retained. At native 60 with target 60,
no generated frames is the intended result. Native performance cannot be
guaranteed during a trial, and an unprofitable generator can still be bypassed.

Motion Blur now compares RGB patches across a larger nine-point footprint,
checks coarse diagonal candidates, uses relative matching improvement for
confidence, and interpolates velocity using valid-confidence weights. This
avoids averaging valid motion with zero-confidence vectors, and relaxes the
second local-change mask that could suppress otherwise useful motion. A
nine-tap current-frame resolve reaches up to one estimated displacement on each
side at strength 1. This is a stronger screen effect with additional GPU cost;
its visual quality on the reported device is still unverified. No previous-frame
colors are accumulated, and no engine motion/depth buffers are available.

Use `/sdcard/settings.prop` for the global controls:

```properties
null_fg=true
FPS_LIMIT=60
FPS_OVERLAY=true
MOTION_BLUR=true
MOTION_BLUR_STRENGTH=1.0
MOTION_BLUR_DEBUG=false
```

The enabled application profile is still required. Values in that profile take
precedence over global values with the same key. A lower positive `SCREEN_FPS`
also takes precedence when computing the effective FPS target. Restart the app
after changes. If the effect is still invisible, temporarily set
`MOTION_BLUR_DEBUG=true`: after two consecutive frames, the left half shows a
colored motion map, a white divider separates it from the normal blur on the
right. Red/green encode direction and blue confidence; neutral yellow means
zero/invalid motion. This explicitly replaces the left-half image for diagnosis;
it is not the blur effect or a performance improvement. Turn it off afterwards.
For a blur-only comparison, set `null_fg=false` and `FRAMEGEN_BACKEND=off`.

Settings IPC is protocol 12 because the diagnostic flag extends the settings
payload. Install and reboot before opening the game. The ARM64 Release library
and GLES/Vulkan shaders were compiled; package hashes and architecture were
inspected. No app/device tests, `adb` or `su` were run. Submission counters do not
prove distinct displayed frames or improved smoothness. The previous delivery
is preserved at `/sdcard/root-game-turbo-v36-backup.zip`.

## Version 36: NullFG requires a target and protects native output

The supplied v35 log shows `FPS_LIMIT=0`, `screenFields=0x8`, `reportedHz=0`
and `cap=0.0`. Only `SCREEN_MODES` was configured. In v35 that combination
bypassed the target controller and NullFG unconditionally requested a midpoint
for every native frame without its native regression guard. The log then shows
about 30 native and 30 generated submissions per second. Extra swap calls,
GPU/context work and display backpressure can consume native rendering time;
the CPU enqueue averages in that log do not measure the complete GPU/display
cost or prove which bottleneck dominated.

In v36 NullFG requires a positive effective `FPS_LIMIT` or `SCREEN_FPS` target.
No target means no generator capture, extra Vulkan image acquisition or
generated presentation. Vulkan retains the app's original image count in that
case; independently selected blur/HUD may still add their own transfer usage
and processing. `SCREEN_MODES` alone never configures an output target.
The original LSFG/legacy algorithms remain available, including their uncapped
policy when no target is configured.

For the reported Minecraft comparison, put these values in its enabled profile
`/data/data/com.yassernull.rootgameturbo/files/config/com.mojang.minecraftpe`
so a conflicting profile value cannot override global defaults:

```properties
ENABLED=true
null_fg=true
FPS_LIMIT=60
FPS_OVERLAY=true
MOTION_BLUR=false
```

A lower positive `SCREEN_FPS` still wins. Restart the app after editing. The
controller waits two seconds, measures native-only output and requires two
consecutive half-second deficit windows before a generation trial. Native output
already near 60 bypasses generator capture/compute/extra presentation. A native
baseline near 50 toward 60 requests about 10 extras per second, with x2 still
allowing at most one extra per native. The budget stays tied to the original
native-only baseline: it never increases requests to compensate for a native
rate drop caused during the generation trial. Further native drops trigger a
cooldown and fresh native-only measurement. Severe drops also block repeated
trials around the same source rate until conditions change or the surface is
recreated, avoiding periodic 60-to-30 trials under unchanged conditions.

The native software limiter now keeps a stable deadline rather than scheduling
its next deadline one full interval after every late wake. It wakes up to 1/32
of an interval early (at most 1 ms) to avoid a tiny software delay pushing an
already paced app past its presentation opportunity. It does not change the
app's EGL swap interval or Vulkan presentation mode, and generated frames still
do not consume the native software timer. This is an approximate pacing cap;
brief early or recovery submissions can occur.

The supplied log contains `[MotionBlur.EGL] active strength=0.25` on the game
surface after the earlier bypass on another surface. That proves shader work
was enqueued, not its perceived blur strength or visual quality. The blur can
remain subtle with small estimated motion or conservative confidence rejection.
It also has separate GPU/copy overhead. First compare native-priority generation
with blur disabled as above; then compare blur alone with `null_fg=false`,
`FRAMEGEN_BACKEND=off`, `MOTION_BLUR=true` and optionally strength `0.6`. The
algorithm is unchanged in this build. Surface bypass/active logs now include
surface/context identifiers to make multiple surfaces distinguishable.

`[FrameGenTarget] bypass reason=missing_target` explains inactive generation.
`target already reached`, `observing deficit`, `fill trial`, `native_rate_regressed`
and `native-only hold` describe controller decisions. Submission counts do not
measure distinct frames displayed. This build still cannot guarantee unchanged
native performance or evenly spaced interpolation on every EGL/Vulkan driver.

Settings IPC remains protocol 11. Install, reboot and restart the app. The
previous archive is `/sdcard/root-game-turbo-v35-backup.zip`. ARM64 Release was
compiled and its ZIP/ELF inspected without launching apps, executing the module,
running tests, adb or su. Device smoothness and native rate preservation require
a new comparison log from the target device.

## Directional Motion Blur (introduced in version 35)

Add these settings to `/sdcard/settings.prop` or an enabled per-app profile:

```properties
MOTION_BLUR=true
MOTION_BLUR_STRENGTH=0.25
```

`MOTION_BLUR` defaults to false. Strength is a finite decimal from 0 through 1;
0 bypasses the effect, and 1 uses the full estimated motion span. Invalid values
retain the previous valid/default value. Package values override global values.
Install the current ZIP, reboot (settings IPC is protocol 11), then restart the
selected app. The previous archive is `/sdcard/root-game-turbo-v34-backup.zip`.

The effect is independent of frame generation and requires no DLL. It works
on eligible Vulkan and OpenGL ES presentation paths, including native-only
frames during generator probes or cooldowns. It can also process generated
frames. To compare the blur alone, additionally use `null_fg=false` and
`FRAMEGEN_BACKEND=off`; those settings are optional and are not forced by blur.
No FPS limit, resolution, swap interval or presentation mode is forced by blur.

A shared GPU shader estimates image motion on a 16-pixel grid, then applies a
centered seven-tap directional filter to the current raw frame. The previous
raw frame guides motion only: blurred output is never fed back into history,
and colors are not blended with old frames. Confidence and local change gates
reduce blur in static regions or where matching is unreliable. This is an
image-based estimate without engine motion vectors or depth; moving interfaces,
occlusion, repeated textures, large motion and scene changes can still produce
incorrect blur. The module submission overlay is drawn afterward and remains
sharp. All raw frame-generation captures occur before the effect.

The first frame, a pause exceeding 250 ms and a surface/context/size change
warm up fresh history without blur. GLES uses a private GLES3 context and GPU
fences, preserving application context bindings and error state. Vulkan uses
separate immutable ping-pong descriptor sets and commits its history only after
a successful queue submission. When multiple frames are generated, blur history
advances in presentation order: generated phases, then the native frame. Native
postprocessing skips a busy command without waiting on the CPU. Unsupported
surfaces or resource/shader setup failures bypass the effect; GLES draw errors
attempt to restore the raw captured image. Allocation and processing costs remain.

Supported surfaces are ordinary unprotected SDR RGB(A)8888 GLES windows with a
GLES3-capable window+pbuffer config and EGL fence/wait extensions, or single-layer
RGBA/BGRA8888 SDR Vulkan swapchains with the required transfer, sampled-image and
RGBA8 storage support on a tracked graphics/compute queue. Vulkan present and
swapchain extension chains, multiple-swapchain presents, HDR/protected surfaces,
and extents above 8,388,608 pixels are bypassed. This does not cover every game.

GLES adds two full-size RGBA8 raw textures plus a small motion texture; Vulkan
adds those and a full-size output texture (roughly 8 and 12 bytes per pixel,
respectively, before alignment and existing generator resources). The effect
adds image copies, GPU work and context/presentation overhead. It may lower FPS;
it changes motion appearance and never increases native/generated counters.
Visual quality and GPU performance have not been measured here.

Logs use `RTX_SPOOF_ZN`. `[MotionBlur] selected` confirms configuration only;
`[MotionBlur.EGL] active` or `[MotionBlur.Vulkan] active` confirms that the effect
was enqueued after warmup. A setup/capture/surface bypass warning explains why
it did not activate. Disable with `MOTION_BLUR=false` and restart the app.
ARM64 Release and both shader targets were compiled; no apps, module execution,
adb, su or runtime tests were used here.

## Native-first generation toward an FPS target (introduced in version 34)

`FPS_LIMIT` selects both the maximum native presentation rate and the desired
native-plus-generated submission rate. A lower positive `SCREEN_FPS` still takes
precedence. For example, use the following global settings or enabled package
profile and restart the app:

```properties
null_fg=true
FPS_LIMIT=60
FPS_OVERLAY=true
```

With a positive effective FPS target, all generators first measure native-only
output after a two-second startup warmup, then require two half-second deficit
windows with at least four successful native frames each. If native
output is at the target (with a small measurement tolerance), no frame capture,
motion estimation or extra presentation is performed. A persistent deficit
starts a guarded generation trial. A fractional budget requests only the missing
output: approximately 50 native toward 60 requests 10 extra submissions per
second; it does not request a midpoint after every native frame. Successful
generated submissions spend budget, and skipped attempts cannot accumulate an
unbounded backlog. The multiplier remains the maximum per-native batch size.
NullFG x2 can add at most one midpoint per native frame; it cannot turn 20
native into 60 by itself.

The native rate measured before generation is retained as a reference. During
active generation, the request budget stays tied to that native-only baseline
while the controller checks for native regressions and net output gain. A
regression beyond roughly 5% plus one FPS of sampling tolerance, or no useful
output gain, returns to native-only output for three seconds before remeasuring.
A separate early check catches drops beyond roughly 20% plus one FPS. Severe
regressions suppress trials near the rejected baseline until the native source
rate changes by over 10% (with a two-FPS tolerance) or the surface is restarted. Active generation refreshes its native-only baseline after ten
seconds. Pauses and history gaps also reset measurement. Transient GPU/WSI skips,
source changes and warmup can keep actual output below the target.

Generated presents no longer call the native FPS limiter or advance its timer.
This removes the former explicit 60-slot division into 30 native and 30 generated
frames. The native limiter still waits when the app itself exceeds the effective
cap. The FPS target is enforced by admission budgeting for generated frames,
not by putting the render thread to sleep for each extra frame; brief submission
bursts can occur. With no positive FPS_LIMIT or SCREEN_FPS, NullFG bypasses
generation. LSFG/legacy retain their existing uncapped multiplier/adaptive policy.

This is still synchronous image interpolation. GPU work and presentation calls
can delay rendering, and the controller responds after a measurement window;
it does not make extra frames free, guarantee unchanged native FPS or guarantee
uniform display timing. A game already delivering 60 to a 60 Hz display has no
missing display updates for this policy to fill. Raising submission counters
alone is not proof of improved visible smoothness. No driver swap interval or
presentation mode is forced by this change.

`[FrameGenTarget] target already reached` confirms generation was skipped.
`fill trial` and `filling` report the baseline, target and successful output.
`native_rate_regressed` or `no_output_gain` explains a return to native-only
output. Logs use `RTX_SPOOF_ZN` for Vulkan and GLES, LSFG and NullFG alike.
The settings format remains protocol 11. The v33 archive is retained as
`/sdcard/root-game-turbo-v33-backup.zip`. ARM64 Release was compiled without
launching apps, running tests or executing the module here.

### Renderer submission overlay retained from version 33

Set `FPS_OVERLAY=true` in `/sdcard/settings.prop` or an enabled app profile.
Restart the app after changes. The flag is false by default; a per-app value
can override the global flag. Settings IPC is protocol 11: reboot after
installing this build. The previous ZIP is retained as
`/sdcard/root-game-turbo-v32-backup.zip`.

A small opaque panel at the top left of the render surface shows `SUBMIT/S`,
`TOTAL`, `NATIVE` and `GENERATED`. Rates are measured over half-second windows
from successful presentation calls, with a dash during warmup or after a pause.
`TOTAL` includes actual generated submissions, including partially completed
batches; it is never calculated by multiplying the game's FPS by a setting.
These are submitted frames per second, not a measurement of display scanout.
MAILBOX replacement and display refresh limits still apply. The game's own
counter and simulation clocks remain unchanged.

The overlay is drawn through the intercepted render APIs for both Vulkan and
OpenGL ES, independently of the selected generator. It also draws native-only
output while generation is off, unsupported or in an adaptive probe/cooldown,
provided the surface itself is eligible for the overlay. No Android overlay
window, Java view, game-specific symbols or APK modifications are used.

Vulkan uses a small host-coherent bitmap upload into RGBA/BGRA8888 SDR swapchain
images with transfer-destination usage. Generation-off mode retains the app's
image count and presentation mode; the overlay adds only transfer-destination
usage. It requires the tracked ordinary graphics/compute queue family and
single-swapchain, extension-free presentation. A separate native command/fence
and staging buffer keep native-only HUD updates independent of pending
frame-generation GPU work; a busy overlay command is skipped without a CPU wait.
HDR, protected/shared surfaces, unsupported formats or unavailable hooks bypass
it. Presentation semaphores are tracked per image and retired with the surface.

GLES uses the existing independent GLES 3 presentation context and a tiny bitmap
texture. EGL GPU fences order the app/private contexts; app GL bindings are not
changed. The window must use an unprotected GLES 3-capable RGB(A)8888
window+pbuffer config with EGL fence/wait support; the app can use GLES 2.
Buffer age is reported as zero and partial damage is expanded so the app
repaints the whole window. A native-only overlay requires no DLL, AHardwareBuffer
or separate Vulkan device. Native images are captured before overlay drawing,
so the counter is excluded from the generator's motion analysis and histories.

Bitmap rasterization and uploads refresh only when the half-second sample
changes. The panel is drawn on native and generated output and can add overhead;
no performance claim or runtime validation is made. `[FPSOverlay.EGL] drawing`
or `[FPSOverlay.Vulkan] drawing` identifies the active path under `RTX_SPOOF_ZN`.
This build was compiled and packaged without launching apps or running the module.

### NullFG x2 retained from version 32

Add `null_fg=true` to `/sdcard/settings.prop` or an enabled per-app profile.
This selects the new independent x2 backend ahead of `FRAMEGEN_BACKEND` and
`FRAMEGEN_LEVEL`, including when those select `off` or `x1`. It does not read
the DLL. `null_fg=false` returns to the existing LSFG/legacy configuration;
both earlier backends remain available. New installations default to false.
The settings IPC is protocol 11: reboot after installing, then reopen the app.
Each selected package still needs its controller profile with `ENABLED=true`.

NullFG is an image-based bidirectional block matcher with a five-level search,
quarter-pixel vector encoding, filtered quarter-size analysis and an 8-pixel
flow grid. A midpoint resolve uses forward/backward consistency and warped
colour disagreement to reject unreliable motion and retain current-frame
pixels. It retains full-size native histories and midpoint output. Static
patches have an early exit; motion and resolve shaders share the same source
between the Vulkan and GLES implementations. This is an experimental new
algorithm, with no device measurements or claim of LSFG-equivalent quality.

The Vulkan path reuses the app's graphics/compute queue and presentation path.
It records two compute dispatches per generated pair, plus GPU capture, two
small mip blits and output transfer. It retains the app's presentation mode.
The GLES path runs directly in a private GLES 3 context: two flow draws and a
full-size midpoint draw, followed by the captured native image. EGL GPU fences
order the app/private contexts without native fence-FD transport. It creates
no AHardwareBuffers or separate Vulkan device. Neither path reads images back
to the CPU or adds a per-frame GPU-idle wait. Context restoration and error
preservation reuse the EGL bridge lifecycle.

In uncapped mode there is no source-FPS admission limit or adaptive performance
cooldown for NullFG. A positive effective FPS target now uses the native-first
deficit controller described above. The first frame initializes history; later pairs attempt a midpoint
before the newer native frame. A source gap over the history limit resets
history. Vulkan skips safely when its GPU batch is still pending or an extra
swapchain image cannot be acquired without waiting; acquisition failure keeps
capturing available native frames. Unsupported formats, protected surfaces,
extended/multiple-swapchain presents and incomplete hooks retain native output.
GLES requires a GLES 3-capable RGB(A)8888 window+pbuffer EGLConfig and fence/wait
extensions; the app itself can use GLES 2. EGL buffer-age/full-damage handling
requires the app to repaint the whole window. SDR paths up to 8,388,608 pixels
are supported subject to actual allocation/format limits.

`[NullFG] selected x2` confirms configuration. `[NullFG.Vulkan] ready` or
`[NullFG.EGL] ready` confirms setup; `first midpoint submitted` confirms the
first successful generated presentation. Periodic logs are always enabled for
this experiment and distinguish native/generated/total submissions and skips.
Vulkan reports GPU timing when supported. GLES timings measure CPU enqueue
calls, not asynchronous GPU duration. The optional module overlay is separate
from the app's own FPS counter.
An app counter measuring its render loop will continue to count native frames;
it cannot automatically include frames generated after rendering.

For an uncapped experiment, use `FPS_LIMIT=0` and `SCREEN_FPS=Default` in the
package profile, and leave the app's swap interval/presentation policy as
configured by the app. With a positive screen/FPS target, native pacing is capped and generated
output is admitted only for the measured deficit. Frame interpolation adds work and latency; faster submissions and more
displayed frames are not guaranteed, and MAILBOX can replace queued midpoints.
The desired x2 is a target, not an unconditional multiplier in every situation.
No app/module/GPU execution was performed here; shader compilation, ARM64
Release build and static artifact inspection are the available evidence.
The version 31 ZIP is also retained as `/sdcard/root-game-turbo-v31-backup.zip`.

### GLES/EGL LSFG bridge retained from version 31

The LSFG backend now intercepts EGL window swaps from selected GLES applications.
It exports an Android native fence from the app context, switches to an independent
GLES 3 context, and captures the window backbuffer into an AHardwareBuffer.
A private Vulkan compute device imports the shared buffers and runs the same
LSFG graph used by the direct Vulkan backend. Generated images return through
AHardwareBuffer and native-fence synchronization for EGL presentation, followed
by the captured native image. The original app context and draw/read surfaces
are restored. There is no CPU image readback or sharing of app GL objects.

Requirements are real Vulkan 1.1+, Android hardware-buffer imports, foreign queue
ownership, import/export of SYNC_FD semaphores, LSFG shader features, and EGLImage,
native-fence and GPU-wait EGL extensions. The window must be unprotected SDR
RGB(A)8888, 64 pixels or larger per dimension, and at most 8,388,608 pixels.
Its EGLConfig must permit both windows and pbuffers and creation of a GLES 3
context. GLES 2 app contexts may qualify through that private GLES 3 context;
configurations without it, HDR and unsupported capture formats fall back to
native swaps. Device/resource/capture failures disable generation for that
surface. The original rendering resolution is retained unless separately set.

EGL buffer age is reported as zero and partial-update damage is expanded to the
full window while this path is requested. Apps must repaint the full frame;
this can cost performance even during an adaptive native-only probe. Each extra
image requires an EGL swap and GPU synchronization, so xN does not guarantee a
frame-rate increase. MAILBOX replacement and panel refresh still limit what is
visible. Adaptive policy and configured output caps remain enabled.

Use the existing LSFG settings below; there is no new EGL-specific switch.
`[LSFG.EGL] bridge ready` confirms resource setup, while
`[LSFG.EGL] first generated frame submitted` confirms the first generated swap.
For periodic submission rates, enable `LSFG_LOG_STATS=true`; no overlay is added.
`SCREEN_FPS=90` selects a native cap and total generation target of 90 even
when `FPS_LIMIT=0`. Set `SCREEN_FPS=Default` in the matching package profile to remove
that screen cap. Reboot after installing and reopen the app.

The release was built for ARM64 and its ELF/ZIP inspected. No target app, GPU
pipeline or module was executed here, so GLES compatibility, image quality and
performance need device validation. Version 30 is retained at
`/sdcard/root-game-turbo-v30-backup.zip`. Version 31 used protocol 8; version 32 uses protocol 9.

### DLL access retained from version 30

Version 30 addresses the v29 loader's generic `DLL is not readable` failure.
`[LSFGFile]` reports each failed open/stat with the attempted path, errno,
Android user and effective UID. This distinguishes missing files, denied access,
symlinks and invalid files without assuming a permission problem from one line.
The loader tries the configured path plus matching `/data/media/<user>`,
`/storage/emulated/<user>` and mount-namespace aliases for shared-storage paths.
It still requires a regular, non-symlink DLL of 128 bytes through 32 MiB.

For the default `LSFG_DLL_PATH=/sdcard/lossless.dll`, it can also read
`/data/adb/modules/zygisk-next-module-test/lossless.dll`. The Magisk installer
copies your DLL from the target device's shared storage into that module path,
with owner root and mode 0600. If shared storage is unavailable during an
upgrade, an existing module copy is preserved. The boot service retries staging
after boot completion. Copies are bounded, check the PE `MZ` prefix, and replace
the previous copy atomically; complete resource validation still happens in the
native loader. Custom configured DLL paths are not silently replaced by this
default module copy.

The file must exist on the device installing the module. The DLL in this
development workspace is not included in the ZIP and is not transferred to a
separate test device automatically. Keep your own DLL at `/sdcard/lossless.dll`
on that device before installing, or set `LSFG_DLL_PATH` to its actual absolute
path. The installation log reports `Staged your LSFG DLL from ...` on success.
Reboot after installing and reopen the app. Version 30 used protocol 8; version 32 uses protocol 9.
The previous v29 ZIP is saved at `/sdcard/root-game-turbo-v29-backup.zip`.

### Direct LSFG retained from version 29

This build adapts the MIT backend from [LSFG-Android](https://github.com/FrankBarretta/LSFG-Android)
and [lsfg-vk-android](https://github.com/FrankBarretta/lsfg-vk-android), revision
`3e89e5439a98f55d5acb003d20039426ab24e69c`. It records the original LSFG 3.1 /
3.1P Mipmaps, Alpha, Beta, Gamma, Delta and Generate stages into the selected
application's Vulkan device and presentation queue. It does not copy the Android
application UI or its differently licensed application source.

The root companion reads your own `lossless.dll` as data, extracts its shader
resources and translates DXBC to SPIR-V when necessary. The Windows DLL is never
executed. The DLL and extracted shaders are not included in the module ZIP.
The preserved DXBC compiler is based on DXVK 2.6.2; sources, revisions, local
adaptations and licenses are recorded in `native/third_party/{lsfg,dxbc}` and
shipped under `licenses/`.

Put these values in `/sdcard/settings.prop`, or override them in an enabled
per-package controller profile:

```properties
enabled=1
framegen_level=x2
fps_limit=0
FRAMEGEN_BACKEND=lsfg
LSFG_DLL_PATH=/sdcard/lossless.dll
LSFG_FLOW_SCALE=0.5
LSFG_PERFORMANCE=true
LSFG_FP16=false
LSFG_HDR=false
LSFG_ADAPTIVE=true
LSFG_LOG_STATS=false
LSFG_MEMORY_MIB=256
```

| Setting | Values | Meaning |
| --- | --- | --- |
| `FRAMEGEN_BACKEND` | `lsfg`, `legacy`, `off` | Select LSFG, the earlier custom block-motion implementation, or native presentation. |
| `LSFG_DLL_PATH` | Absolute path, up to 511 bytes | Your DLL containing the LSFG 3.1 shader resources. The companion can use `/data/media/<user>/...` for an unreadable `/sdcard/...` path. |
| `framegen_level` | `x1`..`x16` | Up to N-1 interpolated images per native pair; x1 disables generation. |
| `LSFG_FLOW_SCALE` | `0.25`..`1.0` | Motion-analysis resolution relative to native dimensions; smaller is cheaper. Input histories and generated output remain native size. |
| `LSFG_PERFORMANCE` | Boolean | Select the original 3.1P performance chain instead of the 3.1 quality chain. |
| `LSFG_FP16` | Boolean | Request the DLL's complete precompiled FP16 set. If absent, log and select FP32; real GPU feature checks still apply. The current DXBC-only DLL uses FP32. |
| `LSFG_HDR` | Boolean | Use HDR constants and RGBA16F output for an actual floating-point or 10-bit HDR swapchain. Leave false for ordinary SDR; this does not turn SDR into HDR. |
| `LSFG_ADAPTIVE` | Boolean | Compare submission throughput with a native baseline and temporarily bypass generation when it does not help. False keeps trying eligible frames without that performance policy. |
| `LSFG_LOG_STATS` | Boolean | Optional submission/timing logs and GPU timestamp queries; false by default. No FPS counter or overlay is created. |
| `LSFG_MEMORY_MIB` | Integer `64`..`1024` | Allocation budget for private native histories, generated image, LSFG intermediate images and uniform buffers. Driver metadata and swapchain allocations are additional. |

Global settings do not select applications. The matching package file under
`/data/data/com.yassernull.rootgameturbo/files/config/` must still contain
`ENABLED=true`. Existing CPU, GPU, screen, property and Settings rules are retained.
Settings are read at app startup; force-stop and reopen after changing them.
The cold DLL translation may delay the first app launch; the companion caches
the translated set in memory by DLL path, size, modification time and precision.
IPC permits up to 30 seconds per stalled I/O operation for cold preparation.

Direct Vulkan integration avoids MediaProjection, overlay composition, AHB transport,
CPU readback and a second Vulkan device. The GLES bridge uses AHB transport and
a private Vulkan device but still avoids CPU image readback. Shared motion preparation runs once
per native pair. One generated image is reused sequentially, and partial batches
retime the original phase uniforms to the number of images actually acquired.
The temporal feature history uses a monotonic three-frame cycle, with a warm-up
after gaps. No per-frame DeviceWaitIdle or mandatory CPU fence wait is added.
These changes reduce particular sources of work; a speed increase has not been
measured and is not guaranteed, especially when native rendering is already fast.

LSFG requires a real Vulkan 1.1+ graphics/compute queue, the shader-required
features and compatible images. The module copies recognized feature-chain
nodes and enables only features reported by the real device; it never changes
caller-owned structures or fabricates GPU support. Unsupported feature chains,
swapchain extensions/flags, formats, protected paths, multi-swapchain presents,
missing DLL resources and resource/pipeline failures retain native presentation.
A failed enhanced device creation retries the original configuration. Present
mode stays unchanged. Extra image acquisition and GPU completion polling are
nonblocking; insufficient images can reduce the effective multiplier.
GLES applications use the experimental EGL bridge described above when eligible;
other EGL surfaces keep native presentation and the configured frame cap.

`[LSFG] extracted 48 shaders` confirms DLL preparation in the companion.
`[LSFG] direct Vulkan pipeline ready` confirms GPU resource/pipeline setup,
not visible generated frames. For submission diagnostics, enable
`LSFG_LOG_STATS=true` and inspect `[FrameGen] submitted` / `[FrameGenPerf]` under
`RTX_SPOOF_ZN`. Submission rates are not displayed FPS; MAILBOX may replace
queued images, and the physical panel still limits visible refresh.
No app/module runtime or visual tests were run in this environment.

To roll back, set `FRAMEGEN_BACKEND=legacy`, or use `off` / `framegen_level=x1`
for native presentation while keeping other module features. A copy of the
previous ZIP is at `/sdcard/root-game-turbo-v28-backup.zip`.

### Property and Settings overrides retained from version 28

Vulkan feature and extension queries use the real driver reports. The settings
IPC format introduced here was protocol 8; version 32 uses protocol 9. Reboot so the module
and companion load the same build.

Add rules to `/sdcard/settings.prop` using this syntax:

```properties
prop>ro.soc.model=SM8650
settings.system>wifi_on=0
settings.global>wifi_on=0
settings.secure>example_key=example_value
```

The prefix selects either system properties or one exact Android Settings
namespace. The text after `>` is the case-sensitive name; the first `=` after it
starts the value. Prefixes are case-insensitive. Whitespace around the prefix,
name and value is trimmed; matching single/double quotes preserve whitespace
inside the value. Empty values are supported. Additional `=` and `#` characters
belong to the value; put comments on separate lines for these rules.

Rules apply only inside applications selected by an enabled package profile.
The global master enable still applies. The same syntax is accepted in a
package profile, where it overrides the global rule for the same namespace and
name. The last valid duplicate wins. There are at most 64 distinct rules across
all four spaces per process. Names allow ASCII letters, digits, `.`, `_`, `-`
(and `:` for Settings), up to 127 bytes. Property values are limited to 91 bytes;
Settings values to 1024 bytes. The existing 8 KiB limit per configuration file
also applies. Values are transferred as bytes and decoded as UTF-8 by Java.
Invalid rules are logged and skipped. Remove a rule and reopen the app to use
the real value again. An omitted name always keeps its original read behavior.

Dobby hooks `__system_property_get`, `__system_property_read` and
`__system_property_read_callback`. Java hooks cover the string-key
SystemProperties get/getInt/getLong/getBoolean methods, including defaults and
empty-string behavior. Explicit property overrides also update corresponding
Build string fields for model, manufacturer, brand, device, product, board,
hardware, bootloader, build identity strings, SOC_MODEL and SOC_MANUFACTURER
where those fields exist. Build numeric/ABI fields and other already cached app
values are not rewritten. Missing native properties can be returned by the
name-based get API; native find/enumeration APIs still describe real properties.

Settings.System, Settings.Global and Settings.Secure hooks cover string,
int, long and float getters, including available ForUser overloads. Numeric
getters retain default-value or SettingNotFoundException behavior for invalid
configured numeric text. Each namespace is separate: a global read requires a
`settings.global>` rule even if a rule with the same name exists under system.
The standard Android APIs can forward legacy names to another namespace, so
configure the namespace that the app actually reads. Direct provider queries,
separately executed `getprop`/`settings` binaries and other processes are outside
these hooks. Reads report the configured values; no property setter, Settings
write, system database change or Wi-Fi state change is performed.

`[Overrides]` logs the loaded counts and installed Java hooks.
`[PropSpoof]` / `[PropSpoof.Java]` and `[SettingsSpoof.system]`,
`[SettingsSpoof.global]`, `[SettingsSpoof.secure]` log first use by key under
`RTX_SPOOF_ZN`. Java setup uses the same trusted embedded DEX/LSPlant runtime as
the screen hooks and is installed even when no screen fields or cap are set.
No app/module runtime tests were run here.

### Custom cpuinfo retained from version 27

Set this in `/sdcard/settings.prop` to enable custom CPU information for apps
that have an enabled Root Game Turbo package profile:

```properties
CPU_FILE=true
```

Create `/sdcard/cpuinfo` with the exact contents you want those apps to read.
No sample CPU data is generated automatically. The companion reads the file
before app specialization, with `/data/media/<user>/cpuinfo` as its storage
fallback, and sends its bytes to the target process. The file must be a regular
file, not a symlink, and at most 256 KiB. Its bytes are preserved, including an
empty file. Missing/unreadable/oversized files retain the original cpuinfo and
produce a `[CpuFile]` log. The setting defaults to false; a package profile can
also override it. The workspace's global setting is true for this experiment.

Inside the selected process, Dobby hooks read-only `open`, `openat`, their
fortified entry points, and `fopen`. ARM64 Bionic's `open64`, `openat64` and
`fopen64` aliases share the corresponding patched entry points. `/proc/cpuinfo`
and relative `cpuinfo` opened from `/proc` return independent read-only sealed
memory files containing the snapshot. The actual procfs file is not modified.
Ordinary read/stdio/Java file reads can consume the returned descriptor without
needing access to shared storage. Write, truncate, directory and O_PATH requests
pass through. Snapshot allocation/open failures also fall back to the real file.

The log tag remains `RTX_SPOOF_ZN`. `[CpuFile] prepared` records loading and
`[CpuFile] redirected /proc/cpuinfo -> /sdcard/cpuinfo snapshot bytes=...`
confirms that a hooked open returned the replacement. Reopen the app after
changing the setting or the CPU file; each process keeps its startup snapshot.
Direct kernel syscalls, other path spellings, file metadata/readlink identity,
separately executed binaries, sysfs and CPU-related APIs are outside this
redirection. No application or module runtime tests were run here.

### Renderer surface resolution retained from version 24

The supplied Minecraft log confirms SCREEN_RESOLUTION was parsed
(`screenFields=0xb` includes resolution, FPS and modes) and Java hooks were
installed. It ends during setup, before any buffer-size confirmation, so it does
not establish which rendering path the game used or its eventual framebuffer size.
Version 23 only applied native window geometry through the NativeActivity bridge
and Java SurfaceView lifecycle; it had no EGL/native Vulkan surface creation
interception. Version 24 fills this coverage gap and adds actual render-size logs.

The resolution profile is now applied around `eglCreateWindowSurface`, the EGL
platform-window variants, and `vkCreateAndroidSurfaceKHR`. Native windows stay
referenced while their tracked rendering surfaces exist. Later public
ANativeWindow_setBuffersGeometry requests on those windows retain the profile's
size and the caller's pixel format; a rejected resize falls back to the caller's
request. Existing buffer formats are retained when the module reapplies geometry.
SurfaceView.getHolder also requests the fixed size early, before an engine
registers surface callbacks. Pbuffers and engine-owned offscreen framebuffers
are not resized by this path.

Vulkan surface-capability queries use the real window after its geometry request.
Capabilities and swapchain image extents are not falsified or patched. The engine
must choose the reported real surface size for its own framebuffers. Android's
[native window implementation](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/libs/nativewindow/ANativeWindow.cpp)
sets user buffer dimensions, and the
[Vulkan loader](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/vulkan/libvulkan/swapchain.cpp)
queries those defaults and separately configures the engine's chosen swapchain
extent. An engine or private renderer that bypasses these public paths can still
retain another resolution.

For SCREEN_RESOLUTION=100x100, successful size observations look like:

```text
[RenderSize] EGL swap actual=100x100 requested=100x100 matches=1
[RenderSize] Vulkan swapchain actual=100x100 requested=100x100 result=0 matches=1
```

Only the active rendering API's line is expected. EGL dimensions come from
unmodified eglQuerySurface width/height queries after successful presentation;
Vulkan logs the extent accepted at swapchain creation. `matches=0` identifies
an unresolved size mismatch. Hook-installation messages and a successful geometry
request alone do not confirm the final rendering extent. Internal engine render
targets may still differ from the presentation surface.

The release was built and packaged without launching Minecraft or running module
tests, adb or su. Runtime confirmation on the affected device remains pending.

### Screen refresh also caps rendering (version 23)

`SCREEN_FPS=30.0` now enables a 30/s frame cap as well as the existing display
report and refresh preference. Version 22 only reported/requested the refresh
rate and did not feed it into the actual limiter. The effective rendering cap
is the lower positive value of SCREEN_FPS and FPS_LIMIT. Thus FPS_LIMIT=0 plus
SCREEN_FPS=30.0 caps rendering at 30, while FPS_LIMIT=20 plus SCREEN_FPS=30.0 caps
at 20. Decimal refresh rates such as 59.94 retain their fractional value.

The native limiter paces EGL swaps and Vulkan native/generated presentation
calls. Ordinary Android View/Compose scheduling is also capped at
Choreographer.doFrame. An early pulse requests the next VSYNC and preserves
queued callbacks and mFrameScheduled; it does not sleep on the UI thread or
replace frame timestamps. This follows the framework's own
[rescheduling mechanism](https://github.com/aosp-mirror/platform_frameworks_base/blob/android-13.0.0_r1/core/java/android/view/Choreographer.java).
Native frame-generation timing and adaptive thresholds use the same effective
cap. These controls limit work/submissions; they do not add unsupported panel
refresh modes or prove displayed FPS. Device-specific rendering that bypasses
both interception paths remains outside this cap.

`[FrameLimit] configured effective=30.000/s` confirms configuration.
`[FrameLimit] native presentation pacing active` confirms a native path ran.
`[FrameLimitUI] callback pacing active` and periodic `dispatchRate`/
`skippedVsync` reports confirm the UI path ran. UI statistics count callback
dispatch decisions, not physical display frames. Missing framework scheduling
fields or unsupported method signatures skip the UI hook with a warning.
This build was compiled and packaged without runtime app/module testing.

### Per-application screen settings

Optional `SCREEN_*` keys in each application's existing profile configure its
screen queries and surface buffers. Without these keys and with FPS_LIMIT=0,
no Java screen/cadence hooks are initialized. The implementation lives in `native/src/screen`, with Java callback
classes in `java/com/yassernull/rootgameturbo/screen`. The controller application
package is `com.yassernull.rootgameturbo`; embedded helpers use its `.screen`
namespace. It uses bundled LSPlant and
Dobby through the ordinary Magisk Zygisk module; no LSPosed installation is needed.

```properties
ENABLED=true
SCREEN_RESOLUTION=100x100
SCREEN_FPS=120.0
SCREEN_DPI=400
SCREEN_MODES=1080x2400 60.0,1080x2400 90.0,1080x2400 120.0
```

Add these keys to `/data/data/com.yassernull.rootgameturbo/files/config/<package.name>`.
An example is included in [examples/screen-profile.prop](examples/screen-profile.prop);
the controller's actual file must still be named after its target package.
Each screen field accepts `Default` to restore its device behavior independently.
Invalid values retain the previous valid value; settings are applied on app restart.

| Key | Behavior |
| --- | --- |
| `SCREEN_RESOLUTION` | `widthxheight`, each `1..16384`. Changes app-visible display metrics/window bounds and requests real SurfaceView/NativeActivity/EGL/Vulkan window buffers at this size. Java paths follow display rotation; native renderer registration uses the window's current orientation. |
| `SCREEN_FPS` | `Default`, `Max`, or decimal `1..1000` Hz such as `120.0`. `Default` leaves the separate FPS_LIMIT setting in effect. `Max` removes both app-side FPS caps. A numeric value caps native presentation and UI frame dispatch at this rate, or at a lower positive FPS_LIMIT, and sets the total generation target. Extra frames do not consume native pacing slots. Numeric values also override reported refresh and the active advertised mode, set a window preference after Activity resume, and on Android 11+ request this rate on SurfaceView/NativeActivity surfaces. The hardware and system decide the actual panel rate; no unsupported refresh rate is unlocked. |
| `SCREEN_DPI` | Integer `1..2000`. Overrides DisplayMetrics densityDpi, density, scaledDensity (retaining the font-scale ratio), xdpi/ydpi and corresponding DisplayInfo density. WindowMetrics density is covered when that API exists. |
| `SCREEN_MODES` | Up to 16 distinct comma-separated `widthxheight Hz` entries. Replaces app-visible supported modes. The active entry is chosen nearest to SCREEN_FPS or the native refresh rate; an extra active entry is appended if an explicit SCREEN_FPS is absent from the list. Synthetic mode IDs are reports and do not add hardware modes. |

Resolution is a logical/buffer size; mode entries describe advertised physical
sizes and may differ, as with the supplied 100x100 buffer and 1080x2400 modes.
DisplayInfo is copied before modification to preserve the framework's shared
cache. Display and DisplayManager queries target the primary display;
Resources and WindowMetrics overrides apply within the selected app process.
These follow the [Android display API](https://github.com/aosp-mirror/platform_frameworks_base/blob/master/core/java/android/view/Display.java)
and [DisplayManagerGlobal's immutable cache contract](https://github.com/aosp-mirror/platform_frameworks_base/blob/master/core/java/android/hardware/display/DisplayManagerGlobal.java).
Refresh requests use [Surface.setFrameRate](https://developer.android.com/reference/android/view/Surface#setFrameRate(float,int))
and [ANativeWindow_setFrameRate](https://developer.android.com/ndk/reference/group/a-native-window#anativewindow_setframerate).
An app's explicit preferred display-mode ID or later refresh vote may take
precedence over the window preference.

Real buffer resizing covers SurfaceView (including GLSurfaceView), NativeActivity
window callbacks and public EGL/Vulkan window-surface creation. TextureView-backed
windows using those public rendering APIs are also eligible; private/custom
rendering paths and internal offscreen render targets are not guaranteed to resize.
The window itself stays at the system's normal layout size, allowing the buffer
to scale to it. No global `wm`, display-service, `su` or shell commands are used.
Java screen hooks depend on the device's ART/framework implementation; unavailable
methods or rejected four-byte Dobby patches are logged and skipped. A JDK and
Android build-tools are now required for every build to embed the screen DEX.

Logs retain tag `RTX_SPOOF_ZN`. `[Screen] hooked ...` confirms method installation;
`[Screen] first override ...` confirms execution. `[ScreenResolution] SurfaceView
confirmed buffer=100x100` confirms the holder's buffer frame. NativeActivity's
`requestResult=0` confirms the geometry request, not the engine's later Vulkan
swapchain extent. No application/module runtime tests were run in this workspace.
`[ScreenFPS] requestedHz` logs a window/surface refresh hint, not a measured refresh
rate or a measured frame rate.

### Profile loading repair retained from version 20

The release does not link `libandroid.so` as a required dependency. The new
NativeActivity bridge resolves its window/refresh functions dynamically in the
target app when a surface callback needs them. `libandroid` pulls in framework
libraries such as `libandroid_runtime`, which can prevent the same module from
loading in the separate Magisk companion even when it loads in Zygote. This is
a suspected cause of lookup failures across every package, not a diagnosis
confirmed on the affected device. See the [AOSP library dependencies](https://android.googlesource.com/platform/frameworks/base/+/f418bb0275c5234a44d5d138f70b1dfad529be7d/native/android/Android.bp)
and [Magisk companion loader](https://github.com/topjohnwu/Magisk/blob/master/native/src/core/zygisk/entry.cpp).

`[SettingsIPC]` now records connection failures, transfer stages, short reads,
errno, incompatible protocol and invalid replies. `[SettingsCompanion] online
build=28` confirms that this build's handler has started; `[SettingsFile]`
reports unreadable/non-regular/oversized profiles with their path and errno.
Ordinary absent profiles remain quiet and do not enable hooks. Reboot the device
after installing an update so the module and resident companion use the same
library. If lookup still fails, capture these tags under `RTX_SPOOF_ZN` along
with Zygisk's companion loading error. No runtime testing was performed here.

## Per-application profiles

Root Game Turbo reads one file per package from:

```text
/data/data/com.yassernull.rootgameturbo/files/config/<package.name>
```

Files use the package name without a suffix, for example `com.yassernull.test`.
A profile must contain `ENABLED=true` (or `1`) to activate hooks. Missing,
unreadable, disabled or malformed-enable profiles do not activate the module in
that app. There is no longer a built-in `com.yassernull.test` target or an
automatic `rtx` identity. Each process gets its own immutable settings snapshot;
different apps can report different GPU identities simultaneously. Package
selection prefers the actual app data-directory name and falls back to the
process name before `:`, so ordinary secondary processes share their app profile.
For secondary Android users, the controller directory is under
`/data/user/<user>/com.yassernull.rootgameturbo/files/config/`.

The existing Magisk root companion reads the files; target apps do not need
permission to read another application's private directory. The module does
not create, rewrite or change ownership of the controller app's data. Configuration
paths/packages are bounded and validated, and files are read as properties, not
executed. Force-stop and reopen each affected app to apply edits. No app or module
runtime testing was performed in the build workspace.

The supplied profiles are included as [examples/com.yassernull.test](examples/com.yassernull.test)
and [examples/com.cpuid.cpu_z](examples/com.cpuid.cpu_z).

| Profile field | Reported value |
| --- | --- |
| `GPU_NAME` | GLES `GL_RENDERER`, Vulkan `deviceName` |
| `GPU_VENDOR` | GLES `GL_VENDOR`, EGL `EGL_VENDOR` |
| `GPU_TYPE` | Vulkan device type: Integrated GPU, Discrete GPU, Virtual GPU, CPU or Other |
| `VENDOR_ID`, `DEVICE_ID` | Vulkan IDs; bare values are hexadecimal, so `5143` means `0x5143`; optional `0x` is accepted |
| `OPENGL_ES_VERSION` | GLES version string and integer major/minor queries, capped to the current context |
| `VULKAN_VERSION` | Physical-device API version and instance-version queries, capped independently to each actual version |
| `GLSL_VERSION` | GLES shading-language version string, capped to the current context |
| `EGL_VERSION` | EGL version string and successful `eglInitialize` major/minor results, capped to actual EGL |
| `DRIVER_VERSION` | GL version's driver suffix, e.g. `V@512.0`; integer values additionally set Vulkan's numeric `driverVersion` |
| `DRIVER_NAME`, `DRIVER_INFO` | Vulkan standalone driver properties and Vulkan 1.2 aggregate properties |

`DRIVER_VERSION=V@512.0` is a string, not a Vulkan integer. Vulkan's version
encoding is vendor-defined, so this text does not invent a numeric encoding.
Use an integer or `0x`-prefixed integer in the same field to explicitly override
that numeric value. See [VkPhysicalDeviceProperties](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceProperties.html)
and [VkPhysicalDeviceDriverProperties](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceDriverProperties.html).
Version settings report supported versions; they do not install a GPU driver,
unlock unsupported APIs, change shader compilation capabilities or add extensions.
Each omitted or empty identity field preserves its real queried value.
`Default` (case-insensitive) explicitly clears that identity field's override,
including when it follows a previous value for the same key. For example,
`OPENGL_ES_VERSION=Default` preserves real GLES capabilities while GPU name and
vendor overrides stay active. Strings are limited
to 255 bytes. Keys are case-insensitive; booleans accept true/false and 1/0.
Invalid identity values retain the previous valid value or leave the field actual.

Per-app `FPS_LIMIT` and `FRAMEGEN_LEVEL` can override the global defaults below.
`/sdcard/settings.prop` remains the global master enable and default FPS/FG
configuration: global `enabled=0` disables every profile, and a profile cannot
override that master disable. If the global file is missing, its defaults are
enabled, unlimited FPS and x2 generation. An identity-only profile therefore
inherits the selected global generation level; set `FRAMEGEN_LEVEL=x1` in that
profile for GPU identity only. A global file alone does not select any apps.

The display name is **Root Game Turbo**. The historical module ID
`zygisk-next-module-test` is retained for an in-place upgrade, preventing the
previous module from being loaded alongside this replacement. The log tag stays
`RTX_SPOOF_ZN`. The release ZIP is named `Root-Game-Turbo-30-...zip`.

## Global settings and x1..x16 interpolation

The module creates `/sdcard/settings.prop` after boot when shared storage is
available, without overwriting an existing file. The shipped defaults are:

```properties
enabled=1
fps_limit=0
framegen_level=x2
CPU_FILE=false
FRAMEGEN_BACKEND=lsfg
LSFG_DLL_PATH=/sdcard/lossless.dll
LSFG_FLOW_SCALE=0.5
LSFG_PERFORMANCE=true
LSFG_FP16=false
LSFG_HDR=false
LSFG_ADAPTIVE=true
LSFG_LOG_STATS=false
LSFG_MEMORY_MIB=256
```

| Property | Values | Behavior |
| --- | --- | --- |
| `enabled` | `0` or `1` | `0` skips all hooks for the target, including GPU naming and frame limiting |
| `fps_limit` | `0` or integer `1..10000` | Caps native presentation and UI dispatch, and sets the total frame-generation submission target; effective value is the lower positive FPS_LIMIT and SCREEN_FPS. Generation fills the measured deficit without taking native pacing slots. `0` removes the FPS_LIMIT constraint. |
| `framegen_level` | `x1` through `x16` | `x1` disables generation and preserves GPU naming and the selected FPS cap; `xN` requests up to `N-1` interpolated images between native frames |
| `CPU_FILE` | `true` or `false`, `1` or `0` | Replaces read-only libc opens of `/proc/cpuinfo` with a startup snapshot of `/sdcard/cpuinfo` for enabled package profiles; defaults to false |

Force-stop and reopen the affected applications after editing the file. Settings are
loaded once per process before hooks are installed; editing is not a live toggle
for a process already running. The public Magisk Zygisk root companion reads the
file and sends the parsed settings, override rules and any configured cpuinfo snapshot to the
app specialization callback.
It also checks the primary user's `/data/media/0/settings.prop` storage backing
path if `/sdcard` is unavailable in its mount namespace. This avoids relying on
the target app having broad shared-storage access. Missing/unreadable settings
use defaults only for apps with enabled per-package profiles; an invalid enabled
field disables its scope. Other invalid recognized values retain their preceding
valid value or default. Comments, blank lines, CRLF and a UTF-8 BOM are accepted. The reader
limits the file to 8 KiB and never executes its contents. `[Settings]` logs the
package, effective enable/FPS/generation values and active identity-field mask.

The FPS limiter caps Choreographer UI callback dispatch and paces Vulkan
native/generated present calls and EGL swaps, including damage variants when
their hooks are available. SCREEN_FPS participates in this cap. It is a requested
submission cap, not a measurement or guarantee of displayed FPS. Time spent
pacing appears in CPU wall timings. With a cap set, the adaptive trial may
continue when it reaches 98% of that cap, even if there is no gain above the
already capped native baseline. Without a cap, the 2% submission-gain criterion
below still applies. `enabled=0` also disables pacing. The history-gap allowance
expands to at least three paced native-batch intervals when a cap is set, so
intentional low output rates do not constantly invalidate the captured pair.

For `x3..x16`, motion estimation runs once per captured native pair, followed by
interpolation at distinct fractions `1/N .. (N-1)/N`. Each acquired output image
has a presentation semaphore, and each internal acquisition has its own
semaphore/fence slot. Acquired images are drained even if a later acquisition
fails. If only `K` additional images are available, that batch uses fractions
`1/(K+1) .. K/(K+1)` and logs `effective=x(K+1)`. The driver can return fewer
usable images, and the adaptive controller can back off; selecting x16 does not
guarantee sixteen displayed frames per native frame. Higher levels request more
swapchain buffers and add compute, memory, presentation and latency costs.
Original resolution remains unchanged. GPU timing fields `interpolateBatch`
and `outputBatch` sum the stage time across the generated batch per native pair.

The ZIP remains ordinary Magisk Zygisk, with no Zygisk Next API dependency.

`RTX_GPU_NAME_ONLY=ON` keeps resolution, texture LOD, shader rewriting and
geometry reduction disabled. `RTX_FRAME_GENERATION=ON` adds the Vulkan
presentation integration under `native/src/framegen/`, the LSFG adapters under
`native/src/lsfg/`, and the selectable legacy shaders in `native/shaders/`.
Java screen hooks remain available when explicitly configured. Without a screen
resolution setting, the application keeps its original resolution.

### Legacy backend history

The following version-14 through version-17 performance notes concern
`FRAMEGEN_BACKEND=legacy`, not the LSFG shader chain added in version 29.

The version-14 device logs measured roughly 1.4..1.6 ms of GPU stage time,
0.8..1.9 ms for extra image acquisition and 1.3..2.0 ms per present call, called
twice for each generated frame. CPU driver time can include GPU waits, so these
durations must not be added to estimate total frame time. Native submissions
were 119..222/s, below the reported baseline. Version 15 disabled generation
for MAILBOX; the user then reported recovery to about 900 native frames/s.
That release remains in `release/`, with a copy at
`/sdcard/rtx-zygisk-stable.zip`. These reported rates are not display measurements.

Version 17 retains MAILBOX eligibility and `framegenAdaptive=true` but removes
version 16's 60/s source admission limit. Rates such as 30, 100, 500 and 900/s
are eligible for a trial on a supported path. No absolute source-rate check
blocks fast sources. The controller in `native/src/framegen/adaptive.cpp` first
observes native presentation for at least 500 ms and 16 successful submissions,
without creating GPU resources or submitting generator work. The adaptive
controller does not impose a rendering FPS limit; the separate user-configured
limiter does when nonzero. The first eligible frame primes history.

The new acceptance metric is `(native + generated) / baselineNative`, all
measured as successful submission rates. For example, a baseline of 500/s and
a trial of 400 native + 200 generated/s gives a net submission gain of 20%.
These are illustrative numbers, not a device measurement. Version 16's native
slowdown cutoff, CPU budget cutoff and minimum generated-to-native ratio are
removed: a native decrease or partial generation is acceptable if total
submission throughput improves. Actual submission counts are unchanged.

The controller checks provisionally after at least 250 ms and 16 native
submissions, then every two seconds. No generated submissions, or a total gain
below 2%, triggers a three-second cooldown before fresh calibration. This small
margin helps reject marginal results but does not make the comparison immune
to scene changes or timing noise. CPU hook averages are still logged and
exclude initial resource creation, but no longer gate the trial by themselves.
Successful trials continue, with generation-off calibration after ten seconds.
Four consecutive source intervals less than half the measured baseline also
trigger calibration to avoid comparing a newly faster scene with a stale
baseline; the newly measured fast rate remains eligible. A cooldown does not
establish a GPU fault or permanently disable that source rate.

`[FrameGenAdaptive]` reports `sourceAdmission=unlimited`, `active trial`, `early
result`, `trial result` and `cooldown` with the reason. Result logs include
`baselineNative`, `trialNative`, `generatedSubmit`, `totalSubmit` and
`netSubmitGain`. A negative gain produces `reason=no_total_submission_gain`.
`generated=0` during calibration or cooldown is intentional. Admission at any
rate does not promise a gain at every rate, platform, surface or workload;
displayed-frame benefit is still unmeasured.

Unlike version 15's full MAILBOX bypass, this experiment creates eligible swapchains
with transfer usage, extra buffers and `clipped=false` before calibration. Those
settings and tracking remain during native-only phases. The baseline therefore
measures this configured swapchain with generation off, not the unmodified
version-15 swapchain. Resources already allocated during a trial remain until
swapchain destruction; earlier submitted work may still finish after backoff.
Runtime performance and displayed-frame benefit of version 24 remain unverified.

For version-15 behavior, set `framegenAllowMailbox=false` and rebuild. Setting
`framegenAdaptive=false` bypasses the controller and exposes the original
experimental always-on path with its measured overhead. GPU name spoofing
remains enabled in either case. This change protects the rendering path and
reduces unsuccessful work; it does not add independently paced presentation.
Back-to-back midpoint/native MAILBOX requests may still replace each other
before scanout, so a doubled request counter alone is not evidence of a visible
improvement. See the [Khronos presentation mode definitions](https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentModeKHR.html).

GPU identity and version overrides are controlled by the profile fields above.
The historical `RTX_GPU_NAME_ONLY` build option excludes the old LOD/resolution/
shader/geometry features; it does not limit the supported identity profile fields.

The backend captures two consecutive native frames, estimates image motion in
16x16 blocks, and computes motion-warped intermediate images at the selected
fractions. It acquires additional swapchain images and presents the generated
images in fraction order before the original image. This is
an approximate image-based algorithm without engine motion vectors, depth,
occlusion masks or HUD separation. Fast movement, disocclusion, repeated
textures and UI overlays can produce visible interpolation artifacts. It adds
GPU work, image memory and latency; xN is a generation target, not a measured
performance gain. GPU renaming does not supply NVIDIA hardware or DLSS.

Supported path: Vulkan, one unprotected graphics/compute queue, plain device
and present structures, one swapchain with ordinary RGBA8/BGRA8 formats, at
most 8,388,608 pixels, and surface support for transfer source/destination
usage and an extra image. Extended device/present structures and other paths
are bypassed. These historical legacy-backend restrictions do not describe the
version-31 LSFG GLES bridge.

Version 11 raises the previous module-defined 2.5-million-pixel limit, which
rejected even 1080x2400. This was an application budget, not a Vulkan device
limit. The application's resolution and original frames remain unchanged.
`framegenMaxPixels` and `framegenImageMemoryBudget` in `native/src/config.h`
control an 8,388,608-pixel cap and a 128 MiB budget for private image allocations.
Swapchain buffers, pipelines and descriptors have additional memory costs.
The driver still validates formats, extents, usage and allocation success.

Version 14 sets `framegenWorkDivisor=4`: frame histories, motion estimation and
interpolation use one quarter of each native dimension, rounded up. A native
1440x3168 surface therefore uses 360x792 internally: 285,120 work pixels instead
of 4,561,920. The generated frame is upscaled to the native swapchain extent;
only generated frames lose detail. Original app frames remain full resolution.
This reduces internal pixel work by 16 times at that extent, not necessarily
GPU time or total frame cost. Capture, final full-size output, synchronization
and multiple present calls still cost time. Runtime performance has not been measured
for this build. Set `framegenWorkDivisor=1` and rebuild for full-resolution
interpolation. Downsampling requires native-format blit-source support; missing
format support safely bypasses generation. Linear blits are used where supported,
with nearest filtering otherwise. See [vkCmdBlitImage](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html).

Surface validation lives in `native/src/framegen/surface.cpp`. Each request logs
its actual extent, pixel count, format, flags, layers, mode and image usage.
`reason=extent_budget`, `reason=swapchain_extension_chain`,
`reason=missing_transfer_src_usage` and the other named reasons distinguish why
the module declined a surface. Extension structure IDs, surface usage flags,
image-count limits and format query failures are logged when those stages are
reached. A prior aggregate bypass message alone does not establish the cause.
The configured swapchain requests `clipped=false` for complete frame readback,
as described in [VkSwapchainCreateInfoKHR](https://docs.vulkan.org/refpages/latest/refpages/source/VkSwapchainCreateInfoKHR.html).

Version 13 preserves the application's requested `presentMode`. Earlier builds
overrode MAILBOX/IMMEDIATE with FIFO, creating a refresh-limited submission path.
There is now no assignment that forces FIFO. Logs identify both `appMode` and
`effectiveMode`; an app that requests MAILBOX should show MAILBOX for both.
An app that already requests FIFO still uses FIFO.

MAILBOX can replace an unshown generated request with the following native
request. Preserving MAILBOX removes the injected FIFO restriction, but does not
prove that intermediate frames are displayed. See the [Khronos presentation mode definitions](https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentModeKHR.html).
The interpolation work still consumes GPU resources, so native rendering rates
need not match the name-only baseline. This build does not claim 900 or 1800
displayed frames per second.

Eligible swapchains request at least two extra images, or `N-1` for a higher level,
above the app's requested count
where capacity allows. Version 12 removes the previous
25 ms lower cadence gate. Version 17 also removes the adaptive upper source-rate
gate and does not delay native presents intentionally. A source gap over
250 ms resets history and captures a new warm-up frame. The first eligible
frame only primes history. Version 16 requests acquisition with timeout zero;
if no image becomes available or the acquire budget is exhausted, it presents
the native frame directly without a new capture or generator submission and
clears history. A later warm-up is required. The additional buffers consume swapchain memory and
can increase queueing latency.

The previous generation submission is polled with timeout zero in version 16.
`VK_TIMEOUT` skips only the current frame, clears stale history and retries
on later frames. It does not permanently disable the swapchain's generator.
Pending command buffers and descriptors are not reused until their fence has
completed. Vulkan distinguishes [timeout from device failure](https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitForFences.html).
A GPU resource/setup failure disables generation for that swapchain. Errors
after acquiring/recording work may propagate to the app and require swapchain
recreation; this remains an experimental build without device runtime proof.

Timing options are in `native/src/config.h`: `framegenMinSourceIntervalNs=0`
disables the lower gate, `framegenMaxSourceIntervalNs=250000000` controls
history reset, `framegenGpuWaitNs=0`, `framegenAcquireWaitNs=0`, and
`framegenExtraImages=2`. The adaptive controller has its own admission and cost
settings in that file. Timeout zero removes the requested availability wait;
driver calls still have CPU and synchronization costs. See
[vkAcquireNextImageKHR](https://docs.vulkan.org/refpages/latest/refpages/source/vkAcquireNextImageKHR.html).

Application wait semaphores are consumed once by a submission that captures the
frame. Separate presentation semaphores are indexed by image and reused after
reacquisition and its dependency wait. Retired presentation semaphores are
deferred across swapchain recreation until a subsequent presentation on the
same surface has been reacquired and its dependency completed. Final device
cleanup uses the legacy device-idle teardown path; core Vulkan lacks an explicit
present fence. See the [Khronos semaphore reuse guide](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html).

The tag remains `RTX_SPOOF_ZN`. `[FrameGen] timing: minSource=0.00 ms` confirms
the old interval gate is disabled. `sourceAdmission=unlimited` confirms the
absence of an adaptive source FPS cap. `[FrameGen] ... hooks armed` means only that the
required hooks are installed. `Vulkan xN ready` means the GPU resources and
pipelines were created. `submitted native=N generated=M skipped=K` counts
successful present requests, including native-only bypasses, not displayed frames; `generated=0` does not
indicate working generation. Unsupported or busy paths report `bypass` or
`no spare image`. Every two seconds of present calls the log reports
`nativeSubmit`, `generatedSubmit` and `outputSubmit` requests per second, along
with `gpuBusy`, `noImage`, `acquireBusy`, `cadence` and `historyResets` counters.
These rates do not establish displayed FPS. Display refresh limits and GPU
load still apply.

Version 14 adds `[FrameGenPerf]` averages every two seconds. GPU timestamps
separate `capture`, `motion`, `interpolateBatch` and `outputBatch` elapsed times. These
include stage boundaries and barriers and do not measure GPU utilization.
Queries are read without a blocking query wait after the work fence completes;
unsupported timestamp queries leave CPU timing available. See
[vkCmdWriteTimestamp](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdWriteTimestamp.html)
and [vkGetQueryPoolResults](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetQueryPoolResults.html).
CPU wall times cover `fenceWait`, extra-image `acquire`, command `record`, queue
`submit` and each `presentCall`; driver calls can wait for GPU work internally.
`samples=0` means no measurement, not zero cost. `gpuBusy=0` means no expired
fence poll, not an idle GPU. Timestamp instrumentation adds some cost.

Building now requires `glslangValidator` (or `glslang`) on the host; the build
embeds Vulkan 1.0 SPIR-V without a runtime shader compiler. To build the
name-only variant again using the configured ARM64 build directory:

```sh
env -u LD_LIBRARY_PATH cmake -S native -B my_build/release/arm64-v8a -DRTX_FRAME_GENERATION=OFF
env -u LD_LIBRARY_PATH ANDROID_HOME="$HOME/android-sdk" python build.py -t release zip -a arm64-v8a
```

Use `-DRTX_FRAME_GENERATION=ON` to restore this experimental backend. To
include the older features below, set `RTX_FRAME_GENERATION=OFF` and
`RTX_GPU_NAME_ONLY=OFF`. Version 9 in `release/` remains the name-only baseline.

## Optional features (disabled in the current build)

Version 5 also hooks `android.view.SurfaceView.updateSurface()` using the
bundled LSPlant v6.4. A small Java callback calls
`getHolder().setFixedSize(100, 100)` before the original update. This sets the
SurfaceView **buffer resolution**, while its on-screen layout remains under
the app's control. Resizing applies only in the selected package processes.
Other surface types (such as TextureView) are not affected by this hook.
An app must still honor the reported surface size when creating its swapchain.

The Java helper is compiled by `javac` and SDK D8, then embedded in the native
library for `InMemoryDexClassLoader`. A JDK and SDK build-tools are required
to rebuild. There is no extra APK or LSPosed installation step. Hook setup
errors are logged and the original update remains available if setup fails.

Successful setup logs `[SurfaceView] Java hook installed`. The first update
logs `requested buffer=100x100`; `confirmed buffer frame=100x100` reports the
actual SurfaceHolder frame after the original method has run.

Version 6 also handles `NativeActivity`, which can take the window surface
directly without creating a SurfaceView. The target process's JNI callbacks
for surface creation, change and redraw request 100x100 native buffer geometry
before forwarding to the original native handlers. If resizing fails, the
original change dimensions are forwarded unchanged. The bridge uses public
ANativeWindow APIs and retains the original window layout and pixel format.

`[NativeSurface] ... result=0` indicates that the buffer-size request succeeded.
`[RenderSize] vkCreateSwapchainKHR extent=... result=...` observes the real Vulkan
swapchain creation without changing it. Only
`[RenderSize] confirmed Vulkan swapchain=100x100` confirms a successful Vulkan
swapchain with the requested size. A Java hook installation message alone
does not establish that the app uses SurfaceView or renders at 100x100.

## Version 7: separate features and LOD

The GPU identity and resolution code has been split into feature files. The
texture, shader, geometry and frame pacing parts of the supplied `lod.c` now
use the same Dobby registry and shared EGL/Vulkan proc-address routers. GPU
identity is implemented only in `gpu_name.cpp`.

```text
native/src/
  main.cpp               Zygisk lifecycle and feature setup
  config.h               Target, GPU name and feature settings
  hooks.cpp/.h           Shared Dobby registry and proc-address routing
  gpu_name.cpp/.h        GLES/EGL/Vulkan GPU identity
  lod.cpp/.h             GLES texture and Vulkan sampler LOD
  shaders.cpp/.h         Optional GLSL precision and distance culling
  geometry.cpp/.h        Optional instanced draw reduction
  frame_pacing.cpp/.h    EGL swap interval and EGL/Vulkan submission telemetry
  resolution.cpp/.h      NativeActivity resizing and Vulkan extent logging
  surface_view_hook.cpp  SurfaceView Java hook installation
  elf_symbols.h          ART symbol lookup for LSPlant
```

When building with `RTX_GPU_NAME_ONLY=OFF`, the options in
`native/src/config.h` control these features:

| Setting | Default / behavior |
| --- | --- |
| `textureLod`, `lodBias` | Enabled, 1.75; GLES 3 minimum LOD and Vulkan sampler tuning |
| `bilinearMipmaps` | Uses nearest mip-level selection instead of blending mip levels |
| `disableAnisotropy` | Clamps requested anisotropy to 1 |
| `unlockEglInterval` | Requests EGL interval 0; the driver can clamp or reject it |
| `fragmentMediump` | Off; optionally rewrites explicit local floating `highp` qualifiers |
| `vertexDistanceCulling` | Off; optional clip-space W cutoff at 450 |
| `geometryLod` | Off; optionally keeps 65% of batches with at least 16 instances, or 40% above 17.5 ms |

Shader rewriting and instance reduction can alter the scene, so they require
explicit enablement for the target renderer. The shader options apply to GLES
GLSL source, not Vulkan SPIR-V. `mediump` does not guarantee FP16 instructions.

GLES 2 does not receive GLES 3 LOD parameters. GL error state is not cleared.
Vulkan sampler changes use a copy of the input, respect the device's reported
LOD bias limit, and skip unnormalized coordinates, extension chains and sampler
flags. The app's original create result is returned. No hardware properties,
dynamic linker functions or SurfaceFlinger services are hooked by the LOD code.

Logs use tag `RTX_SPOOF_ZN`: `[Config]` lists optional features, `[LOD]` reports
texture configuration, `[VulkanLOD]` reports sampler tuning, and
`[FPS_Telemetry]` reports successful submission intervals. Submission rate is
not a measurement of displayed frames and does not establish a performance gain.

Build a release ZIP (all supported ABIs, including 32-bit apps on ARM64 devices):

```sh
env -u LD_LIBRARY_PATH ANDROID_HOME="$HOME/android-sdk" python build.py -t release zip
# ARM64 only:
env -u LD_LIBRARY_PATH ANDROID_HOME="$HOME/android-sdk" python build.py -t release zip -a arm64-v8a
```

Install the ZIP from `release/` in the Magisk app, enable its built-in Zygisk
setting, and reboot. Remove the target app from the enforced Magisk DenyList
so it can receive the module.
View the logs locally with root access before reopening the target app:

```sh
su -c 'logcat -s RTX_SPOOF_ZN:V'
```

`[Zygisk] preAppSpecialize`, `[Zygisk] postAppSpecialize`, and per-symbol
`[Hook] OK` / `FAILED` messages distinguish injection from hook installation.
Compilation and ZIP checks alone do not verify the behavior on a device.

## Version 8: Magisk Zygisk packaging

The installer targets Magisk with its built-in Zygisk. The legacy native-service
API header and declaration file have been removed. GPU, LOD and resolution
features continue to use the public Zygisk app specialization API.

The module ID `zygisk-next-module-test` is retained only to update the existing
installation in place. It is an installation directory name, not an API or
loader dependency. The log tag remains `RTX_SPOOF_ZN`.
