// GPU clock, load and temperatures now, and which kernel files can be read.
#include "fgtest.h"
#include "thermal.h"

using namespace fgtest;

FG_TEST(thermal, readings, "GPU clock, load, thermal level and temperatures (kgsl needs root)") {
    for (const std::string& line : gpuSources()) ctx.info("%s", line.c_str());
    const GpuReading r = readGpu();
    if (!r.any()) ctx.skip("nothing readable: run as root (su -c, or tsu) to read /sys/class/kgsl");
    ctx.info("%s", describe(r).c_str());
    if (r.clockHz > 0) ctx.metric("gpu_clock_mhz", r.clockHz / 1e6, "MHz", false);
    if (r.gpuTempC >= 0) ctx.metric("gpu_temp_c", r.gpuTempC, "C", true);
    if (r.throttled())
        ctx.warn("the GPU is held below its top clock now: timings of this run are lower than the phone can do");
}
