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
```

The `stub` directory stands in for the two Android headers the code includes.
