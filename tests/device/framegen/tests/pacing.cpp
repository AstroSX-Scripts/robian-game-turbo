// The engine's pacing logic (pacing.h, the real code) run against this
// phone's measured GPU costs: a game at a given frame rate feeds a presenter
// that does the measured work for each real frame. Real frames that arrive
// while the presenter is still busy are skipped, as on the phone; PhaseBudget
// then lowers the in-between frames, and the output's frame rate, skipped
// frames and gaps on screen come out of it. No display is needed: time is
// simulated, only the costs are measured.
#include "pacing.h"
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
// Frames are timed as the presenter times them (batchStart, vsyncTarget, a
// present aimed half a refresh before its vsync) and shown at the first
// vsync at or after both that aim and the moment the frame is drawn, one
// frame per vsync. Times are integer nanoseconds, as on the phone.
// |jitterMs|: each real frame arrives up to that much early or late (a game's
// uneven frame times), the same sequence every run.
Result simulate(const Costs& costs, double gameFps, int multiplier, int hz, double seconds, double jitterMs = 0) {
    Result r;
    const double period = 1000.0 / gameFps;
    const int64_t periodNs = std::llround(1e9 / gameFps), refreshNs = std::llround(1e9 / hz);
    framegen::PhaseBudget budget;
    int capped = 0, lastPhases = 0;
    int64_t busyUntil = 0, lastShown = -1, lastPresent = 0, lastTarget = 0;
    int pendingSkips = 0;
    r.realFrames = int(seconds * gameFps);
    r.seconds = seconds;
    auto vsyncAtOrAfter = [&](int64_t t) { return (t + refreshNs - 1) / refreshNs * refreshNs; };
    uint32_t seed = 12345;
    auto jitter = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return std::llround((double(seed >> 8) / double(1u << 24) * 2.0 - 1.0) * jitterMs * 1e6);
    };
    for (int i = 0; i < r.realFrames; ++i) {
        const int64_t arrive = std::max<int64_t>(0, int64_t(i) * periodNs + (jitterMs > 0 ? jitter() : 0));
        // A newer real frame comes before the presenter is free: this one is
        // replaced (the reader keeps the latest image).
        if (busyUntil > arrive + periodNs) {
            ++r.skipped;
            ++pendingSkips;
            continue;
        }
        const int64_t start = std::max(arrive, busyUntil);
        const framegen::PhasePlan plan = framegen::planPhases(multiplier, double(periodNs), 0, true);
        capped = framegen::capPhases(capped, float(hz), double(periodNs));
        int phases = std::min(plan.phases, std::max(1, capped));
        phases = budget.update(phases, pendingSkips);
        pendingSkips = 0;
        if (lastPhases && phases != lastPhases) ++r.phaseChanges;
        lastPhases = phases;
        const size_t index = size_t(r.processed);
        const int64_t fixedNs = std::llround(costs.fixed[index % costs.fixed.size()] * 1e6);
        const int64_t phaseNs = std::llround(costs.phase[index % costs.phase.size()] * 1e6);
        busyUntil = start + fixedNs + phaseNs * (phases - 1);
        ++r.processed;
        const int64_t step = phases > 1 ? plan.stepNs * plan.phases / phases : 0;
        const int64_t base = framegen::batchStart(lastPresent, step, start);
        const bool aligned = double(phases) * 1e3 / period <= double(hz) * framegen::kCapSlack;
        for (int k = 1; k <= phases; ++k) {
            const int64_t desired = base + step * (k - 1);
            int64_t aim = desired;
            if (aligned) {
                const int64_t target = framegen::vsyncTarget(desired, 0, refreshNs, lastTarget);
                if (target > 0) {
                    lastTarget = target;
                    aim = target - refreshNs / 2;
                }
            }
            const int64_t drawn = start + fixedNs + phaseNs * std::min(k, phases - 1);
            int64_t when = vsyncAtOrAfter(std::max(aim, drawn));
            if (lastShown >= 0 && when <= lastShown) when = lastShown + refreshNs;
            if (lastShown >= 0 && double(when - lastShown) > 1.5 * double(std::max(refreshNs, step))) ++r.gaps;
            lastShown = when;
            ++r.shown;
        }
        lastPresent = base + step * (phases - 1);
    }
    r.finalPhases = lastPhases;
    return r;
}

void scenario(Context& ctx, double gameFps, int multiplier, int hz, double jitterMs = 0) {
    const Costs c = costs(ctx);
    const Result r = simulate(c, gameFps, multiplier, hz, 60.0, jitterMs);
    if (jitterMs > 0) ctx.info("real frames arrive up to %.1f ms early or late", jitterMs);
    const double fixed = Stats::of(c.fixed).mean, phase = Stats::of(c.phase).mean;
    const double work = fixed + phase * (multiplier - 1), period = 1000.0 / gameFps;
    const int wanted =
        std::min(multiplier, std::max(1, int(std::floor(hz * period / 1000.0 * framegen::kCapSlack + 1e-9))));
    ctx.info("game %.0f fps, x%d at %d Hz: work %.2f ms per real frame of %.2f ms", gameFps, multiplier, hz, work,
             period);
    ctx.info(
        "output %.1f fps, %d of %d real frames skipped (%.1f%%), %d gaps on screen, phases settle at x%d "
        "(%d changes)",
        r.outputFps(), r.skipped, r.realFrames, r.skippedPercent(), r.gaps, r.finalPhases, r.phaseChanges);
    const std::string key = std::to_string(int(gameFps)) + "fps_x" + std::to_string(multiplier) + "_" +
                            std::to_string(hz) + "hz" + (jitterMs > 0 ? "_jitter" : "");
    ctx.metric(key + "_skipped_pct", r.skippedPercent(), "%", true);
    ctx.metric(key + "_output_fps", r.outputFps(), "fps", false);
    if (work * 1.1 < period) {
        // The work fits with room to spare: nothing may be lost.
        FG_CHECK(r.skippedPercent() <= ctx.options.maxDropPercent,
                 "%.1f%% of real frames skipped although the work (%.2f ms) fits the frame (%.2f ms)",
                 r.skippedPercent(), work, period);
        FG_CHECK(r.finalPhases == wanted, "phases settled at x%d, expected x%d", r.finalPhases, wanted);
        FG_CHECK(r.gaps <= int(ctx.options.maxDropPercent / 100.0 * r.shown),
                 "%d of %d frames came after a skipped refresh: the motion stutters", r.gaps, r.shown);
        FG_CHECK(r.outputFps() >= 0.95 * std::min(double(hz), gameFps * wanted), "output %.1f fps, expected about %.0f",
                 r.outputFps(), std::min(double(hz), gameFps * wanted));
    } else {
        // Too much work: PhaseBudget must step down instead of losing real
        // frames all the time, and the cadence must settle.
        ctx.warn("x%d does not fit a %.0f fps game on this phone (%.2f ms of work in %.2f ms)", multiplier, gameFps,
                 work, period);
        FG_CHECK(r.phaseChanges <= 20, "the in-between frame count changed %d times in a minute (no settling)",
                 r.phaseChanges);
    }
}

// An uneven game and a presenter with little to do: Playout says when each
// frame is shown and which ones are too late. Returns the game frames left out.
int playoutLosses(double gameFps, int hz, double jitterMs, int frames) {
    const int64_t period = std::llround(1e9 / gameFps), refresh = std::llround(1e9 / hz);
    const int64_t renderNs = 4000000, workNs = 2000000;
    framegen::Playout playout;
    uint32_t seed = 7;
    std::vector<int64_t> stamps;
    for (int i = 0; i < frames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        stamps.push_back(1000000000LL + i * period +
                         std::llround((double(seed >> 8) / double(1u << 24) * 2.0 - 1.0) * jitterMs * 1e6));
    }
    int lost = 0;
    int64_t freeAt = 0, previous = 0;
    for (size_t i = 0; i < stamps.size(); ++i) {
        const int64_t now = std::max(freeAt, stamps[i] + renderNs);
        if (previous > 0 && i + 1 < stamps.size() && stamps[i + 1] + renderNs <= now &&
            playout.missed(stamps[i], now, double(period))) {
            ++lost;
            continue;
        }
        const framegen::Playout::Batch batch =
            playout.plan(previous, stamps[i], stamps[i] + renderNs, now, refresh, refresh);
        previous = stamps[i];
        freeAt = std::max(now + workNs, batch.realNs - framegen::Playout::aheadRefreshes(refresh) * refresh);
    }
    return lost;
}

}  // namespace

FG_TEST(pacing, uneven_keeps_frames, "an uneven game loses no frame that can still be shown on time") {
    constexpr int kFrames = 3600;
    for (int hz : {60, 90, 120}) {
        for (double fps : {25.0, 30.0, 36.0, 40.0, 45.0, 50.0}) {
            const int lost = playoutLosses(fps, hz, 6.0, kFrames);
            if (lost) ctx.info("%.0f fps on %d Hz: %d of %d game frames left out", fps, hz, lost, kFrames);
            FG_CHECK(lost * 100 <= kFrames, "%.0f fps on %d Hz: %d of %d game frames left out", fps, hz, lost, kFrames);
        }
    }
}

FG_TEST(pacing, game60_x2_120hz, "60 fps game, x2 on a 120 Hz screen") { scenario(ctx, 60, 2, 120); }
FG_TEST(pacing, game45_x2_90hz, "45 fps game, x2 on a 90 Hz screen") { scenario(ctx, 45, 2, 90); }
FG_TEST(pacing, game30_x2_60hz, "30 fps game, x2 on a 60 Hz screen") { scenario(ctx, 30, 2, 60); }
FG_TEST(pacing, game30_x4_120hz, "30 fps game, x4 on a 120 Hz screen") { scenario(ctx, 30, 4, 120); }
FG_TEST(pacing, game30_x4_120hz_jitter, "30 fps game with uneven frame times (up to 3 ms), x4 on a 120 Hz screen") {
    scenario(ctx, 30, 4, 120, 3.0);
}
FG_TEST(pacing, game40_x3_120hz, "40 fps game, x3 on a 120 Hz screen") { scenario(ctx, 40, 3, 120); }
FG_TEST(pacing, game60_x4_120hz, "60 fps game asking x4 on a 120 Hz screen: the cap keeps it at x2") {
    scenario(ctx, 60, 4, 120);
}
