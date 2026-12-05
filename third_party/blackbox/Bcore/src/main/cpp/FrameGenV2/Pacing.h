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

// The game's frame rate comes first: it is never paced to the display. Every
// real frame gets the full multiplier, spread evenly over the game's own
// frame period (or its frame cap, when that is longer). Frames the display
// cannot show are dropped by the compositor, never held back from the game.
inline PhasePlan planPhases(int multiplier, double periodNs, int64_t sourceCapNs, bool canInterpolate) {
    const int requested = std::max(1, multiplier);
    if (requested <= 1 || !canInterpolate) return {1, 0};
    const double source = std::max(periodNs, double(std::max<int64_t>(0, sourceCapNs)));
    return {requested, source > 0.0 ? int64_t(source / requested) : 0};
}

// Generated frames per real frame that the presenter can keep up with. A
// real frame it had to skip means the next pair spans several game frames,
// whose motion is too large to interpolate cleanly, so the budget drops by a
// quarter (at most once per cooldown). It climbs back by one after a run of
// frames without a skip, never above the requested phases.
struct PhaseBudget {
    static constexpr int kCooldown = 10;   // real frames between two drops
    static constexpr int kRecovery = 60;   // clean real frames before a raise
    int budget = 0, requested = 0, sinceDrop = kCooldown, clean = 0;

    int update(int phases, int skipped) {
        if (phases != requested) {
            requested = phases;
            budget = phases;
            clean = 0;
        }
        ++sinceDrop;
        if (skipped > 0) {
            clean = 0;
            if (sinceDrop >= kCooldown && budget > 1) {
                budget = std::max(1, budget - std::max(1, budget / 4));
                sinceDrop = 0;
            }
        } else if (budget < requested && ++clean >= kRecovery) {
            ++budget;
            clean = 0;
        }
        return std::min(budget, requested);
    }
};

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
