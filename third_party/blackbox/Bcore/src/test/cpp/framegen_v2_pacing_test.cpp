#include "../../main/cpp/FrameGenV2/Pacing.h"
#include <cassert>
#include <cstdint>

using namespace fgv2;

int main() {
    const double hz60 = 1e9 / 60.0;
    const double fps200 = 1e9 / 200.0;

    // Off, x1 or no frame pair: present the real frame at once.
    assert(planPhases(1, hz60, 0, true).phases == 1);
    assert(planPhases(2, hz60, 0, false).phases == 1);
    assert(planPhases(2, hz60, 0, false).stepNs == 0);

    // The game is never paced to the display: a 200 fps game with x2 gets
    // two frames per real frame, 2.5 ms apart (400 fps).
    PhasePlan plan = planPhases(2, fps200, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == int64_t(fps200 / 2));

    // Every multiplier applies in full, spread over the game's period.
    for (int m : {2, 4, 8, 16})
        for (double period : {1e6, fps200, hz60, 1e9 / 24.0, 1e9 / 10.0}) {
            plan = planPhases(m, period, 0, true);
            assert(plan.phases == m);
            assert(plan.stepNs == int64_t(period / m));
        }

    // A frame cap longer than the measured period spaces the phases by the cap.
    plan = planPhases(4, fps200, int64_t(1e9 / 40.0), true);
    assert(plan.phases == 4);
    assert(plan.stepNs == int64_t((1e9 / 40.0) / 4));

    // No period known yet: all phases at once.
    plan = planPhases(2, 0.0, 0, true);
    assert(plan.phases == 2);
    assert(plan.stepNs == 0);

    // Phase budget: full until a skip, a quarter less per skip (once per
    // cooldown), one back after a clean run, never above the request.
    PhaseBudget budget;
    assert(budget.update(8, 0) == 8);
    assert(budget.update(8, 1) == 6);
    assert(budget.update(8, 1) == 6);  // cooldown
    for (int i = 0; i < PhaseBudget::kCooldown; ++i) budget.update(8, 0);
    assert(budget.update(8, 2) == 5);
    int phases = 0;
    for (int i = 0; i < PhaseBudget::kRecovery; ++i) phases = budget.update(8, 0);
    assert(phases == 6);
    for (int i = 0; i < 10 * PhaseBudget::kRecovery; ++i) phases = budget.update(8, 0);
    assert(phases == 8);
    assert(budget.update(3, 0) == 3);  // a new request starts in full
    PhaseBudget low;
    low.update(2, 0);
    assert(low.update(2, 1) == 1);
    for (int i = 0; i < 100; ++i) assert(low.update(2, 1) == 1);  // never below one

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
