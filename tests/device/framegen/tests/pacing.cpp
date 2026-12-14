// The engine's pacing logic (Pacing.h, the real code) run against this
// phone's measured GPU costs: a game at a given frame rate feeds a presenter
// that does the measured work for each real frame. Real frames that arrive
// while the presenter is still busy are skipped, as on the phone; PhaseBudget
// then lowers the in-between frames, and the output's frame rate, skipped
// frames and gaps on screen come out of it. No display is needed: time is
// simulated, only the costs are measured.
#include "Pacing.h"
#include "fgtest.h"
#include "pipeline.h"
#include "stats.h"
#include <algorithm>
#include <cmath>
#include <map>

using namespace fgtest;

namespace {

struct Costs {
    std::vector<double> fixed;  // ingest + analysis + present, ms
    std::vector<double> phase;  // one in-between frame, ms
    double at(size_t i, int phases) const {
        const double f = fixed[i % fixed.size()];
        const double p = phase[i % phase.size()];
        return f + p * std::max(0, phases - 1);
    }
};

// Measured costs from perf.pipeline_x2 when it ran, else measures them now.
Costs costs(Context& ctx) {
    Costs c;
    auto fixed = ctx.shared.find("x2.fixed");
    auto phase = ctx.shared.find("x2.phase");
    if (fixed != ctx.shared.end() && phase != ctx.shared.end() && !fixed->second.empty()) {
        c.fixed = fixed->second;
        c.phase = phase->second;
        return c;
    }
    Env& env = ctx.gl();
    Pipeline p(env);
    std::string error;
    FG_REQUIRE(p.init(ctx.options.perfWidth, ctx.options.perfHeight, ctx.options.source, error), "%s", error.c_str());
    for (const FrameTimes& t : runFrames(p, gpuScene("pan"), 60, 2)) {
        c.fixed.push_back(t.stage[kIngest] + t.stage[kAnalyze] + t.stage[kPresent]);
        c.phase.push_back(t.stage[kPhases]);
    }
    FG_REQUIRE(!c.fixed.empty(), "no valid frame times");
    ctx.shared["x2.fixed"] = c.fixed;
    ctx.shared["x2.phase"] = c.phase;
    return c;
}

struct Result {
    int realFrames = 0, processed = 0, skipped = 0, shown = 0;
    int finalPhases = 0, phaseChanges = 0, gaps = 0;
    double seconds = 0;
    double outputFps() const { return seconds > 0 ? shown / seconds : 0; }
    double skippedPercent() const { return realFrames ? 100.0 * skipped / realFrames : 0; }
};

// gameFps real frames a second for |seconds|, multiplier requested, display
// at hz with the output capped at the display rate (the app's default).
Result simulate(const Costs& costs, double gameFps, int multiplier, int hz, double seconds) {
    Result r;
    const double period = 1000.0 / gameFps, refresh = 1000.0 / hz;
    fgv2::PhaseBudget budget;
    int capped = 0, lastPhases = 0;
    double busyUntil = 0, lastShown = -1;
    int pendingSkips = 0;
    r.realFrames = int(seconds * gameFps);
    r.seconds = seconds;
    for (int i = 0; i < r.realFrames; ++i) {
        const double arrive = i * period;
        // A newer real frame comes before the presenter is free: this one is
        // replaced (the reader keeps the latest image).
        const double nextArrive = (i + 1) * period;
        if (busyUntil > nextArrive) {
            ++r.skipped;
            ++pendingSkips;
            continue;
        }
        const double start = std::max(arrive, busyUntil);
        const fgv2::PhasePlan plan = fgv2::planPhases(multiplier, period * 1e6, 0, true);
        capped = fgv2::capPhases(capped, float(hz), period * 1e6);
        int phases = std::min(plan.phases, std::max(1, capped));
        phases = budget.update(phases, pendingSkips);
        pendingSkips = 0;
        if (lastPhases && phases != lastPhases) ++r.phaseChanges;
        lastPhases = phases;
        const double work = costs.at(size_t(r.processed), phases);
        busyUntil = start + work;
        ++r.processed;
        // Frames go on screen spread over the game's period; each lands on
        // a refresh, at most one per refresh.
        const double step = period / phases;
        for (int k = 0; k < phases; ++k) {
            double when = std::max(start + work, arrive + k * step);
            when = std::ceil(when / refresh) * refresh;
            if (lastShown >= 0 && when <= lastShown) when = lastShown + refresh;
            if (lastShown >= 0 && when - lastShown > 1.5 * std::max(refresh, step) + 1e-6) ++r.gaps;
            lastShown = when;
            ++r.shown;
        }
    }
    r.finalPhases = lastPhases;
    return r;
}

void scenario(Context& ctx, double gameFps, int multiplier, int hz) {
    const Costs c = costs(ctx);
    const Result r = simulate(c, gameFps, multiplier, hz, 60.0);
    const double fixed = Stats::of(c.fixed).mean, phase = Stats::of(c.phase).mean;
    const double work = fixed + phase * (multiplier - 1), period = 1000.0 / gameFps;
    const int wanted = std::min(multiplier, std::max(1, int(std::floor(hz * period / 1000.0 * fgv2::kCapSlack + 1e-9))));
    ctx.info("game %.0f fps, x%d at %d Hz: work %.2f ms per real frame of %.2f ms", gameFps, multiplier, hz, work,
             period);
    ctx.info("output %.1f fps, %d of %d real frames skipped (%.1f%%), %d gaps on screen, phases settle at x%d "
             "(%d changes)",
             r.outputFps(), r.skipped, r.realFrames, r.skippedPercent(), r.gaps, r.finalPhases, r.phaseChanges);
    const std::string key = std::to_string(int(gameFps)) + "fps_x" + std::to_string(multiplier) + "_" +
                            std::to_string(hz) + "hz";
    ctx.metric(key + "_skipped_pct", r.skippedPercent(), "%", true);
    ctx.metric(key + "_output_fps", r.outputFps(), "fps", false);
    if (work * 1.1 < period) {
        // The work fits with room to spare: nothing may be lost.
        FG_CHECK(r.skippedPercent() <= ctx.options.maxDropPercent,
                 "%.1f%% of real frames skipped although the work (%.2f ms) fits the frame (%.2f ms)",
                 r.skippedPercent(), work, period);
        FG_CHECK(r.finalPhases == wanted, "phases settled at x%d, expected x%d", r.finalPhases, wanted);
        FG_CHECK(r.outputFps() >= 0.95 * std::min(double(hz), gameFps * wanted),
                 "output %.1f fps, expected about %.0f", r.outputFps(), std::min(double(hz), gameFps * wanted));
    } else {
        // Too much work: PhaseBudget must step down instead of losing real
        // frames all the time, and the cadence must settle.
        ctx.warn("x%d does not fit a %.0f fps game on this phone (%.2f ms of work in %.2f ms)", multiplier, gameFps,
                 work, period);
        FG_CHECK(r.phaseChanges <= 20, "the in-between frame count changed %d times in a minute (no settling)",
                 r.phaseChanges);
    }
}

}  // namespace

FG_TEST(pacing, game60_x2_120hz, "60 fps game, x2 on a 120 Hz screen") { scenario(ctx, 60, 2, 120); }
FG_TEST(pacing, game45_x2_90hz, "45 fps game, x2 on a 90 Hz screen") { scenario(ctx, 45, 2, 90); }
FG_TEST(pacing, game30_x2_60hz, "30 fps game, x2 on a 60 Hz screen") { scenario(ctx, 30, 2, 60); }
FG_TEST(pacing, game30_x4_120hz, "30 fps game, x4 on a 120 Hz screen") { scenario(ctx, 30, 4, 120); }
FG_TEST(pacing, game40_x3_120hz, "40 fps game, x3 on a 120 Hz screen") { scenario(ctx, 40, 3, 120); }
FG_TEST(pacing, game60_x4_120hz, "60 fps game asking x4 on a 120 Hz screen: the cap keeps it at x2") {
    scenario(ctx, 60, 4, 120);
}
