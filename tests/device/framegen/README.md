# Frame generation tests on the phone

`framegen_device_test` runs `Interpolator.cpp` (the engine's GPU work,
unchanged) on the phone's GPU through a headless EGL context, the way the
presenter thread runs it, with no game, no app and no window. Game frames
come from AHardwareBuffers imported with `EGL_ANDROID_get_native_client_buffer`,
as the presenter imports the game's buffers. `framegen_pacing_test` is the
engine's pacing unit test (`Pacing.h`), built for the phone too.

How to build and run: [`../README.md`](../README.md). Options of the test
binary (after `run.sh`, or on the binary directly):

| Option | Default | |
|---|---|---|
| `--group=a,b` | all | `driver quality scene upscale perf contention latency pacing stability thermal report` |
| `--only=text` / `--skip=text` | | tests whose name contains the text |
| `--size=WxH` | 1920x864 | size of the timing runs |
| `--quality-size=WxH` | 960x544 | size of the picture tests (the documented scores are at 960x544) |
| `--frames=N` | 120 | real frames per timing run |
| `--long=N` | 1800 | real frames of the long run |
| `--fail-hz=60\|90\|120` | 120 | display rate whose budget fails a timing test |
| `--max-drops=P` | 2 | % of real frames allowed over budget |
| `--no-perf-fail` | | timing budgets only report |
| `--save=FILE` / `--baseline=FILE` | | numbers of this run / compare with a saved run |
| `--tolerance=P` | 10 | % worse than the baseline that fails |
| `--source=ahb\|gltex` | ahb | how frames reach the engine |
| `--search=cpu\|gpu` | as in a game | who searches for motion (`CpuMotion.h`, on 64-bit ARM, or the GPU's passes) |

`FGTEST_VERBOSE=1` shows the engine's own log lines. `FGTEST_CPU_TIMES=1`
times stages on the CPU instead of with GPU timer queries.

## The tests

**driver**: the system EGL/GLES driver loads from `/system` or `/vendor`
(not Termux's Mesa) and is not a software renderer; GLES 3.1 compute limits;
the extensions the presenter needs (image import, native buffers) and those
it can use (timer queries, `GL_QCOM_motion_estimation`, high context
priority); all engine programs build, and how long that takes; a frame
imported from an AHardwareBuffer comes out with the right colour; colour
correction reaches real, in-between and cross-faded frames; the Vulkan
loader lists the GPU.

**scene**: the quality scenes and some with a HUD and layers, made with and
without the game's depth and its picture without the HUD. Fails when a scene
loses more than 0.3 dB by them.

**quality**: one test per synthetic scene with a known true in-between
frame (the scenes of `Bcore/src/test/cpp/framegen_v2_quality`: pans, objects
crossing, camera turns from 3 to 30 degrees a frame, grain, random shapes,
objects at the edge during a turn; plus a slow pan, a vertical pan, a zoom, a
still picture and a scene cut). Each prints the PSNR at t = 0.25, 0.5, 0.75
against plain blending and the nearest real frame, and fails when:

- the in-between frames score below repeating the nearest real frame by more
  than 1 dB;
- a scene with a score in `FrameGenV2/README.md` scores more than 2 dB below
  it (the documented scores come from llvmpipe at full precision; the phone's
  GPU may compute some passes at lower precision);
- the static HUD or the real frame is not kept exactly, a still picture
  changes, or a scene cut is blended instead of held.

Also: every phase from 1/16 to 15/16, the same pair giving the same result
twice, an AHardwareBuffer frame and a GL texture frame giving the same
result, and four scenes with the GPU's hardware motion estimation. Of the
CPU's search: the motion it finds in noise moved by a known distance, its
in-between frames against those from the GPU's search, both in turn in one
stream, and a pair searched while the one before it is shown, as the presenter
does. Run the group once more with `--search=gpu` after a change to the passes
that search.

**perf**: GPU ms of each pass (ingest, analysis, in-between frames,
present) per real frame at x2, x3 and x4: average, p50, p99, worst. A game at
`hz / multiplier` fps gives frame generation `multiplier` refreshes per real
frame; a real frame whose work takes longer is a dropped frame (the
presenter is still busy when the next one comes), and an in-between frame
not ready one refresh after the real one shows late. Both are reported at
60, 90 and 120 Hz, with the share of the GPU left to the game, and fail
above `--max-drops` at `--fail-hz`. Also the cost per kind of picture (pan,
turn, many objects, grain, still), per size from 960x544 to 2400x1080, the
hardware motion search, the hitch when generation starts and when the game
changes resolution, and the CPU time per frame. `perf.modes` gives the stage
ms at x2 optical flow, x2 and x4 cross-fade and x1 side by side.

Single passes (one compute dispatch) are below what this GPU can time: per
pass elapsed queries put compute passes near 0 ms and their work in the next
draw, and made a frame about four times slower; glFinish around each pass
adds about 1.6 ms of its own and idle spikes. Stage times (one query around
several passes) are the finest reliable split.

**upscale**: the pass that upscales what the engine shows (upright and whole
through every kind of draw, mode and switch), and generated frames upscaled
after the engine against frames upscaled before it.

**contention**: how much frame generation slows the game itself. A heavy
shader "game" renders as fast as it can on its own thread and context, two
frames in flight; the presenter does one engine frame per finished game
frame beside it, in each mode (its game-frame draw only, x1, x2 cross-fade,
x2 optical flow, x4 cross-fade). Reports the game's fps, ms and slowdown
against the game alone, and the presenter's frames and ms. Presents go to a
pbuffer, so eglSwapBuffers to a window is not in it.
`heavy_game` does it with a game that fills the GPU at about 29 fps and
1320x600, the modes by turns for a second each, so a phone that warms up slows
them alike. `heavy_game_resolution` repeats it at lower resolutions.
`heavy_game_upscale` adds SGSR to the screen's size, before or after the engine.

**latency**: `LowLatency.h` on a GPU-bound game with its own context: ms from
the input it reads to its frame done on the GPU, and its fps, with and without
the hold; alone, beside the generator, with a hand-over that waits for the GPU,
with an uneven CPU part, and limited by its CPU (where it must not be held).
The time from there to the screen is not in it.

**pacing**: the engine's pacing code (`PhaseBudget`, `capPhases`,
`planPhases`) fed with this phone's measured costs, for 60 fps x2 at 120 Hz,
45 x2 at 90, 30 x2 at 60, 30 x4 at 120, 40 x3 at 120 and 60 x4 at 120 (capped
to x2). When the work fits a real frame, no real frame may be skipped, the
multiplier must hold and the output must reach its rate; when it does not
fit, the multiplier must settle instead of switching back and forth.

**stability**: a long run (`--long` frames) checked for frames getting
slower, spikes over twice the median, memory growth and GL errors; a slowdown
while the GPU clock drops or the kernel reports throttling is reported as
heat, not as a failure. 50 set-up and tear-down cycles (no leak), size
changes back and forth, and odd sizes.

**thermal**: the GPU clock, its limit, load, kgsl thermal level and the
GPU and CPU temperatures (`/sys/class/kgsl/kgsl-3d0`, root needed on most
phones).

**report**: `--baseline` comparison of this run's numbers with a saved run.

## Limits

- The perf timings measure frame generation alone on an idle GPU. In a game
  the GPU is shared with the game's own rendering; `contention` measures
  that share directly.
- The pacing tests simulate time; they do not present to the screen.
- Thresholds that are not documented scores (the 1 dB to the nearest frame,
  spikes, memory growth) are first estimates; adjust them after the first
  runs on the phone if they prove too strict or too loose.
