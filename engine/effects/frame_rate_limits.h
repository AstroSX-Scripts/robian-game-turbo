#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace virtual_blur {
inline float validFrameRate(float hz) { return std::isfinite(hz) && hz >= 1.f && hz <= 1000.f ? hz : 0.f; }
inline uint64_t frameRatePeriod(float hz) {
    hz = validFrameRate(hz);
    return hz > 0.f ? uint64_t(std::ceil(1000000000.0 / hz)) : 0;
}
// The lower of the configured screen rate and the panel's maximum, or
// whichever of the two is known.
inline float displayCeiling(float configured, float physical) {
    configured = validFrameRate(configured);
    physical = validFrameRate(physical);
    return configured > 0.f && physical > 0.f ? std::min(configured, physical) : std::max(configured, physical);
}
}  // namespace virtual_blur
