// The presenter-side functions interpolator.cpp calls, without a presenter.
#include "internal.h"
#include "switches.h"
#include "engine_stubs.h"
#include <chrono>

namespace fgtest {
bool gHardwareMotion = false;
float gColor[4] = {1.f, 1.f, 1.f, 1.f};
void searchOnCpu(bool on) {
    framegen::Switches switches = framegen::switches();
    switches.cpuSearch = on;
    framegen::setSwitches(switches);
}
}  // namespace fgtest

namespace framegen {
Pacing pacing() {
    Pacing settings{2, 120.f, 0, 120.f, kModeQuality, fgtest::gHardwareMotion, false, false};
    for (int i = 0; i < 4; ++i) settings.color[i] = fgtest::gColor[i];
    return settings;
}
void notifyGenerated() {}
void markPresenterThread() {}
bool onPresenterThread() { return true; }
int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace framegen
