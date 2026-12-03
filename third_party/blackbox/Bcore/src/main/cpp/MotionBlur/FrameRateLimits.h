#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace virtual_blur {
inline float validFrameRate(float hz) {
    return std::isfinite(hz) && hz >= 1.f && hz <= 1000.f ? hz : 0.f;
}
inline uint64_t frameRatePeriod(float hz) {
    hz = validFrameRate(hz);
    return hz > 0.f ? uint64_t(std::ceil(1000000000.0 / hz)) : 0;
}
inline float frameGenDisplayCeiling(float configured, float physical) {
    configured = validFrameRate(configured);
    physical = validFrameRate(physical);
    return configured > 0.f && physical > 0.f ? std::min(configured, physical) : std::max(configured, physical);
}
inline unsigned frameGenLimitedCount(uint64_t sourceNs, uint64_t outputNs, int multiplier) {
    const unsigned maximum = unsigned(std::max(1, multiplier));
    if (!sourceNs || !outputNs) return maximum;
    // Allow a few ns for integer period rounding (e.g. exactly 30 -> 120).
    return unsigned(std::clamp<uint64_t>((sourceNs + 32) / outputNs, 1, maximum));
}
inline bool frameGenOutputSlotAllowed(uint64_t last, uint64_t candidate, uint64_t minimumGap) {
    return !last || (candidate > last && candidate - last + 32 >= minimumGap);
}
}
