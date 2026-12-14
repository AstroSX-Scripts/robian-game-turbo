#pragma once
// Frame drops from measured GPU times. A game running at displayHz /
// multiplier gets one real frame every multiplier refreshes; all of frame
// generation's work for that real frame must fit in that time, or the
// presenter is still busy when the next real frame comes and skips it (a
// dropped frame). The first in-between frame must also be ready one refresh
// after the real one, or it shows late (a stutter).
#include "pipeline.h"
#include "stats.h"
#include <vector>

namespace fgtest {

struct Budget {
    int hz = 0, multiplier = 0;
    double realMs = 0, refreshMs = 0;  // the two budgets
    size_t frames = 0, drops = 0, late = 0;
    double dropPercent() const { return frames ? 100.0 * double(drops) / double(frames) : 0; }
    double latePercent() const { return frames ? 100.0 * double(late) / double(frames) : 0; }
    double headroom = 0;  // share of the real frame's time left (mean), for the game's own GPU work
};

inline Budget budgetAt(const std::vector<FrameTimes>& times, int hz, int multiplier) {
    Budget b;
    b.hz = hz;
    b.multiplier = multiplier;
    b.refreshMs = 1000.0 / hz;
    b.realMs = b.refreshMs * multiplier;
    b.frames = times.size();
    double used = 0;
    for (const FrameTimes& t : times) {
        if (t.total > b.realMs) ++b.drops;
        if (t.firstPhase > b.refreshMs || t.worstPhase > b.refreshMs) ++b.late;
        used += t.total;
    }
    if (!times.empty()) b.headroom = 1.0 - used / double(times.size()) / b.realMs;
    return b;
}

}  // namespace fgtest
