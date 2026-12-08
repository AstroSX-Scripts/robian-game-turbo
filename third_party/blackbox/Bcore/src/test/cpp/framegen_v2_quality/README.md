# Frame Generation v2 quality check

Runs `Interpolator.cpp` on the host with Mesa (surfaceless EGL, llvmpipe).
It uses synthetic scenes with known in-between frames and prints the PSNR of
each in-between frame and the time per pass. The times are relative: llvmpipe
renders on the CPU.

Needs `libegl-mesa0`, `libgles-dev` and `libegl-dev`:

```bash
cd third_party/blackbox/Bcore/src/test/cpp/framegen_v2_quality
g++ -std=c++17 -O2 -I../../../../../../../shared/native/engine/FrameGenV2 -Istub framegen_v2_quality.cpp \
    ../../../../../../../shared/native/engine/FrameGenV2/Interpolator.cpp -lEGL -lGLESv2 -o framegen_v2_quality
LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality            # 960x544
HW=1282 HH=582 LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality
ONLY=turn LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality # only scenes whose name contains "turn"
NOISE=0.25 ONLY=noisy LIBGL_ALWAYS_SOFTWARE=1 ./framegen_v2_quality
```

The scenes are: a panning background with a moving object and HUD, a fast pan,
two objects crossing, a camera pan alone, camera turns of 3/6/10 degrees per
frame, and the 6 degree turn under per-frame grain. The noisy scene makes almost
every block fail the match test, so it exercises the global-hold path; at the
default grain the pre-camera-model code holds it to the nearer real frame.
`ONLY` filters by scene-name substring and `NOISE` overrides the grain amplitude
(0 to 0.5), so a range of hold/quality tradeoffs can be checked.

The `stub` directory stands in for the two Android headers the code includes.
