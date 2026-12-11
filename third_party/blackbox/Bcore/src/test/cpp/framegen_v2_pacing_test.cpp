#include "../../../../../../shared/native/engine/FrameGenV2/Pacing.h"
#include <cassert>
#include <cmath>
#include <cstdint>
#include <random>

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

    // Output cap: the game's rate first, in-between frames fill the rest.
    const double fps60 = 1e9 / 60.0, fps32 = 1e9 / 32.0;
    assert(capPhases(0, 0.f, fps60) == 0);            // no cap
    assert(capPhases(0, 120.f, 0.0) == 0);            // no period yet
    assert(capPhases(0, 120.f, fps60) == 2);          // 60 + 60
    assert(capPhases(0, 120.f, fps32) == 3);          // 32 + 64
    assert(capPhases(0, 120.f, 1e9 / 20.0) == 6);     // 20 + 100
    assert(capPhases(0, 120.f, 1e9 / 130.0) == 1);    // already above the cap: none
    assert(capPhases(0, 240.f, fps60) == 4);
    // Hysteresis at a boundary (120 / 60 = 2 phases).
    assert(capPhases(2, 120.f, 1e9 / 62.0) == 2);     // 1.94: stays at 2
    assert(capPhases(2, 120.f, 1e9 / 66.0) == 1);     // 1.82: drops
    assert(capPhases(1, 120.f, 1e9 / 60.0) == 2);     // 60 fps after a fast stretch: x2 again
    assert(capPhases(0, 120.f, 1e9 / 62.5) == 2);     // 60 fps game between frames: still x2
    assert(capPhases(1, 120.f, 1e9 / 61.5) == 1);     // just past the boundary: stays
    assert(capPhases(1, 120.f, 1e9 / 56.0) == 2);     // 2.14: back up

    // Load guard: a rise that slows the game is undone and held off.
    {
        LoadGuard guard;
        const double p58 = 1e9 / 58.0, p29 = 1e9 / 29.0, p20 = 1e9 / 20.0;
        assert(guard.update(2, p58) == 2);
        assert(guard.update(4, p29) == 4);                       // the game slowed on its own: rise
        for (int i = 0; i < LoadGuard::kSettle - 2; ++i) assert(guard.update(4, p20) == 4);
        assert(guard.update(4, p20) == 2);                       // 20 fps after it: back to x2
        for (int i = 0; i < 100; ++i) assert(guard.update(4, p29) == 2);  // held
        LoadGuard fine;
        assert(fine.update(2, p58) == 2);
        assert(fine.update(4, p29) == 4);
        for (int i = 0; i < 200; ++i) assert(fine.update(4, p29) == 4);   // no slowdown: kept
        LoadGuard expire;
        expire.update(2, p58);
        expire.update(4, p29);
        for (int i = 0; i < LoadGuard::kSettle; ++i) expire.update(4, p20);
        int last = 0;
        for (int i = 0; i < LoadGuard::kHold + 1; ++i) last = expire.update(4, p58);
        assert(last == 4);                                       // tried again after the hold
    }

    // Vsync targets: nearest refresh, each present on its own refresh.
    const int64_t P = 8333333, ref = 1000000000;
    assert(vsyncTarget(ref + 5 * P + 100, 0, P, 0) == 0);              // no grid
    assert(vsyncTarget(ref + 5 * P + 100, ref, P, 0) == ref + 5 * P);  // nearest
    assert(vsyncTarget(ref + 5 * P + P / 2 + 1, ref, P, 0) == ref + 6 * P);
    assert(vsyncTarget(ref + 5 * P, ref, P, ref + 5 * P) == ref + 6 * P);  // not the same refresh
    assert(vsyncTarget(ref + 5 * P, ref, P, ref + 9 * P) == ref + 5 * P);  // far ahead: no chaining
    assert(vsyncTarget(ref - 3 * P, ref, P, 0) == ref - 3 * P);            // grid extends backwards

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

    // Compose size: small windows untouched, large ones capped, same aspect.
    assert(composeSize(1280, 720).width == 1280 && composeSize(1280, 720).height == 720);
    const Size big = composeSize(2376, 1080);
    assert(big.width < 2376 && big.height < 1080);
    assert(double(big.width) * big.height <= kComposePixels * 1.01);
    assert(std::abs(double(big.width) / big.height - 2376.0 / 1080.0) < 0.01);
    assert(composeSize(0, 0).width == 0);
    // A smaller pixel count per mode; quality keeps the default.
    for (int mode = 0; mode < kModes; ++mode) {
        const double limit = modePixels(mode, 0);
        const Size sized = composeSize(2376, 1080, limit);
        assert(double(sized.width) * sized.height <= limit * 1.01);
    }
    assert(modePixels(kModeQuality, 3) == kComposePixels);
    assert(modePixels(kModePerformance, 0) < modePixels(kModeBalanced, 0));
    assert(modePixels(kModeBalanced, 0) < modePixels(kModeQuality, 0));
    assert(modePixels(kModeGameFirst, 99) == kGameFirstPixels[kGameFirstPixelSteps - 1]);

    // Game first. A game at 60 fps on its own that frame generation slows to
    // `slowed` fps at the highest quality, and by less at each step down.
    {
        auto run = [](GameFirst& first, int wanted, int frames, auto gamePeriod) {
            GameFirst::Plan last{0, 0};
            for (int i = 0; i < frames; ++i) last = first.update(wanted, gamePeriod(last));
            return last;
        };
        const double own = 1e9 / 60.0;
        // The first frames measure the game alone: no generation.
        GameFirst first;
        for (int i = 0; i < GameFirst::kProbeFrames; ++i) assert(first.update(4, own).phases == 1);
        assert(std::abs(first.baseline - own) < 1.0);
        assert(first.update(4, own).phases == 4);
        // No slowdown: full quality stays.
        GameFirst calm;
        GameFirst::Plan plan = run(calm, 4, 1000, [&](GameFirst::Plan) { return own; });
        assert(plan.phases == 4 && plan.pixelStep == 0 && calm.stepsDown == 0);
        // Generation costs the game in proportion to the pixels composed and
        // the in-between frames: it steps down until the game is within 8%.
        auto cost = [&](GameFirst::Plan p) {
            if (p.phases <= 1) return own;
            const double share = kGameFirstPixels[p.pixelStep] / kGameFirstPixels[0] * (p.phases - 1) / 3.0;
            return own * (1.0 + 0.5 * share);  // x4 at full size: 1.5 times slower
        };
        GameFirst slowed;
        plan = run(slowed, 4, 1700, cost);
        assert(cost(plan) <= own * GameFirst::kSlowdown);
        assert(plan.phases >= 2);
        assert(slowed.stepsDown > 0);
        // It settles: over the next while it moves rarely.
        const int moves = slowed.stepsDown + slowed.stepsUp;
        run(slowed, 4, 1000 - GameFirst::kProbeFrames, cost);  // stays short of the next probe
        assert(slowed.stepsDown + slowed.stepsUp - moves <= 4);
        // Never below x2, however slow.
        GameFirst heavy;
        plan = run(heavy, 8, 3000, [&](GameFirst::Plan p) { return p.phases > 1 ? own * 3.0 : own; });
        assert(plan.phases == 2 && plan.pixelStep == kGameFirstPixelSteps - 1);
        // The baseline is measured again after kReprobeFrames real frames.
        GameFirst again;
        run(again, 4, GameFirst::kProbeFrames + GameFirst::kReprobeFrames - 1, [&](GameFirst::Plan) { return own; });
        assert(again.probes == 1 && again.update(4, own).phases == 1);
        for (int i = 1; i < GameFirst::kProbeFrames; ++i) assert(again.update(4, own).phases == 1);
        assert(again.probes == 2 && again.update(4, own).phases == 4);
        // A lower multiplier keeps the step in range.
        GameFirst lower;
        run(lower, 8, 3000, [&](GameFirst::Plan p) { return p.phases > 1 ? own * 3.0 : own; });
        assert(lower.update(3, own * 3.0).phases >= 2);
        assert(lower.step <= GameFirst::maxStep(3));
    }

    // Research H3 (camera turn at low game fps): a smoothed real-frame period
    // lags a jittery 10 fps source, so the generated phases are shown at times
    // that do not match the interval they interpolate. With x12 and +-30%
    // jitter the RMS timing error is several milliseconds; pacing from the
    // real pair interval is exact. These values are cited in
    // FrameGenV2/RESEARCH-camera-turn.md.
    {
        std::mt19937 rng(1234);
        std::uniform_real_distribution<double> jitter(-0.30, 0.30);
        const double T = 100e6;
        const int m = 12, N = 2000;
        double period = 0.0, eSm = 0.0, eReal = 0.0, maxSm = 0.0;
        int64_t prev = 1000;
        int n = 0;
        for (int i = 0; i < N; ++i) {
            const int64_t now = prev + int64_t(std::llround(T * (1.0 + jitter(rng))));
            const double interval = double(now - prev);
            period = updatePeriod(period, prev, now, 1e9);
            for (int k = 1; k < m; ++k) {
                const double phase = double(k) / m;
                const double errSm = phase * (interval - m * (period / m)) / 1e6;
                const double errReal = phase * (interval - m * (interval / m)) / 1e6;
                eSm += errSm * errSm;
                eReal += errReal * errReal;
                maxSm = std::fmax(maxSm, std::fabs(errSm));
                ++n;
            }
            prev = now;
        }
        assert(eReal < 1e-9);
        assert(std::sqrt(eSm / n) > 5.0 && std::sqrt(eSm / n) < 15.0);
        assert(maxSm > 20.0 && maxSm < 45.0);
    }

    // Research H4 (path model): over one accelerating pair the linear pixel
    // path misses the true position by up to 0.075 interpolation units, while
    // a cubic that matches both endpoint velocities is exact. With +-20%
    // velocity estimation error the cubic is only a little better than linear,
    // so the path model needs reliable velocities (a camera rotation fit), not
    // noisy per-block vectors.
    {
        auto d = [](double t) { return t + 0.3 * t * t; };
        auto v = [](double t) { return 1.0 + 0.6 * t; };
        const double p0 = d(0.0), p1 = d(1.0), v0 = v(0.0), v1 = v(1.0);
        auto hermite = [&](double t, double a0, double a1) {
            const double t2 = t * t, t3 = t2 * t;
            return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * a0 +
                   (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * a1;
        };
        double lin = 0, exact = 0, noisy = 0;
        for (double t : {0.25, 0.5, 0.75}) {
            lin = std::fmax(lin, std::fabs(p0 + (p1 - p0) * t - d(t)));
            exact = std::fmax(exact, std::fabs(hermite(t, v0, v1) - d(t)));
            noisy = std::fmax(noisy, std::fabs(hermite(t, v0 * 1.20, v1 * 0.80) - d(t)));
        }
        assert(lin > 0.05);
        assert(exact < 1e-9);
        assert(noisy < lin);
        assert(std::fabs((p1 - p0) - v1) > 0.2);  // linear slope jumps at the boundary
    }
    // Phase from the display time (phaseAt). On the even grid with no skip,
    // the phases are exactly phase / phases: the straight-line case is
    // unchanged.
    {
        const int64_t max = 250000000LL;
        const int64_t period = 33333333LL, prevShown = 1000000000LL;
        for (int phases : {2, 4, 8}) {
            const int64_t step = period / phases;
            const int64_t curShown = prevShown + step * phases;
            for (int k = 1; k < phases; ++k) {
                const float t = phaseAt(k, phases, prevShown + step * k, prevShown, curShown, 5000, 5000 + step * phases, max);
                assert(std::fabs(t - float(k) / float(phases)) < 1e-6f);
            }
        }
        // Without a previous real frame, a batch with no spread or after a
        // pause, the phases are even.
        assert(phaseAt(1, 4, 0, 0, 100, 0, 100, max) == 0.25f);
        assert(phaseAt(1, 4, prevShown, prevShown, prevShown, 0, 100, max) == 0.25f);
        assert(phaseAt(1, 4, prevShown + 10, prevShown, prevShown + 2 * max, 0, 100, max) == 0.25f);
        // Vsync alignment moved the first in-between frame late: it shows
        // content of its own display time, not of the even grid.
        const int64_t curShown = prevShown + 4 * 8333333LL;
        const float late = phaseAt(1, 4, prevShown + 12000000LL, prevShown, curShown, 5000, 5000 + 4 * 8333333LL, max);
        assert(std::fabs(late - 12000000.0f / float(4 * 8333333LL)) < 1e-4f);
        // A pair that spans two game frames (one skipped) shown over one
        // period: the in-between frames keep the content's own speed (a
        // quarter period of display time is an eighth of the pair), and the
        // jump falls before the first one.
        const int64_t q = 8333333LL;
        float previous = 0.f;
        for (int k = 1; k < 4; ++k) {
            const float t = phaseAt(k, 4, prevShown + q * k, prevShown, prevShown + 4 * q, 5000, 5000 + 8 * q, max);
            assert(std::fabs(t - (1.f - float(4 - k) / 8.f)) < 1e-4f);
            if (k > 1) assert(std::fabs((t - previous) - 0.125f) < 1e-4f);
            previous = t;
        }
        // Game frames closer together than the display interval never pull
        // the phase below the share of the display interval that has passed.
        const float slow = phaseAt(2, 4, prevShown + 2 * q, prevShown, prevShown + 4 * q, 5000, 5000 + 2 * q, max);
        assert(std::fabs(slow - 0.5f) < 1e-4f);
    }
    return 0;
}
