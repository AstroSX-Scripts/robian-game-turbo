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

    // Phase budget: a lone skip (uneven game frame timing) changes nothing.
    PhaseBudget budget;
    assert(budget.update(8, 0) == 8);
    for (int i = 0; i < 100; ++i) assert(budget.update(8, i % 15 == 0 ? 1 : 0) == 8);
    // Repeated skips drop it by one at a time.
    PhaseBudget busy;
    busy.update(8, 0);
    assert(busy.update(8, 1) == 8);
    assert(busy.update(8, 1) == 8);
    assert(busy.update(8, 1) == 7);
    // Never below x2 while frame generation is on.
    for (int i = 0; i < 300; ++i) assert(busy.update(8, 1) >= 2);
    assert(busy.update(8, 1) == 2);
    // It recovers one step per kRecovery clean frames, up to the request.
    int phases = 0;
    for (int i = 0; i < PhaseBudget::kRecovery; ++i) phases = busy.update(8, 0);
    assert(phases == 3);
    for (int i = 0; i < 10 * PhaseBudget::kRecovery; ++i) phases = busy.update(8, 0);
    assert(phases == 8);
    // A raise that does not hold doubles the wait before the next one.
    PhaseBudget swing;
    swing.update(4, 0);
    auto dropOnce = [&](PhaseBudget& b) { for (int i = 0; i < PhaseBudget::kDropSkips; ++i) b.update(4, 1); };
    dropOnce(swing);                                   // 4 -> 3
    assert(swing.budget == 3);
    int waited = 0;
    while (swing.update(4, 0) != 4) ++waited;          // raise after the base wait
    assert(waited + 1 == PhaseBudget::kRecovery);
    dropOnce(swing);                                   // dropped right after the raise
    assert(swing.budget == 3 && swing.recovery == 2 * PhaseBudget::kRecovery);
    waited = 0;
    while (swing.update(4, 0) != 4) ++waited;
    assert(waited + 1 == 2 * PhaseBudget::kRecovery);
    for (int i = 0; i < 10; ++i) {                     // keeps swinging: the wait is capped
        dropOnce(swing);
        while (swing.update(4, 0) != 4) {}
    }
    assert(swing.recovery == PhaseBudget::kMaxRecovery);
    for (int i = 0; i < PhaseBudget::kCalm; ++i) swing.update(4, 0);  // a long calm resets it
    assert(swing.recovery == PhaseBudget::kRecovery);

    // A new request starts in full; x2 stays x2.
    assert(busy.update(3, 0) == 3);
    PhaseBudget two;
    for (int i = 0; i < 100; ++i) assert(two.update(2, 1) == 2);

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
