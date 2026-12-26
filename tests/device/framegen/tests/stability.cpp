// Long runs: frame time that creeps up, spikes, memory that grows, GL errors,
// and set-up/tear-down cycles. A slowdown during the long run is checked
// against the GPU clock and temperature, so throttling is reported as
// throttling and not as a regression.
#include "budget.h"
#include "fgtest.h"
#include "pipeline.h"
#include "stats.h"
#include "thermal.h"
#include <algorithm>
#include <chrono>

using namespace fgtest;

FG_TEST(stability, long_run, "x2 for --long real frames: drift, spikes, memory and throttling") {
    Env& env = ctx.gl();
    Pipeline p(env);
    std::string error;
    FG_REQUIRE(p.init(ctx.options.perfWidth, ctx.options.perfHeight, ctx.options.source, error), "%s", error.c_str());
    const int windows = 10, perWindow = std::max(10, ctx.options.longFrames / windows);
    std::vector<double> medians;
    std::vector<GpuReading> readings;
    std::vector<FrameTimes> all;
    runFrames(p, gpuScene("busy"), 0, 2, 20);  // warm-up
    const long rssStart = residentKiB();
    for (int w = 0; w < windows; ++w) {
        const auto times = runFrames(p, gpuScene("busy"), perWindow, 2, 0, 20 + w * perWindow);
        FG_REQUIRE(!times.empty(), "window %d: no valid frame times", w + 1);
        all.insert(all.end(), times.begin(), times.end());
        medians.push_back(Stats::of(column(times, &FrameTimes::total)).p50);
        readings.push_back(readGpu());
        ctx.info("window %2d: median %7.3f ms, p99 %7.3f ms | %s", w + 1, medians.back(),
                 Stats::of(column(times, &FrameTimes::total)).p99, describe(readings.back()).c_str());
    }
    const long rssEnd = residentKiB();
    FG_CHECK(env.glErrors() == 0, "GL errors during the long run");

    // Spikes: frames over twice the run's median.
    const auto totals = column(all, &FrameTimes::total);
    const double median = Stats::of(totals).p50;
    const size_t spikes = Stats::over(totals, 2.0 * median);
    const double spikePercent = 100.0 * double(spikes) / double(totals.size());
    ctx.info("%zu frames, median %.3f ms, %zu spikes over %.3f ms (%.2f%%)", totals.size(), median, spikes,
             2.0 * median, spikePercent);
    ctx.metric("spikes_pct", spikePercent, "%", true);
    FG_CHECK(spikePercent <= 5.0, "%.2f%% of frames took over twice the median", spikePercent);
    if (spikePercent > 1.0) ctx.warn("%.2f%% of frames took over twice the median", spikePercent);

    // Drift: the last window against the first.
    const double drift = medians.front() > 0 ? medians.back() / medians.front() : 1.0;
    const bool throttled =
        std::any_of(readings.begin(), readings.end(), [](const GpuReading& r) { return r.throttled(); });
    const bool clockDropped = readings.front().clockHz > 0 && readings.back().clockHz > 0 &&
                              readings.back().clockHz < readings.front().clockHz * 0.9;
    ctx.info("last window %.0f%% of the first", 100.0 * drift);
    ctx.metric("drift_pct", 100.0 * (drift - 1.0), "%", true);
    if (drift > 1.25) {
        if (throttled || clockDropped) {
            ctx.warn(
                "frames got %.0f%% slower while the GPU was throttled (clock %ld -> %ld MHz): heat, not the "
                "code",
                100.0 * (drift - 1.0), readings.front().clockHz / 1000000, readings.back().clockHz / 1000000);
        } else if (!readings.back().any()) {
            ctx.warn(
                "frames got %.0f%% slower; the GPU clock is not readable without root, so throttling cannot be "
                "ruled out (run as root)",
                100.0 * (drift - 1.0));
        } else {
            FG_CHECK(false, "frames got %.0f%% slower over the run with the GPU clock unchanged",
                     100.0 * (drift - 1.0));
        }
    }

    // Memory: the engine allocates once per size; the run must not grow.
    if (rssStart > 0 && rssEnd > 0) {
        const double grew = (rssEnd - rssStart) / 1024.0;
        ctx.info("resident memory %ld -> %ld KiB (%+.1f MiB)", rssStart, rssEnd, grew);
        ctx.metric("rss_growth_mib", grew, "MiB", true);
        FG_CHECK(grew <= 16.0, "resident memory grew by %.1f MiB during the run", grew);
    }
}

FG_TEST(stability, reinit_cycles, "50 times set up, run a few frames and tear down: no leak, no error") {
    Env& env = ctx.gl();
    env.ensureSurface(ctx.options.qualityWidth, ctx.options.qualityHeight);
    long rssAfterFirst = 0;
    std::vector<double> setupMs;
    for (int i = 0; i < 50; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        Pipeline p(env);
        std::string error;
        FG_REQUIRE(p.init(ctx.options.qualityWidth, ctx.options.qualityHeight, ctx.options.source, error),
                   "cycle %d: %s", i + 1, error.c_str());
        setupMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        FrameTimes t;
        for (int f = 0; f < 4; ++f) p.frame(gpuScene("pan"), f, 2, t);
        FG_REQUIRE(t.generated, "cycle %d: no frame was generated", i + 1);
        if (i == 4) rssAfterFirst = residentKiB();  // after the driver's caches fill
    }
    glFinish();
    const long rss = residentKiB();
    FG_CHECK(env.glErrors() == 0, "GL errors after the cycles");
    const Stats s = Stats::of(setupMs);
    ctx.info("set-up avg %.1f ms, worst %.1f ms", s.mean, s.worst);
    ctx.metric("setup_avg_ms", s.mean, "ms", true);
    if (rssAfterFirst > 0 && rss > 0) {
        const double grew = (rss - rssAfterFirst) / 1024.0;
        ctx.info("resident memory from cycle 5 to 50: %+.1f MiB", grew);
        ctx.metric("rss_growth_mib", grew, "MiB", true);
        FG_CHECK(grew <= 8.0, "memory grew by %.1f MiB over 45 cycles: textures or programs leak", grew);
    }
}

FG_TEST(stability, size_changes, "the game's resolution changing back and forth: each new size interpolates") {
    Env& env = ctx.gl();
    Pipeline big(env), small(env);
    std::string error;
    FG_REQUIRE(big.init(ctx.options.perfWidth, ctx.options.perfHeight, ctx.options.source, error), "%s", error.c_str());
    FG_REQUIRE(small.init(ctx.options.perfWidth / 2, ctx.options.perfHeight / 2, ctx.options.source, error), "%s",
               error.c_str());
    framegen::Gpu& gpu = big.gpu();
    for (int i = 0; i < 20; ++i) {
        Pipeline& from = i % 2 ? big : small;
        FG_REQUIRE(gpu.ingest(from.source().external(), from.width(), from.height()), "cycle %d: ingest failed", i);
        FG_REQUIRE(gpu.ingest(from.source().external(), from.width(), from.height()), "cycle %d: ingest failed", i);
        FG_CHECK(gpu.hasPair(), "cycle %d: %dx%d does not interpolate", i, from.width(), from.height());
        gpu.analyze();
        gpu.drawPhase(0.5f, from.width(), from.height());
    }
    glFinish();
    FG_CHECK(env.glErrors() == 0, "GL errors while changing size");
}

FG_TEST(stability, tiny_and_odd_sizes, "sizes the engine may see: tiny, odd, not multiples of the block size") {
    Env& env = ctx.gl();
    const int sizes[][2] = {{64, 64}, {97, 61}, {333, 199}, {1001, 563}, {1080, 2400}};
    for (const auto& size : sizes) {
        Pipeline p(env);
        std::string error;
        FG_REQUIRE(p.init(size[0], size[1], "gltex", error), "%dx%d: %s", size[0], size[1], error.c_str());
        FrameTimes t;
        p.frame(gpuScene("pan"), 0, 2, t);
        p.frame(gpuScene("pan"), 1, 2, t);
        glFinish();
        const int errors = env.glErrors();
        FG_CHECK(errors == 0, "%dx%d: %d GL errors", size[0], size[1], errors);
        ctx.info("%dx%d: %s", size[0], size[1], t.generated ? "interpolated" : "real frames only");
    }
}
