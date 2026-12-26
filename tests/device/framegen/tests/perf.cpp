// What frame generation costs the GPU per real frame, and the frames that
// would drop or show late at 60, 90 and 120 Hz. Times are the GPU's own
// (timer queries) when the driver has them. Every number is recorded for
// --save / --baseline, which is how an increase in ms between two builds is
// caught on the same phone.
#include "budget.h"
#include "engine_stubs.h"
#include "fgtest.h"
#include "pipeline.h"
#include "stats.h"
#include "thermal.h"
#include <chrono>

using namespace fgtest;

namespace {

const int kRates[] = {60, 90, 120};

void printStats(Context& ctx, const char* what, const std::vector<double>& values) {
    const Stats s = Stats::of(values);
    ctx.info("%-10s avg %7.3f  p50 %7.3f  p99 %7.3f  worst %7.3f ms", what, s.mean, s.p50, s.p99, s.worst);
}

void recordStats(Context& ctx, const std::string& key, const std::vector<double>& values) {
    const Stats s = Stats::of(values);
    ctx.metric(key + "_avg_ms", s.mean, "ms", true);
    ctx.metric(key + "_p99_ms", s.p99, "ms", true);
}

Pipeline& start(Context& ctx, std::unique_ptr<Pipeline>& holder, int width, int height) {
    Env& env = ctx.gl();
    holder = std::make_unique<Pipeline>(env);
    std::string error;
    FG_REQUIRE(holder->init(width, height, ctx.options.source, error), "%s", error.c_str());
    if (!holder->gpuTimes()) ctx.warn("no GPU timer queries: stage times are CPU times around glFinish");
    return *holder;
}

// Reports drops and late frames at each rate; fails at the rate the options
// name when more real frames than allowed would drop.
void checkBudgets(Context& ctx, const std::vector<FrameTimes>& times, int multiplier, const std::string& prefix,
                  bool enforce) {
    for (int hz : kRates) {
        const Budget b = budgetAt(times, hz, multiplier);
        ctx.info(
            "%3d Hz x%d: real frame %.2f ms, %5.1f%% would drop, %5.1f%% in-between frames late, "
            "%3.0f%% of the GPU time left to the game",
            hz, multiplier, b.realMs, b.dropPercent(), b.latePercent(), 100.0 * b.headroom);
        ctx.metric(prefix + "drops_" + std::to_string(hz) + "hz_pct", b.dropPercent(), "%", true);
        if (hz == ctx.options.failHz && enforce && ctx.options.perfFail) {
            FG_CHECK(b.dropPercent() <= ctx.options.maxDropPercent,
                     "%.1f%% of real frames at x%d would drop at %d Hz (allowed %.1f%%; worst frame %.2f ms against "
                     "a %.2f ms budget)",
                     b.dropPercent(), multiplier, hz, ctx.options.maxDropPercent,
                     Stats::of(column(times, &FrameTimes::total)).worst, b.realMs);
            FG_CHECK(b.latePercent() <= ctx.options.maxDropPercent,
                     "%.1f%% of in-between frames at x%d would show late at %d Hz (allowed %.1f%%)", b.latePercent(),
                     multiplier, hz, ctx.options.maxDropPercent);
        }
    }
}

void pipelineTest(Context& ctx, int multiplier) {
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    ctx.info("%dx%d, scene \"pan\", %d real frames, before: %s", p.width(), p.height(), ctx.options.frames,
             describe(readGpu()).c_str());
    const auto times = runFrames(p, gpuScene("pan"), ctx.options.frames, multiplier);
    FG_REQUIRE(times.size() >= size_t(ctx.options.frames) / 2,
               "only %zu of %d frames gave valid GPU times (disjoint periods)", times.size(), ctx.options.frames);
    for (int s = 0; s < kStages; ++s) printStats(ctx, stageName(s), stageColumn(times, s));
    printStats(ctx, "total", column(times, &FrameTimes::total));
    printStats(ctx, "per phase", column(times, &FrameTimes::worstPhase));
    printStats(ctx, "wall", column(times, &FrameTimes::wall));
    for (int s = 0; s < kStages; ++s) recordStats(ctx, stageName(s), stageColumn(times, s));
    recordStats(ctx, "total", column(times, &FrameTimes::total));
    ctx.metric("worst_ms", Stats::of(column(times, &FrameTimes::total)).worst, "ms", true);
    checkBudgets(ctx, times, multiplier, "", true);
    // The pacing replay reuses these.
    auto& shared = ctx.shared["x" + std::to_string(multiplier) + ".fixed"];
    auto& phase = ctx.shared["x" + std::to_string(multiplier) + ".phase"];
    for (const FrameTimes& t : times) {
        shared.push_back(t.stage[kIngest] + t.stage[kAnalyze] + t.stage[kPresent]);
        phase.push_back(t.stage[kPhases] / (multiplier - 1));
    }
    ctx.info("after: %s", describe(readGpu()).c_str());
}

}  // namespace

FG_TEST(perf, pipeline_x2, "GPU ms per real frame at x2 (each pass, avg/p50/p99/worst) and drops at 60/90/120 Hz") {
    pipelineTest(ctx, 2);
}
FG_TEST(perf, modes, "GPU ms of each stage per real frame at x2 optical flow, x2 and x4 cross-fade and x1") {
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    ctx.info("%dx%d, scene \"pan\", %d real frames each", p.width(), p.height(), ctx.options.frames);
    struct Run {
        const char* key;
        const char* label;
        int multiplier;
        bool crossFade;
    };
    const Run runs[] = {{"x2_flow", "x2 optical flow", 2, false},
                        {"x2_crossfade", "x2 cross-fade", 2, true},
                        {"x4_crossfade", "x4 cross-fade", 4, true},
                        {"x1", "x1 (copy + show)", 1, false}};
    const GpuSceneParams scene = gpuScene("pan");
    int index = 0;
    for (const Run& run : runs) {
        FrameTimes t;
        std::vector<FrameTimes> times;
        for (int i = 0; i < 10; ++i) p.frame(scene, index++, run.multiplier, t, run.crossFade);
        for (int i = 0; i < ctx.options.frames; ++i)
            if (p.frame(scene, index++, run.multiplier, t, run.crossFade)) times.push_back(t);
        const double phases = Stats::of(stageColumn(times, kPhases)).mean;
        const double perPhase = run.multiplier > 1 ? phases / double(run.multiplier - 1) : 0.0;
        ctx.info("%-18s ingest %.3f  analyze %.3f  in-between %.3f (%.3f each)  show %.3f  total %.3f ms", run.label,
                 Stats::of(stageColumn(times, kIngest)).mean, Stats::of(stageColumn(times, kAnalyze)).mean, phases,
                 perPhase, Stats::of(stageColumn(times, kPresent)).mean,
                 Stats::of(column(times, &FrameTimes::total)).mean);
        for (int stage = 0; stage < kStages; ++stage)
            ctx.metric(std::string(run.key) + "_" + stageName(stage) + "_ms", Stats::of(stageColumn(times, stage)).mean,
                       "ms", true);
        ctx.metric(std::string(run.key) + "_total_ms", Stats::of(column(times, &FrameTimes::total)).mean, "ms", true);
    }
}
FG_TEST(perf, pipeline_x3, "the same at x3") { pipelineTest(ctx, 3); }
FG_TEST(perf, pipeline_x4, "the same at x4") { pipelineTest(ctx, 4); }

FG_TEST(perf, scenes, "x2 cost of each kind of picture: pan, camera turn, many objects, grain, still") {
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    for (const char* const* name = gpuSceneNames(); *name; ++name) {
        const auto times = runFrames(p, gpuScene(*name), ctx.options.frames / 2, 2);
        FG_CHECK(!times.empty(), "\"%s\": no valid frame times", *name);
        if (times.empty()) continue;
        const Stats total = Stats::of(column(times, &FrameTimes::total));
        const Stats analyze = Stats::of(stageColumn(times, kAnalyze));
        ctx.info("%-6s total avg %7.3f p99 %7.3f ms (analysis %7.3f ms)", *name, total.mean, total.p99, analyze.mean);
        recordStats(ctx, std::string(*name), column(times, &FrameTimes::total));
        checkBudgets(ctx, times, 2, std::string(*name) + "_", true);
    }
}

FG_TEST(perf, sizes, "x2 cost from 960x544 up to a full 2400x1080 game surface") {
    const int sizes[][2] = {{960, 544}, {1280, 720}, {1600, 720}, {1920, 864}, {2400, 1080}};
    for (const auto& size : sizes) {
        std::unique_ptr<Pipeline> holder;
        Pipeline& p = start(ctx, holder, size[0], size[1]);
        const auto times = runFrames(p, gpuScene("pan"), ctx.options.frames / 2, 2);
        if (times.empty()) {
            FG_CHECK(false, "%dx%d: no valid frame times", size[0], size[1]);
            continue;
        }
        const Stats total = Stats::of(column(times, &FrameTimes::total));
        const Budget b = budgetAt(times, ctx.options.failHz, 2);
        const double mpix = size[0] * size[1] / 1e6;
        ctx.info("%4dx%-4d %5.2f MP: avg %7.3f p99 %7.3f ms (%.2f ms/MP), %4.1f%% drops at %d Hz", size[0], size[1],
                 mpix, total.mean, total.p99, total.mean / mpix, b.dropPercent(), ctx.options.failHz);
        const std::string key = std::to_string(size[0]) + "x" + std::to_string(size[1]);
        recordStats(ctx, key, column(times, &FrameTimes::total));
        // Only the configured size is held to the drop budget; larger ones
        // show where the phone runs out.
        if (b.dropPercent() > ctx.options.maxDropPercent)
            ctx.info("         %s does not fit x2 at %d Hz", key.c_str(), ctx.options.failHz);
    }
}

FG_TEST(perf, hw_motion, "analysis cost with the GPU's hardware motion estimation against the shader search") {
    Env& env = ctx.gl();
    if (!env.hasGl("GL_QCOM_motion_estimation")) ctx.skip("GL_QCOM_motion_estimation not offered by this GPU");
    double analyze[2] = {};
    for (int hw = 0; hw < 2; ++hw) {
        gHardwareMotion = hw == 1;
        std::unique_ptr<Pipeline> holder;
        Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
        const auto times = runFrames(p, gpuScene("pan"), ctx.options.frames / 2, 2);
        gHardwareMotion = false;
        FG_REQUIRE(!times.empty(), "no valid frame times");
        analyze[hw] = Stats::of(stageColumn(times, kAnalyze)).mean;
        recordStats(ctx, hw ? "hardware_analyze" : "shader_analyze", stageColumn(times, kAnalyze));
        checkBudgets(ctx, times, 2, hw ? "hardware_" : "shader_", hw == 1);
    }
    ctx.info("analysis: shader search %.3f ms, hardware motion %.3f ms", analyze[0], analyze[1]);
}

FG_TEST(perf, first_frame, "the hitch when generation starts: first generated frame against the steady ones") {
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    const double initMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    FrameTimes first, second;
    p.frame(gpuScene("pan"), 0, 2, first);   // ingest only, allocates the ring
    p.frame(gpuScene("pan"), 1, 2, second);  // first pair: analysis textures, first dispatches
    const auto steady = runFrames(p, gpuScene("pan"), 30, 2, 2, 2);
    FG_REQUIRE(!steady.empty(), "no valid frame times");
    const double median = Stats::of(column(steady, &FrameTimes::wall)).p50;
    ctx.info("setup %.1f ms; first frame %.1f ms, first generated %.1f ms, steady %.1f ms (wall, glFinish included)",
             initMs, first.wall, second.wall, median);
    ctx.metric("setup_ms", initMs, "ms", true);
    ctx.metric("first_generated_ms", second.wall, "ms", true);
    const double refresh = 1000.0 / ctx.options.failHz;
    if (second.wall > 4 * refresh)
        ctx.warn("the first generated frame takes %.1f ms: %d refreshes at %d Hz", second.wall,
                 int(second.wall / refresh), ctx.options.failHz);
}

FG_TEST(perf, resize, "the hitch when the game changes its resolution mid-run") {
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    const auto before = runFrames(p, gpuScene("pan"), 30, 2);
    FG_REQUIRE(!before.empty(), "no valid frame times");
    // The game drops to a smaller surface (a dynamic-resolution game).
    std::unique_ptr<Pipeline> smaller;
    Pipeline& q = start(ctx, smaller, ctx.options.perfWidth * 3 / 4, ctx.options.perfHeight * 3 / 4);
    (void)q;
    // Resize inside one engine: feed the first engine a frame of another size
    // the way ingest() sees a new reader buffer size.
    const auto t0 = std::chrono::steady_clock::now();
    p.gpu().ingest(q.source().external(), q.width(), q.height());
    glFinish();
    const double reallocMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    FG_CHECK(!p.gpu().hasPair(), "a pair of two different sizes would be interpolated");
    p.gpu().ingest(q.source().external(), q.width(), q.height());
    FG_CHECK(p.gpu().hasPair(), "no pair after two frames at the new size");
    ctx.info("reallocating at the new size: %.1f ms (steady frame %.1f ms)", reallocMs,
             Stats::of(column(before, &FrameTimes::wall)).p50);
    ctx.metric("realloc_ms", reallocMs, "ms", true);
}

FG_TEST(perf, cpu_overhead, "CPU time the presenter thread spends per real frame beyond the GPU work") {
    std::unique_ptr<Pipeline> holder;
    Pipeline& p = start(ctx, holder, ctx.options.perfWidth, ctx.options.perfHeight);
    const auto times = runFrames(p, gpuScene("pan"), ctx.options.frames / 2, 2);
    FG_REQUIRE(!times.empty(), "no valid frame times");
    std::vector<double> overhead;
    for (const FrameTimes& t : times) overhead.push_back(std::max(0.0, t.wall - t.total));
    printStats(ctx, "wall-GPU", overhead);
    recordStats(ctx, "overhead", overhead);
}
