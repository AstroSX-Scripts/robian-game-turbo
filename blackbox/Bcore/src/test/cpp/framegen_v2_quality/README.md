# Frame generation quality check

Runs `interpolator.cpp` on the host with Mesa (surfaceless EGL, llvmpipe).
It uses synthetic scenes with known in-between frames and prints the PSNR of
each in-between frame and the time per pass. The times are relative: llvmpipe
renders on the CPU.

Needs `libegl-mesa0`, `libgles-dev` and `libegl-dev`:

```bash
cd blackbox/Bcore/src/test/cpp/framegen_v2_quality
g++ -std=c++17 -O2 -I../../../../../../engine/framegen -Istub framegen_v2_quality.cpp \
    ../../../../../../engine/framegen/{interpolator,gpu_util,ingest,search,analyze,draw,cpu_motion,cpu_camera,cpu_occlusion,crew}.cpp -pthread -lEGL -lGLESv2 -o framegen_v2_quality
LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality            # 960x544
HW=1282 HH=582 LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality
ONLY=turn LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality # only scenes whose name contains "turn"
NOISE=0.25 ONLY=noisy LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality
```

The scenes are: a panning background with a moving object and HUD, a fast pan,
two objects crossing, a camera pan alone, camera turns of 3/6/10/15/20/30
degrees per frame, and the 6 degree turn under per-frame grain. The large
turns are the 10 fps gameplay case; for every turning scene the harness also
prints an oracle (exact rotation-only reprojection of the pair) as a
conservative ceiling. The noisy scene makes almost
every block fail the match test, so it exercises the global-hold path; at the
default grain the pre-camera-model code holds it to the nearer real frame.
Further scenes cover independent motion: the straight-line gate (a plain
square moving in a straight line over a still textured background, slow and
fast, and over a flat one), a small fast object over a pan, 20 and 40 random
shapes each on its own path, an object moving on its own near the screen edge
during 6 and 15 degree turns, and a pan with grain over the left 45% or 70% of
the frame (motion too fast to track in part of the frame). Scenes with
objects also print `objects`, the PSNR over the pixels the objects cover in
the true in-between frame, where distortion of a moving object shows.
`ONLY` filters by scene-name substring and `NOISE` overrides the grain amplitude
(0 to 0.5), so a range of hold/quality tradeoffs can be checked.

Current mean PSNR (x4, 960x544) for the turning scenes: 3 deg 37.73,
6 deg 33.21, 10 deg 27.46, 15 deg 26.50, 20 deg 24.18, 30 deg 22.77,
6 deg with grain 19.42. At 1282x582: 36.95, 33.71, 27.76, 26.12, 24.06,
22.24, 20.11. The non-turn scenes are unchanged within 0.05 dB. See
`engine/framegen/research-camera-turn.md` for the method and
the before/after tables.

Repeated patterns (thin lines, a grid, an object over still lines) and
brightness changes (objects and the whole picture fading) have their own
scenes. The scored pair follows the pair one frame before it, as in a game.
`SHARD=i/n` keeps every n-th scene so parts can run side by side, and
`TIMES=0` skips the timing runs.

The `stub` directory stands in for the two Android headers the code includes.
