// What the in-between frames look like, against scenes whose true in-between
// frame is known: one test per scene of the host quality check, plus still
// pictures, a scene cut, the HUD and the real frame, which must come out
// exactly. Scores are PSNR in dB (higher is closer to the truth).
#include "cpu_motion.h"
#include "cpu_scenes.h"
#include "engine_stubs.h"
#include "env.h"
#include "fgtest.h"
#include "pipeline.h"
#include "source.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

using namespace fgtest;

namespace {

// Llvmpipe computes in full precision; the phone's GPU may not (mediump), so
// the documented host scores get this much slack.
constexpr double kDocumentedSlack = 2.0;
// Generated frames may not score below showing the nearest real frame again
// (what the engine's hold does) by more than this.
constexpr double kNearestSlack = 1.0;
// An exact copy, allowing for the 8-bit rounding of a sampled texel.
constexpr double kExact = 45.0;

struct Run {
    int width = 0, height = 0;
    Image f0, f1;
    bool flip = false;  // engine output is bottom row first
};

struct Engine {
    Env& env;
    framegen::Gpu gpu;
    std::unique_ptr<FrameSource> source;
    bool ready = false;
    explicit Engine(Env& e) : env(e) {}
    ~Engine() {
        if (ready) gpu.release();
    }
};

void startEngine(Context& ctx, Engine& engine, int width, int height) {
    std::string error;
    FG_REQUIRE(engine.env.ensureSurface(width, height), "no %dx%d pbuffer", width, height);
    FG_REQUIRE(engine.gpu.init(true) && engine.gpu.interpolationAvailable(), "Gpu::init(true) failed");
    engine.ready = true;
    engine.source = FrameSource::create(engine.env, ctx.options.source, width, height, error);
    FG_REQUIRE(engine.source, "frame source: %s", error.c_str());
}

// Feeds the pair and estimates motion; finds the output's row order.
void feed(Context& ctx, Engine& engine, Run& run) {
    engine.source->upload(run.f0);
    FG_REQUIRE(engine.gpu.ingest(engine.source->external(), run.width, run.height), "ingest of frame 0 failed");
    engine.source->upload(run.f1);
    FG_REQUIRE(engine.gpu.ingest(engine.source->external(), run.width, run.height), "ingest of frame 1 failed");
    FG_REQUIRE(engine.gpu.hasPair(), "no pair after two frames (size %dx%d not interpolated)", run.width, run.height);
    engine.gpu.drawCurrent(run.width, run.height);
    const Image out = engine.env.read(run.width, run.height);
    run.flip = psnr(run.f1, out, run.width, run.height, true) > psnr(run.f1, out, run.width, run.height, false);
    engine.gpu.analyze();
}

Image phase(Engine& engine, const Run& run, float t) {
    engine.gpu.drawPhase(t, run.width, run.height);
    return engine.env.read(run.width, run.height);
}

std::string slug(const std::string& name) {
    std::string words, s;
    for (char c : name) words += c == '+' ? std::string(" and ") : std::string(1, c);
    for (char c : words) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            s += char(std::tolower(static_cast<unsigned char>(c)));
        else if (!s.empty() && s.back() != '_')
            s += '_';
    }
    while (!s.empty() && s.back() == '_') s.pop_back();
    return s;
}

void sceneTest(Context& ctx, const std::string& name, bool hardwareMotion) {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    Scene scene;
    for (const Scene& s : qualityScenes(W, H))
        if (s.name == name) scene = s;
    if (hardwareMotion && !env.hasGl("GL_QCOM_motion_estimation"))
        ctx.skip("GL_QCOM_motion_estimation not offered by this GPU");
    gHardwareMotion = hardwareMotion;
    struct Reset {
        ~Reset() { gHardwareMotion = false; }
    } reset;

    Engine engine(env);
    startEngine(ctx, engine, W, H);
    Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
    feed(ctx, engine, run);
    const auto hud = hudMask(W, H);

    const int phases = 4;  // x4, as the host check
    double sum = 0, sumBlend = 0, sumNearest = 0, sumObject = 0, worstHud = 99;
    int objectPhases = 0;
    for (int p = 1; p < phases; ++p) {
        const float t = float(p) / phases;
        const Image out = phase(engine, run, t);
        const Image& nearest = t < 0.5f ? run.f0 : run.f1;
        if (scene.cut) {
            // A cut is held: the nearer real frame, not a cross-fade.
            const double q = psnr(nearest, out, W, H, run.flip);
            ctx.info("t=%.2f nearest real frame %.2f dB", t, q);
            FG_CHECK(q >= kExact, "scene cut at t=%.2f: not held (%.2f dB from the nearer real frame, want >= %.0f)", t,
                     q, kExact);
            sum += q;
            continue;
        }
        const Image truth = render(scene, t, W, H);
        const double q = psnr(truth, out, W, H, run.flip);
        const double b = psnr(truth, blend(run.f0, run.f1, t), W, H, false);
        const double n = psnr(truth, nearest, W, H, false);
        sum += q;
        sumBlend += b;
        sumNearest += n;
        if (!scene.objects.empty()) {
            const auto mask = objectMask(scene, t, W, H);
            const double o = psnr(truth, out, W, H, run.flip, &mask);
            if (o >= 0) {
                sumObject += o;
                ++objectPhases;
            }
        }
        if (scene.hud) worstHud = std::min(worstHud, psnr(truth, out, W, H, run.flip, &hud));
        ctx.info("t=%.2f %6.2f dB (blend %6.2f, nearest %6.2f)", t, q, b, n);
    }
    const double mean = sum / (phases - 1);
    const std::string key = hardwareMotion ? "psnr_hw" : "psnr";
    ctx.metric(key, mean, "dB", false);
    if (scene.cut) return;

    const double nearest = sumNearest / (phases - 1), blended = sumBlend / (phases - 1);
    ctx.info(
        "mean %.2f dB (blend %.2f, nearest %.2f)%s", mean, blended, nearest,
        objectPhases ? (", objects " + std::to_string(sumObject / objectPhases).substr(0, 5) + " dB").c_str() : "");
    if (objectPhases) ctx.metric(key + "_objects", sumObject / objectPhases, "dB", false);

    if (name == "still") {
        FG_CHECK(mean >= kExact, "a still picture changed: %.2f dB from itself (want >= %.0f)", mean, kExact);
    } else {
        FG_CHECK(mean >= nearest - kNearestSlack,
                 "in-between frames score %.2f dB, worse than repeating the nearest real frame (%.2f dB)", mean,
                 nearest);
    }
    if (scene.documented > 0 && W == 960 && H == 544 && !hardwareMotion) {
        FG_CHECK(mean >= scene.documented - kDocumentedSlack,
                 "%.2f dB, below the documented %.2f dB (allowed down to %.2f)", mean, scene.documented,
                 scene.documented - kDocumentedSlack);
    }
    if (scene.hud)
        FG_CHECK(worstHud >= kExact, "the static HUD was not kept exactly: %.2f dB (want >= %.0f)", worstHud, kExact);

    // The real frame is presented unchanged.
    engine.gpu.drawCurrent(W, H);
    const double real = psnr(run.f1, env.read(W, H), W, H, run.flip);
    FG_CHECK(real >= kExact, "the real frame was changed when presented: %.2f dB", real);
}

// One test per scene, in the scene list's order.
const bool registered = [] {
    for (const Scene& s : qualityScenes(960, 544)) {
        const std::string name = s.name;
        add("quality", slug(name), "in-between frames of \"" + name + "\" against the true frames",
            [name](Context& ctx) { sceneTest(ctx, name, false); });
    }
    for (const char* name : {"pan+object+HUD", "fast pan", "turn 6 deg/frame", "random shapes 20"}) {
        const std::string n = name;
        add("quality", "hw_motion_" + slug(n), "\"" + n + "\" with the GPU's hardware motion estimation",
            [n](Context& ctx) { sceneTest(ctx, n, true); });
    }
    return true;
}();

}  // namespace

FG_TEST(quality, phase_sweep,
        "every phase from 1/16 to 15/16 beats or matches the nearest real frame, both ways alike") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const Scene scene = qualityScenes(W, H)[0];  // pan + object + HUD
    Engine engine(env);
    startEngine(ctx, engine, W, H);
    Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
    feed(ctx, engine, run);
    std::vector<double> scores(16, 0.0);
    double worst = 99;
    for (int p = 1; p < 16; ++p) {
        const float t = p / 16.f;
        const Image truth = render(scene, t, W, H);
        const double q = psnr(truth, phase(engine, run, t), W, H, run.flip);
        const double n = psnr(truth, t < 0.5f ? run.f0 : run.f1, W, H, false);
        scores[size_t(p)] = q;
        worst = std::min(worst, q);
        ctx.info("t=%5.3f %6.2f dB (nearest %6.2f)", t, q, n);
        FG_CHECK(q >= n - kNearestSlack, "t=%.3f: %.2f dB, below the nearest real frame (%.2f dB)", t, q, n);
    }
    for (int p = 1; p < 8; ++p)
        FG_CHECK(std::fabs(scores[size_t(p)] - scores[size_t(16 - p)]) <= 3.0,
                 "t=%d/16 and t=%d/16 differ by %.2f dB: motion is not split evenly between the two frames", p, 16 - p,
                 std::fabs(scores[size_t(p)] - scores[size_t(16 - p)]));
    ctx.metric("worst_psnr", worst, "dB", false);
}

FG_TEST(quality, repeated_pair,
        "the same pair gives the same in-between frame every time once the camera model of a pair before is there") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const Scene scene = qualityScenes(W, H)[1];  // fast pan
    Engine engine(env);
    startEngine(ctx, engine, W, H);
    Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
    // The search starts from the camera model of the pair before, so the first
    // pair of all, which has none, may come out a little different.
    feed(ctx, engine, run);
    feed(ctx, engine, run);
    const Image first = phase(engine, run, 0.5f);
    for (int i = 0; i < 3; ++i) {
        feed(ctx, engine, run);
        const Image again = phase(engine, run, 0.5f);
        const double q = psnr(first, again, W, H, false);
        FG_CHECK(q >= kExact, "run %d differs from the second: %.2f dB", i + 3, q);
    }
}

FG_TEST(quality, camera_turns_back, "a camera that suddenly turns back is followed as well as one never seen before") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    Scene scene;
    for (const Scene& s : qualityScenes(W, H))
        if (s.name == "turn 30 deg/frame") scene = s;
    const Image truth = render(scene, 0.5f, W, H);
    double scores[2];
    for (const bool before : {false, true}) {
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
        if (before) {
            Run back{W, H, run.f1, run.f0};
            feed(ctx, engine, back);
        }
        feed(ctx, engine, run);
        scores[before] = psnr(truth, phase(engine, run, 0.5f), W, H, run.flip);
    }
    ctx.info("first pair %.2f dB, after a turn the other way %.2f dB", scores[0], scores[1]);
    ctx.metric("psnr", scores[1], "dB", false);
    FG_CHECK(scores[1] >= scores[0] - 1.0, "%.2f dB after a turn the other way, %.2f dB without", scores[1], scores[0]);
}

// A flat square turning where it stands, as on the app's test screen. Where its corners were taken for
// background, the picture was both game frames seen through each other.
FG_TEST(quality, hw_motion_turning_square, "a turning square is one square, not two seen through each other") {
    Env& env = ctx.gl();
    if (!env.hasGl("GL_QCOM_motion_estimation")) ctx.skip("GL_QCOM_motion_estimation not offered by this GPU");
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    constexpr int kShape = 220, kBack = 20;
    const auto square = [&](float angle) {
        Image out(size_t(W) * H * 4, 255);
        const float half = H / 6.f, c = std::cos(angle), s = std::sin(angle);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float dx = x + 0.5f - W / 2.f, dy = y + 0.5f - H / 2.f;
                const float away = std::max(std::fabs(dx * c + dy * s), std::fabs(dy * c - dx * s)) - half;
                const float cover = std::clamp(0.5f - away, 0.f, 1.f);
                for (int i = 0; i < 3; ++i)
                    out[(size_t(y) * W + x) * 4 + i] = static_cast<Image::value_type>(kBack + cover * (kShape - kBack));
            }
        return out;
    };
    gHardwareMotion = true;
    struct Reset {
        ~Reset() { gHardwareMotion = false; }
    } reset;
    for (const int degrees : {10, 15, 25}) {
        const float turn = float(degrees) * 3.14159265f / 180.f;
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run run{W, H, square(0.2f), square(0.2f + turn)};
        feed(ctx, engine, run);
        const Image halfway = phase(engine, run, 0.5f), mixed = blend(run.f0, run.f1, 0.5f);
        const auto between = [&](const Image& image) {  // neither the square nor what is behind it
            int count = 0;
            for (size_t p = 0; p < image.size(); p += 4) count += image[p] > kBack + 40 && image[p] < kShape - 40;
            return count;
        };
        const int seen = between(halfway), both = between(mixed);
        ctx.info("%d degrees a frame: %d half-transparent pixels, %d in a plain blend", degrees, seen, both);
        ctx.metric("ghost_" + std::to_string(degrees), seen, "px", true);
        FG_CHECK(seen < both / 3, "%d degrees a frame: %d half-transparent pixels, %d in a plain blend", degrees, seen,
                 both);
    }
}

// Frame blending where the game fills the display: one picture a refresh, against the true
// average of the time between the two game frames (what a camera's open shutter sees).
FG_TEST(quality, merged_refresh, "frames merged into the real frame's refresh give the blur of the whole refresh") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const auto hud = hudMask(W, H);
    constexpr int kMoments = 32;
    double gained = 0;
    int count = 0;
    for (const char* name : {"pan+object+HUD", "fast pan", "turn 6 deg/frame", "random shapes 20"}) {
        Scene scene;
        for (const Scene& s : qualityScenes(W, H))
            if (s.name == name) scene = s;
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
        feed(ctx, engine, run);
        std::vector<float> sum(run.f1.size(), 0.f);
        for (int i = 1; i <= kMoments; ++i) {
            const Image moment = render(scene, float(i) / kMoments, W, H);
            for (size_t p = 0; p < sum.size(); ++p) sum[p] += float(moment[p]);
        }
        Image truth(sum.size());
        for (size_t p = 0; p < sum.size(); ++p) truth[p] = static_cast<Image::value_type>(sum[p] / kMoments + 0.5f);
        for (const int parts : {3, 5}) {
            double scores[2];
            Image out;
            for (const bool filled : {false, true}) {
                for (int part = 1; part <= parts; ++part) {  // as Session::show draws them
                    engine.gpu.setWeight(1.f / float(part));
                    if (part == parts)
                        engine.gpu.drawCurrent(W, H);
                    else
                        engine.gpu.drawPhase(
                            std::min(1.f + framegen::Extras::mergeOffset(part, parts, 1.f, filled), 1.f), W, H);
                }
                engine.gpu.setWeight(1.f);
                out = env.read(W, H);
                scores[filled] = psnr(truth, out, W, H, run.flip);
            }
            const double alone = psnr(truth, run.f1, W, H, false);
            ctx.info("%-18s %d merged: %.2f dB, laid around the refresh %.2f, the real frame alone %.2f", name, parts,
                     scores[1], scores[0], alone);
            FG_CHECK(scores[1] >= scores[0] + 1.0 && scores[1] >= alone + 1.0,
                     "\"%s\", %d merged: %.2f dB, around the refresh %.2f, the real frame alone %.2f", name, parts,
                     scores[1], scores[0], alone);
            if (scene.hud) {
                const double kept = psnr(truth, out, W, H, run.flip, &hud);
                FG_CHECK(kept >= 40.0, "the static HUD changed: %.2f dB", kept);
            }
            gained += scores[1] - scores[0];
            ++count;
        }
    }
    ctx.metric("gain", gained / count, "dB", false);
}

// Past the newest frame (setGuessAhead): the truth is a frame the engine has not
// seen yet. Every scene starts a frame before the pair, as a running game does.
FG_TEST(quality, guess_ahead, "pictures guessed past the newest frame beat showing it again") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const auto hud = hudMask(W, H);
    double guessed = 0, held = 0;
    int count = 0;
    for (const Scene& scene : qualityScenes(W, H)) {
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run before{W, H, render(scene, -1.f, W, H), render(scene, 0.f, W, H)};
        feed(ctx, engine, before);
        Run run{W, H, before.f1, render(scene, 1.f, W, H)};
        engine.source->upload(run.f1);
        FG_REQUIRE(engine.gpu.ingest(engine.source->external(), W, H), "ingest failed");
        engine.gpu.analyze();
        run.flip = before.flip;
        for (const float ahead : {0.25f, 0.5f}) {
            const Image out = phase(engine, run, 1.f + ahead);
            if (scene.cut || scene.name == "still") {
                const double q = psnr(run.f1, out, W, H, run.flip);
                FG_CHECK(q >= kExact, "\"%s\": %.2f dB from the newest frame, which nothing goes on from",
                         scene.name.c_str(), q);
                continue;
            }
            const Image truth = render(scene, 1.f + ahead, W, H);
            const double q = psnr(truth, out, W, H, run.flip), n = psnr(truth, run.f1, W, H, false);
            FG_CHECK(q >= n - 0.5, "\"%s\" %.2f ahead: %.2f dB, below the newest frame (%.2f dB)", scene.name.c_str(),
                     ahead, q, n);
            if (scene.hud) {
                const double kept = psnr(truth, out, W, H, run.flip, &hud);
                FG_CHECK(kept >= kExact, "\"%s\" %.2f ahead: the static HUD moved, %.2f dB", scene.name.c_str(), ahead,
                         kept);
            }
            if (ahead < 0.5f) continue;
            guessed += q;
            held += n;
            ++count;
        }
    }
    guessed /= count;
    held /= count;
    ctx.info("half a game frame ahead: %.2f dB on average, the newest frame again %.2f", guessed, held);
    ctx.metric("psnr", guessed, "dB", false);
    FG_CHECK(guessed >= held + 4.0, "%.2f dB on average, the newest frame again %.2f", guessed, held);
}

FG_TEST(quality, guess_ahead_twice, "a game that shows every picture twice gets no guesses: they would jump back") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    for (const char* name : {"pan+object+HUD", "turn 6 deg/frame", "random shapes 20"}) {
        Scene scene;
        for (const Scene& s : qualityScenes(W, H))
            if (s.name == name) scene = s;
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run run{W, H, render(scene, 0.f, W, H), render(scene, 0.f, W, H)};
        feed(ctx, engine, run);
        const bool flip = run.flip;
        for (int frame = 1; frame <= 4; ++frame) {
            run.f1 = render(scene, float((frame + 1) / 2), W, H);
            engine.source->upload(run.f1);
            FG_REQUIRE(engine.gpu.ingest(engine.source->external(), W, H), "ingest failed");
            engine.gpu.analyze();
            const double q = psnr(run.f1, phase(engine, run, 1.5f), W, H, flip);
            FG_CHECK(q >= kExact, "\"%s\", frame %d: %.2f dB from the newest frame", name, frame, q);
        }
    }
}

// What CameraMotion decides from: Gpu::takeStill() of one pair per scene.
FG_TEST(quality, camera_stands, "the share of the picture that stands still tells a still camera from a moving one") {
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const auto share = [&](const Image& f0, const Image& f1) {
        Engine engine(env);
        startEngine(ctx, engine, W, H);
        Run run{W, H, f0, f1};
        feed(ctx, engine, run);
        FG_CHECK(engine.gpu.takeStill() < 0.f, "a pair nobody asked to count was counted");
        engine.gpu.analyze(true);
        glFinish();
        const float still = engine.gpu.takeStill();
        FG_CHECK(still >= 0.f && engine.gpu.takeStill() < 0.f, "the count did not come once");
        // More pairs than there is room for, read by nobody: none may wait.
        for (int i = 0; i < 12; ++i) engine.gpu.analyze(true);
        glFinish();
        int results = 0;
        for (float again; (again = engine.gpu.takeStill()) >= 0.f; ++results)
            FG_CHECK(std::fabs(again - still) < 0.01f, "%.2f, then %.2f for the same pair", still, again);
        FG_CHECK(results >= (engine.gpu.canSearch() ? 1 : 2) && results <= 12, "%d results kept", results);
        return still;
    };
    int moving = 0, standing = 0;
    for (const Scene& scene : qualityScenes(W, H)) {
        const bool moves = scene.bvx != 0 || scene.bvy != 0 || scene.turning() || scene.zoom != 0;
        // Shapes all over the picture leave little of the background to see, and
        // a flat one has no detail.
        if (scene.cut || scene.flatBackground || scene.name.rfind("random", 0) == 0) continue;
        const float still = share(render(scene, 0.f, W, H), render(scene, 1.f, W, H));
        ctx.info("%-26s %3.0f%% stands still", scene.name.c_str(), 100 * still);
        if (moves)
            FG_CHECK(still < framegen::CameraMotion::kMoves, "\"%s\" counts as a still camera: %.2f",
                     scene.name.c_str(), still);
        else
            FG_CHECK(still > framegen::CameraMotion::kStands, "\"%s\" counts as a moving camera: %.2f",
                     scene.name.c_str(), still);
        ++(moves ? moving : standing);
    }
    FG_CHECK(moving >= 10 && standing >= 3, "%d scenes with a moving camera and %d with a still one", moving, standing);
    // Nothing to see: no reason to guess.
    const Image black(size_t(W) * H * 4, 0);
    FG_CHECK(share(black, black) == 1.f, "a black picture moves");
}

FG_TEST(quality, sources_agree, "an AHardwareBuffer frame and a GL texture frame give the same in-between frame") {
    Env& env = ctx.gl();
#ifndef __ANDROID__
    ctx.skip("AHardwareBuffer is Android only");
#endif
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const Scene scene = qualityScenes(W, H)[0];
    Image results[2];
    int i = 0;
    for (const char* kind : {"gltex", "ahb"}) {
        Engine engine(env);
        std::string error;
        FG_REQUIRE(env.ensureSurface(W, H) && engine.gpu.init(true), "Gpu::init failed");
        engine.ready = true;
        engine.source = FrameSource::create(env, kind, W, H, error);
        FG_REQUIRE(engine.source, "%s: %s", kind, error.c_str());
        Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
        feed(ctx, engine, run);
        results[i++] = phase(engine, run, 0.5f);
    }
    const double q = psnr(results[0], results[1], W, H, false);
    ctx.info("gltex vs ahb: %.2f dB", q);
    FG_CHECK(q >= 40.0, "the frame source changes the result: %.2f dB apart", q);
}

// The search for motion on the CPU (cpu_motion.h).

float fromHalf(uint16_t half) {
    const int exponent = half >> 10 & 31, mantissa = half & 1023;
    const float size =
        exponent == 0 ? std::ldexp(float(mantissa), -24) : std::ldexp(float(mantissa | 1024), exponent - 25);
    return half & 0x8000 ? -size : size;
}

FG_TEST(quality, cpu_motion, "the CPU's search finds how far a picture has moved, at any size") {
    if (!framegen::kCpuMotion) ctx.skip("the CPU searches on 64-bit ARM only");
    // Smooth noise: detail at every place, none of it twice.
    const auto noise = [](int x, int y) {
        const auto corner = [](int cx, int cy) {
            uint32_t v = uint32_t(cx) * 0x9e3779b1u ^ uint32_t(cy) * 0x85ebca77u;
            v = (v ^ v >> 15) * 0x7feb352du;
            return float((v ^ v >> 13) & 255);
        };
        const int cx = x >> 2, cy = y >> 2;
        const float fx = float(x & 3) / 4.f, fy = float(y & 3) / 4.f;
        return uint8_t((corner(cx, cy) * (1 - fx) + corner(cx + 1, cy) * fx) * (1 - fy) +
                       (corner(cx, cy + 1) * (1 - fx) + corner(cx + 1, cy + 1) * fx) * fy);
    };
    framegen::Crew crew(1);
    for (const auto& size : {std::pair<int, int>{960, 544}, {1189, 541}, {270, 142}, {66, 90}}) {
        const int W = size.first / 2, H = size.second / 2, stride = W + 13;
        framegen::CpuMotion motion;
        motion.resize(size.first, size.second);
        const auto take = [&](int index, int atX, int atY) {
            std::vector<uint8_t> luma(size_t(stride * H));
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) luma[size_t(y * stride + x)] = noise(x - atX + 5000, y - atY + 5000);
            motion.take(index, luma.data(), stride, crew);
        };
        for (const auto& shift : {std::pair<int, int>{0, 0}, {3, -2}, {-11, 6}, {40, 21}}) {
            const int dx = shift.first, dy = shift.second;
            if (std::abs(dx) * 4 > W || std::abs(dy) * 4 > H) continue;
            take(0, 0, 0);
            take(2, dx, dy);
            const auto& found = motion.analyze(0, 2, false, crew);
            const int across = (W + 7) / 8, down = (H + 7) / 8;
            int right = 0, all = 0;
            for (int by = 0; by < down; ++by) {
                for (int bx = 0; bx < across; ++bx) {
                    // Blocks that are whole in both pictures, whichever way.
                    const int left = bx * 8 - std::abs(dx), top = by * 8 - std::abs(dy);
                    if (left < 0 || top < 0 || bx * 8 + 8 + std::abs(dx) > W || by * 8 + 8 + std::abs(dy) > H) continue;
                    const uint16_t *f = &found.forward[size_t(by * across + bx) * 4],
                                   *b = &found.backward[size_t(by * across + bx) * 4];
                    right += std::fabs(fromHalf(f[0]) - float(dx)) <= 0.125f &&
                             std::fabs(fromHalf(f[1]) - float(dy)) <= 0.125f &&
                             std::fabs(fromHalf(b[0]) + float(dx)) <= 0.125f &&
                             std::fabs(fromHalf(b[1]) + float(dy)) <= 0.125f;
                    ++all;
                }
            }
            FG_CHECK(all > 0 && right >= all * 97 / 100, "%dx%d moved by %d, %d: %d of %d blocks found it", W, H, dx,
                     dy, right, all);
            // What comes in at the edges of a tiny picture changes its brightness.
            FG_CHECK(found.stats[0] == 0.f && (!found.faded || W < 64),
                     "%dx%d moved by %d, %d: taken for a cut or a fade", W, H, dx, dy);
            FG_CHECK((found.standing > 0.9f) == (dx == 0 && dy == 0), "%dx%d moved by %d, %d: %.2f of it stands still",
                     W, H, dx, dy, found.standing);
        }
    }
}

FG_TEST(quality, cpu_search, "in-between frames from the CPU's search are as good as from the GPU's") {
    if (!framegen::kCpuMotion) ctx.skip("the CPU searches on 64-bit ARM only");
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    searchOnCpu(true);
    double sum[2] = {};
    int count = 0;
    for (const char* name : {"pan+object+HUD", "fast pan", "two objects crossing", "turn 6 deg/frame",
                             "turn 15 + edge object", "random shapes 20", "zoom in", "still"}) {
        Scene scene;
        for (const Scene& s : qualityScenes(W, H))
            if (s.name == name) scene = s;
        Run run{W, H, render(scene, 0.f, W, H), render(scene, 1.f, W, H)};
        const Image truth = render(scene, 0.5f, W, H);
        double q[2];
        for (const bool cpu : {false, true}) {
            Engine engine(env);
            startEngine(ctx, engine, W, H);
            engine.gpu.setCpuSearch(cpu);
            feed(ctx, engine, run);
            FG_REQUIRE(engine.gpu.canSearch() == cpu, "the CPU cannot search here");
            sum[cpu] += q[cpu] = psnr(truth, phase(engine, run, 0.5f), W, H, run.flip);
        }
        ctx.info("%-24s %6.2f dB, %6.2f from the GPU's", name, q[1], q[0]);
        FG_CHECK(q[1] >= q[0] - 1.0, "\"%s\": %.2f dB, %.2f from the GPU's search", name, q[1], q[0]);
        ++count;
    }
    FG_CHECK(sum[1] >= sum[0] - 0.2 * count, "%.2f dB on average, %.2f from the GPU's search", sum[1] / count,
             sum[0] / count);
}

FG_TEST(quality, search_changes, "pairs the CPU and the GPU search in turn come out as in a stream of one kind") {
    if (!framegen::kCpuMotion) ctx.skip("the CPU searches on 64-bit ARM only");
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    searchOnCpu(true);
    const std::string stream = "ccgcggcgcc";
    for (const char* name : {"pan+object+HUD", "turn 6 deg/frame"}) {
        Scene scene;
        for (const Scene& s : qualityScenes(W, H))
            if (s.name == name) scene = s;
        Engine mixed(env), cpu(env), gpu(env);
        for (Engine* engine : {&mixed, &cpu, &gpu}) startEngine(ctx, *engine, W, H);
        gpu.gpu.setCpuSearch(false);
        Run run{W, H, {}, {}};
        for (size_t i = 0; i <= stream.size(); ++i) {
            const Image frame = render(scene, float(i), W, H);
            double q[3];
            int k = 0;
            for (Engine* engine : {&mixed, &cpu, &gpu}) {
                engine->source->upload(frame);
                FG_REQUIRE(engine->gpu.ingest(engine->source->external(), W, H), "ingest failed");
                if (i == 0) continue;
                if (engine == &mixed) mixed.gpu.setCpuSearch(stream[i - 1] == 'c');
                engine->gpu.analyze();
                const Image out = phase(*engine, run, 0.5f), truth = render(scene, float(i) - 0.5f, W, H);
                q[k++] = std::max(psnr(truth, out, W, H, true), psnr(truth, out, W, H, false));
            }
            if (i == 0) continue;
            FG_CHECK(q[0] >= std::min(q[1], q[2]) - 0.5,
                     "\"%s\", pair %zu (%c): %.2f dB, %.2f all on the CPU, %.2f all on the GPU", name, i, stream[i - 1],
                     q[0], q[1], q[2]);
        }
    }
}

// As the presenter does: the game's next frame is copied, and its motion
// searched, while the pair before it is still on show.
FG_TEST(quality, search_ahead, "a pair searched while the one before it is shown comes out the same") {
    if (!framegen::kCpuMotion) ctx.skip("the CPU searches on 64-bit ARM only");
    Env& env = ctx.gl();
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    searchOnCpu(true);
    constexpr int kFrames = 8, kLate = 3, kDropped = 5;
    const struct {
        const char* name;
        float darker;  // a frame, of the first one's brightness
    } cases[] = {{"pan+object+HUD", 0.f}, {"turn 6 deg/frame", 0.f}, {"pan+object+HUD", 0.1f}};
    for (const auto& [name, darker] : cases) {
        Scene scene;
        for (const Scene& s : qualityScenes(W, H))
            if (s.name == name) scene = s;
        Engine plain(env), ahead(env), onGpu(env);
        for (Engine* engine : {&plain, &ahead, &onGpu}) startEngine(ctx, *engine, W, H);
        onGpu.gpu.setCpuSearch(false);
        Image frames[kFrames];
        const auto picture = [&, darker = darker](float at) {
            Image out = render(scene, at, W, H);
            if (darker > 0.f)
                for (auto& value : out) value = uint8_t(float(value) * (1.f - darker * at) + 0.5f);
            return out;
        };
        for (int i = 0; i < kFrames; ++i) frames[i] = picture(float(i));
        const auto copy = [&](Engine& engine, int i) {
            engine.source->upload(frames[i]);
            FG_REQUIRE(engine.gpu.prepare(engine.source->external(), W, H), "prepare failed");
        };
        for (Engine* engine : {&plain, &onGpu}) {
            copy(*engine, 0);
            engine->gpu.advance();
        }
        copy(ahead, 0);
        ahead.gpu.advance();
        copy(ahead, 1);
        FG_CHECK(ahead.gpu.wantsPack(), "the first pair is not searched ahead");
        ahead.gpu.pack();
        Run run{W, H, {}, {}};
        for (int i = 1; i < kFrames; ++i) {
            for (Engine* engine : {&plain, &onGpu}) {
                copy(*engine, i);
                engine->gpu.advance();
                engine->gpu.analyze();
            }
            const Image wanted = phase(i == kDropped ? onGpu : plain, run, 0.5f);

            if (i % 2) ahead.gpu.startSearch();
            ahead.gpu.advance();
            if (i + 1 < kFrames) copy(ahead, i + 1);
            // Its search did not start before the next frame came: the search is
            // that of the next pair, and outlasts this one.
            if (i == kLate) {
                ahead.gpu.dropSearch();
                for (int ms = 0; ms < 1000 && !ahead.gpu.wantsPack(); ++ms)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                ahead.gpu.pack();
                ahead.gpu.startSearch();
                FG_CHECK(!ahead.gpu.searched(), "pair %d has the motion of the next", i);
                ahead.gpu.dropSearch();
                continue;
            }
            if (i == kLate + 1)
                FG_CHECK(!ahead.gpu.wantsPack(), "the search for pair %d was lost with the pair before", i);
            if (i == kDropped) ahead.gpu.dropSearch();
            ahead.gpu.analyze();
            if (i + 1 < kFrames) {
                FG_CHECK(ahead.gpu.wantsPack(), "pair %d is not searched ahead", i + 1);
                ahead.gpu.pack();
                ahead.gpu.startSearch();
            }
            const Image out = phase(ahead, run, 0.5f);
            const double q = psnr(wanted, out, W, H, false);
            // The GPU stands in for a search that was dropped.
            if (i == kDropped) {
                const Image truth = picture(float(i) - 0.5f);
                const auto score = [&](const Image& picture) {
                    return std::max(psnr(truth, picture, W, H, true), psnr(truth, picture, W, H, false));
                };
                FG_CHECK(score(out) >= score(wanted) - 1.0, "\"%s\", dropped: %.2f dB, %.2f all on the GPU", name,
                         score(out), score(wanted));
            } else {
                FG_CHECK(q >= kExact, "\"%s\", pair %d: %.2f dB from the same pair searched in turn", name, i, q);
            }
            ahead.gpu.drawCurrent(W, H);
            const Image real = env.read(W, H);
            FG_CHECK(std::max(psnr(frames[i], real, W, H, true), psnr(frames[i], real, W, H, false)) >= kExact,
                     "\"%s\", frame %d is not the one on show", name, i);
        }
    }
}
