#pragma once
// Output pacing of Frame Generation v2 (pure functions, host-testable).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fgv2 {

struct PhasePlan {
    int phases;      // frames shown per real frame, the real one included
    int64_t stepNs;  // spacing of those frames on the display, 0 = present at once
};

// The multiplier is the most frames shown per real frame. Without a real-frame
// cap the game is paced to display/multiplier so every phase gets a refresh;
// a slower game gets fewer phases, never more than fit before its next frame.
inline PhasePlan planPhases(int multiplier, double periodNs, float displayHz,
                            int64_t sourceCapNs, bool canInterpolate) {
    const int requested = std::max(1, multiplier);
    if (requested <= 1 || !canInterpolate) return {1, 0};
    const double display = displayHz > 0.f ? 1e9 / double(displayHz) : 1e9 / 60.0;
    const double target = sourceCapNs > 0 ? double(sourceCapNs) : requested * display;
    const double source = std::max(periodNs, target);
    const int phases = std::clamp(int(std::lround(source / display)), 1, requested);
    if (phases <= 1) return {1, 0};
    return {phases, int64_t(std::max(display, source / phases))};
}

// First present time of a batch: continue the display timeline while its next
// slot is still ahead, otherwise start now. Never schedules a catch-up burst.
inline int64_t batchStart(int64_t lastPresentNs, int64_t stepNs, int64_t nowNs) {
    if (lastPresentNs <= 0 || stepNs <= 0) return nowNs;
    const int64_t next = lastPresentNs + stepNs;
    return next < nowNs || next > nowNs + stepNs ? nowNs : next;
}

// Smoothed real-frame period from consecutive queue timestamps. Gaps longer
// than maxNs (pauses, loading) are ignored.
inline double updatePeriod(double periodNs, int64_t previousNs, int64_t currentNs, int64_t maxNs) {
    if (previousNs <= 0 || currentNs <= previousNs || currentNs - previousNs > maxNs) return periodNs;
    const double delta = double(currentNs - previousNs);
    return periodNs > 0.0 ? periodNs + 0.25 * (delta - periodNs) : delta;
}

}  // namespace fgv2
