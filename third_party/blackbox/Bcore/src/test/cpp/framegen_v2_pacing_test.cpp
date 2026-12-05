#include "../../main/cpp/FrameGenV2/Pacing.h"
#include <cassert>
#include <cstdint>

using namespace fgv2;

int main() {
    const double hz60 = 1e9 / 60.0;
    const double hz120 = 1e9 / 120.0;

    // Off, x1 or no frame pair: present the real frame at once.
    assert(planPhases(1, hz60, 60.f, 0, true).phases == 1);
    assert(planPhases(2, hz60, 60.f, 0, false).phases == 1);
    assert(planPhases(2, hz60, 60.f, 0, false).stepNs == 0);

    // x2 at 120 Hz without a cap: the game is paced to 60 fps, one refresh per phase.
    PhasePlan plan = planPhases(2, hz120, 120.f, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == int64_t(hz120));

    // A slow game (30 fps) at 120 Hz with x4: four phases of one refresh each.
    plan = planPhases(4, 1e9 / 30.0, 120.f, 0, true);
    assert(plan.phases == 4);
    assert(plan.stepNs == int64_t(hz120));

    // The multiplier caps the phases even for a very slow game.
    plan = planPhases(2, 1e9 / 20.0, 120.f, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == int64_t((1e9 / 20.0) / 2));

    // A real-frame cap at the display rate leaves no room for in-between frames.
    assert(planPhases(4, hz60, 60.f, int64_t(hz60), true).phases == 1);

    // A 40 fps cap at 120 Hz with x8: three phases, never more than fit.
    plan = planPhases(8, 1e9 / 40.0, 120.f, int64_t(1e9 / 40.0), true);
    assert(plan.phases == 3);
    assert(plan.stepNs >= int64_t(hz120));

    // Unknown display rate falls back to 60 Hz.
    plan = planPhases(2, 0.0, 0.f, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == int64_t(hz60));

    // Never present faster than the display.
    for (int m : {2, 4, 8, 16})
        for (double period : {1e6, hz120, hz60, 1e9 / 24.0, 1e9 / 10.0}) {
            plan = planPhases(m, period, 90.f, 0, true);
            assert(plan.phases >= 1 && plan.phases <= m);
            if (plan.phases > 1) assert(plan.stepNs >= int64_t(1e9 / 90.0));
        }

    // Batch start continues the timeline, otherwise starts now.
    const int64_t step = 8333333;
    assert(batchStart(0, step, 1000) == 1000);
    assert(batchStart(1000, 0, 5000) == 5000);
    assert(batchStart(100000000, step, 100000000 + 1000) == 100000000 + step);
    assert(batchStart(100000000, step, 100000000 + 3 * step) == 100000000 + 3 * step);  // late: no burst
    assert(batchStart(100000000 + 5 * step, step, 100000000) == 100000000);           // far ahead: reset

    // Period smoothing.
    assert(updatePeriod(0.0, 0, 1000, 250000000) == 0.0);
    assert(updatePeriod(0.0, 1000, 1000 + 16000000, 250000000) == 16000000.0);
    assert(updatePeriod(16000000.0, 1000, 1000 + 20000000, 250000000) == 17000000.0);
    assert(updatePeriod(16000000.0, 1000, 1000 + 500000000, 250000000) == 16000000.0);  // pause ignored
    assert(updatePeriod(16000000.0, 2000, 1000, 250000000) == 16000000.0);              // out of order
    return 0;
}
