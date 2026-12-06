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

// Generated frames per real frame that the presenter can keep up with.
// Skipped real frames mean the next pair spans several game frames, whose
// motion is too large to interpolate cleanly. A single skip is often only
// uneven game frame timing, so the budget drops by one only when kDropSkips
// of the last kWindow real frames were skipped. It never drops below x2
// (with frame generation on, x1 would generate nothing) and climbs back by
// one after `recovery` frames without a skip, up to the requested phases.
// A drop soon after a raise (within kSettle frames) means the raise did not
// hold: the wait before the next raise doubles, up to kMaxRecovery, so the
// level settles instead of swinging (each change of cadence reads as a
// stutter). kCalm frames without a drop reset the wait.
struct PhaseBudget {
    static constexpr int kWindow = 30;
    static constexpr int kDropSkips = 3;
    static constexpr int kRecovery = 20;
    static constexpr int kMaxRecovery = 160;
    static constexpr int kSettle = 60;
    static constexpr int kCalm = 300;
    int budget = 0, requested = 0, clean = 0;
    int recovery = kRecovery, sinceRaise = kSettle, sinceDrop = kCalm;
    uint32_t history = 0;  // one bit per real frame: 1 = frames were skipped before it

    int update(int phases, int skipped) {
        if (phases != requested) {
            requested = phases;
            budget = phases;
            clean = 0;
            history = 0;
            recovery = kRecovery;
            sinceRaise = kSettle;
            sinceDrop = kCalm;
        }
        const int floor = std::min(2, requested);
        sinceRaise = std::min(sinceRaise + 1, kSettle);
        sinceDrop = std::min(sinceDrop + 1, kCalm);
        if (sinceDrop >= kCalm) recovery = kRecovery;
        history = ((history << 1) | (skipped > 0 ? 1u : 0u)) & ((1u << kWindow) - 1u);
        if (__builtin_popcount(history) >= kDropSkips) {
            if (budget > floor) {
                --budget;
                if (sinceRaise < kSettle) recovery = std::min(recovery * 2, kMaxRecovery);
                sinceDrop = 0;
            }
            history = 0;
            clean = 0;
        } else if (skipped > 0) {
            clean = 0;
        } else if (budget < requested && ++clean >= recovery) {
            ++budget;
            clean = 0;
            sinceRaise = 0;
        }
        return std::clamp(budget, floor, requested);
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
