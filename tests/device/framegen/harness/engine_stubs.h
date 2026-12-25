#pragma once
// What the tests control of the engine around interpolator.cpp (the presenter
// normally supplies these).
#include "../effects/color_filter.h"
namespace fgtest {
// Hardware motion search (setHardwareMotion), read by Gpu::analyze().
extern bool gHardwareMotion;
// Color correction (setColorCorrection).
extern virtual_blur::ColorFilter gColor;
// Who searches for motion from here on (Switches::cpuSearch).
void searchOnCpu(bool on);
}  // namespace fgtest
