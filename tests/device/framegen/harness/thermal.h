#pragma once
// GPU clock, load and temperature from the kernel (Adreno's kgsl driver and
// the thermal zones), to tell a slow run caused by throttling from a slow
// run caused by a change in the code. Most of these files need root; a
// value that cannot be read is -1.
#include <string>
#include <vector>

namespace fgtest {

struct GpuReading {
    long clockHz = -1;       // current GPU clock
    long maxClockHz = -1;    // highest clock allowed now (lowered when throttled)
    long topClockHz = -1;    // highest clock the GPU has
    int busyPercent = -1;    // GPU load
    int thermalLevel = -1;   // kgsl thermal power level (0 = no limit)
    double gpuTempC = -1;    // hottest GPU thermal zone
    double cpuTempC = -1;    // hottest CPU thermal zone
    bool any() const { return clockHz >= 0 || busyPercent >= 0 || gpuTempC >= 0; }
    // The GPU is held below its top clock (thermal or power limit).
    bool throttled() const {
        return thermalLevel > 0 || (maxClockHz > 0 && topClockHz > 0 && maxClockHz < topClockHz);
    }
};

GpuReading readGpu();
std::string describe(const GpuReading& reading);
// Which of the files above this process can read, with the reason for the rest.
std::vector<std::string> gpuSources();

}  // namespace fgtest
