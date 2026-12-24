#pragma once
// What the tests control of the engine around Interpolator.cpp (the presenter
// normally supplies these).
namespace fgtest {
// Hardware motion search (setHardwareMotion), read by Gpu::analyze().
extern bool gHardwareMotion;
// Color correction (setColorCorrection): gains, saturation.
extern float gColor[4];
}  // namespace fgtest
