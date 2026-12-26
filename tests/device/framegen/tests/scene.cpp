// In-between frames made with the game's depth and its picture without the
// HUD (Gpu::ingestScene), against the same frames without them and against
// the truth. No scene may lose by it.
#include "cpu_scenes.h"
#include "engine_stubs.h"
#include "env.h"
#include "fgtest.h"
#include "pipeline.h"
#include "source.h"
#include "../../../../engine/framegen/switches.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

using namespace fgtest;

namespace {

// How much a scene may lose with its depth and HUD known.
constexpr double kMayLose = 0.3;

// What is drawn over the scene, at |s| (0 previous frame, 1 current).
using Hud = std::function<void(Image&, float, int, int)>;

void mixPixel(Image& image, int width, int x, int y, float alpha, float r, float g, float b) {
    unsigned char* p = &image[(size_t(y) * size_t(width) + size_t(x)) * 4];
    const float color[3] = {r, g, b};
    for (int k = 0; k < 3; ++k) p[k] = (unsigned char)std::lround(p[k] * (1.f - alpha) + 255.f * color[k] * alpha);
}
void stripes(Image& image, float, int width, int height) {
    const auto mask = hudMask(width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (mask[size_t(y) * size_t(width) + size_t(x)]) {
                const float v = (x / 3 + y / 9) % 2 ? 0.95f : 0.1f;
                mixPixel(image, width, x, y, 1.f, v, v, v);
            }
}
// See-through panels and round buttons, as touch controls are.
void glass(Image& image, float s, int width, int height) {
    stripes(image, s, width, height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            if (x > width - 300 && x < width - 40 && y > 40 && y < 160)
                mixPixel(image, width, x, y, 0.5f, 0.05f, 0.05f, 0.1f);
            if (x > width - 280 && x < width - 120 && y > 60 && y < 140 && (x / 4 + y / 12) % 3 == 0)
                mixPixel(image, width, x, y, 0.9f, 1, 1, 1);
            for (const int cx : {140, width - 140}) {
                const float r = std::hypot(float(x - cx), float(y - (height - 130)));
                if (r < 80.f) mixPixel(image, width, x, y, r > 72.f ? 0.7f : 0.25f, 1, 1, 1);
            }
        }
}
// A map that turns with the camera: new in every real frame.
void map(Image& image, float s, int width, int height) {
    const float a = 0.35f * (s < 0.5f ? 0.f : 1.f), ca = std::cos(a), sa = std::sin(a);
    for (int y = height - 190; y < height - 30; ++y)
        for (int x = 40; x < 240; ++x) {
            const float u = float(x - 140), v = float(y - (height - 110));
            const float p = u * ca - v * sa, q = u * sa + v * ca;
            const bool road = std::fabs(std::remainder(p, 46.f)) < 5.f || std::fabs(std::remainder(q, 61.f)) < 6.f;
            mixPixel(image, width, x, y, 0.85f, road ? 0.8f : 0.2f, road ? 0.8f : 0.3f, road ? 0.75f : 0.2f);
        }
}
// A dark cover over everything: the capture does not show the frame.
void fade(Image& image, float s, int width, int height) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) mixPixel(image, width, x, y, 0.6f - 0.1f * s, 0, 0, 0);
}

struct Case {
    std::string name;
    Scene scene;
    Hud hud;
    double gains = -kMayLose;  // least gain in dB over the same frames without the scene
};

std::vector<Case> cases(int W, int H) {
    std::vector<Case> all;
    for (Scene scene : qualityScenes(W, H)) {
        if (scene.cut || scene.name == "still") continue;
        const bool hud = scene.hud;
        scene.hud = false;
        all.push_back({scene.name, scene, hud ? Hud(stripes) : Hud()});
    }
    const float sx = W / 960.f, sy = H / 544.f;
    auto obj = [&](float x, float y, float w, float h, float vx, float vy, int seed) {
        return Obj{x * sx, y * sy, w, h, vx, vy, seed};
    };
    Scene a;
    // Layers that pass each other as their distances say.
    a = {};
    a.name = "parallax";
    a.bvx = 4;
    a.objects = {obj(80, 150, 200, 260, -14, 0, 11), obj(560, 180, 220, 240, -14, 0, 17),
                 obj(330, 90, 60, 400, -34, 0, 23), obj(800, 60, 70, 440, -34, 0, 29)};
    all.push_back({a.name, a, glass});
    a = {};
    a.name = "poles";
    a.bvx = 6;
    for (int i = 0; i < 6; ++i)
        a.objects.push_back(obj(90.f + 160.f * i, 40, 12, 420, -48, 0, i % 2 ? 31 + i : -(1 + i)));
    all.push_back({a.name, a, Hud()});
    // The player's car stands still in the picture while the road goes by.
    a = {};
    a.name = "car on a moving road";
    a.bvx = 30;
    a.bvy = 6;
    a.objects = {obj(380, 260, 200, 150, 1, 0, 11)};
    all.push_back({a.name, a, glass});
    a = {};
    a.name = "crossing behind";
    a.bvx = 8;
    a.objects = {obj(150, 200, 160, 140, 52, 0, 21), obj(400, 150, 180, 240, -8, 0, 11)};
    all.push_back({a.name, a, stripes});
    a = {};
    a.name = "pan under glass";
    a.bvx = 24;
    a.bvy = 5;
    a.objects = {obj(300, 220, 180, 130, 44, -7, 11)};
    all.push_back({a.name, a, glass});
    a = {};
    a.name = "turn under glass";
    a.yaw = 6;
    a.pitch = 1;
    a.objects = {obj(400, 260, 170, 130, 2, 0, 11)};
    all.push_back({a.name, a, glass});
    a = {};
    a.name = "pan under a turning map";
    a.bvx = 24;
    a.bvy = 5;
    a.objects = {obj(420, 220, 180, 130, 44, -7, 11)};
    all.push_back({a.name, a, map});
    a = {};
    a.name = "pan during a fade";
    a.bvx = 14;
    a.objects = {obj(300, 220, 180, 130, 30, -7, 11)};
    all.push_back({a.name, a, fade});
    return all;
}

// Reversed depth, the sky at 0; later objects are nearer, and none is flat.
std::vector<float> depthOf(const Scene& scene, float s, int W, int H) {
    std::vector<float> depth(size_t(W) * size_t(H));
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            float d = py < 0.3f * H ? 0.f : 0.0004f * (1.f + py / H);
            for (size_t i = 0; i < scene.objects.size(); ++i) {
                const Obj& o = scene.objects[i];
                const float ox = o.x + o.vx * s, oy = o.y + o.vy * s;
                if (px >= ox && px < ox + o.w && py >= oy && py < oy + o.h)
                    d = 0.002f * std::pow(1.6f, float(std::min(i, size_t(8)))) * (1.f + 0.1f * (px - ox) / o.w) *
                        (1.f + 0.02f * s);
            }
            depth[size_t(y) * size_t(W) + size_t(x)] = d;
        }
    return depth;
}

struct Buffer {
    GLuint name = 0;
    ~Buffer() {
        if (name) glDeleteBuffers(1, &name);
    }
    framegen::SceneFrame fill(const Image& picture, const std::vector<float>& depth, int W, int H) {
        const size_t pixels = size_t(W) * size_t(H);
        std::vector<unsigned char> data(pixels * 8);
        std::memcpy(data.data(), depth.data(), pixels * 4);
        std::memcpy(&data[pixels * 4], picture.data(), pixels * 4);
        if (!name) glGenBuffers(1, &name);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, name);
        glBufferData(GL_SHADER_STORAGE_BUFFER, GLsizeiptr(data.size()), data.data(), GL_DYNAMIC_DRAW);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        framegen::SceneFrame scene;
        scene.buffer = name;
        scene.width = W;
        scene.height = H;
        scene.colorWord = int(pixels);
        return scene;
    }
};

struct Pictures {
    Image scene, shown;
};
Pictures draw(const Case& c, float s, int W, int H) {
    Pictures p;
    p.scene = render(c.scene, s, W, H);
    p.shown = p.scene;
    if (c.hud) c.hud(p.shown, s, W, H);
    return p;
}

// The in-between frames at 1/4, 1/2 and 3/4. |with|: which frames get a scene.
std::vector<Image> generate(Context& ctx, const Case& c, const Pictures (&pair)[2], const bool (&with)[2], int W, int H,
                            bool* flip) {
    Env& env = ctx.gl();
    framegen::Gpu gpu;
    std::string error;
    FG_REQUIRE(env.ensureSurface(W, H) && gpu.init(true) && gpu.interpolationAvailable(), "Gpu::init(true) failed");
    auto source = FrameSource::create(env, ctx.options.source, W, H, error);
    FG_REQUIRE(source, "frame source: %s", error.c_str());
    for (int i = 0; i < 2; ++i) {
        source->upload(pair[i].shown);
        FG_REQUIRE(gpu.ingest(source->external(), W, H), "ingest failed");
        if (!with[i]) continue;
        Buffer buffer;
        FG_REQUIRE(gpu.ingestScene(buffer.fill(pair[i].scene, depthOf(c.scene, float(i), W, H), W, H)),
                   "ingestScene failed");
    }
    gpu.drawCurrent(W, H);
    const Image real = env.read(W, H);
    *flip = psnr(pair[1].shown, real, W, H, true) > psnr(pair[1].shown, real, W, H, false);
    FG_CHECK(psnr(pair[1].shown, real, W, H, *flip) >= 45.0, "the real frame was changed when presented");
    gpu.analyze();
    std::vector<Image> out;
    for (int p = 1; p < 4; ++p) {
        gpu.drawPhase(float(p) / 4.f, W, H);
        out.push_back(env.read(W, H));
    }
    gpu.release();
    return out;
}

void run(Context& ctx, const std::string& name, bool hardwareMotion) {
    Env& env = ctx.gl();
    if (hardwareMotion && !env.hasGl("GL_QCOM_motion_estimation"))
        ctx.skip("the GPU has no GL_QCOM_motion_estimation");
    gHardwareMotion = hardwareMotion;
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    Case c;
    for (Case& each : cases(W, H))
        if (each.name == name) c = each;
    const Pictures pair[2] = {draw(c, 0.f, W, H), draw(c, 1.f, W, H)};
    bool flip = false;
    const auto plain = generate(ctx, c, pair, {false, false}, W, H, &flip);
    const auto known = generate(ctx, c, pair, {true, true}, W, H, &flip);
    gHardwareMotion = false;
    double sum[2] = {}, objects[2] = {};
    int seen = 0;
    for (int p = 1; p < 4; ++p) {
        const float t = float(p) / 4.f;
        const Image truth = draw(c, t, W, H).shown;
        const auto mask = objectMask(c.scene, t, W, H);
        double q[2], o[2];
        for (int k = 0; k < 2; ++k) {
            const Image& out = (k ? known : plain)[size_t(p - 1)];
            q[k] = psnr(truth, out, W, H, flip);
            o[k] = psnr(truth, out, W, H, flip, &mask);
            sum[k] += q[k] / 3.0;
        }
        if (o[0] >= 0) {
            for (int k = 0; k < 2; ++k) objects[k] += o[k];
            ++seen;
        }
        ctx.info("t=%.2f %6.2f dB with the scene, %6.2f without", t, q[1], q[0]);
    }
    ctx.info("mean %.2f dB with the scene, %.2f without: %+.2f%s", sum[1], sum[0], sum[1] - sum[0],
             seen ? (", on objects " + std::to_string((objects[1] - objects[0]) / seen).substr(0, 5)).c_str() : "");
    ctx.metric("psnr", sum[1], "dB", false);
    ctx.metric("gain", sum[1] - sum[0], "dB", false);
    FG_CHECK(sum[1] - sum[0] >= c.gains, "%+.2f dB with the scene (want at least %+.2f)", sum[1] - sum[0], c.gains);
}

const bool registered = [] {
    for (const Case& c : cases(960, 544)) {
        std::string id;
        for (char ch : c.name)
            id +=
                std::isalnum(static_cast<unsigned char>(ch)) ? char(std::tolower(static_cast<unsigned char>(ch))) : '_';
        const std::string name = c.name;
        add("scene", id, "\"" + name + "\" with the game's depth and HUD-free picture",
            [name](Context& ctx) { run(ctx, name, false); });
        add("scene", "hw_motion_" + id, "the same with the GPU's hardware motion estimation",
            [name](Context& ctx) { run(ctx, name, true); });
    }
    return true;
}();

}  // namespace

FG_TEST(scene, half_a_pair, "a pair with one scene missing comes out as without scenes") {
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    const Case c = cases(W, H)[0];
    const Pictures pair[2] = {draw(c, 0.f, W, H), draw(c, 1.f, W, H)};
    bool flip = false;
    const auto plain = generate(ctx, c, pair, {false, false}, W, H, &flip);
    for (int i = 0; i < 2; ++i) {
        const auto half = generate(ctx, c, pair, {i == 0, i == 1}, W, H, &flip);
        for (size_t p = 0; p < 3; ++p) {
            const double q = psnr(plain[p], half[p], W, H, false);
            FG_CHECK(q >= 45.0, "scene of frame %d alone changes phase %zu: %.2f dB", i, p + 1, q);
        }
    }
}

// Frames in a row as a game gives them: captures come and go, one shows
// another picture, some have no known far side. Every pair must come out as in
// a stream where all frames have a capture, or none has.
FG_TEST(scene, captures_come_and_go,
        "pairs of a stream with missing and wrong captures come out as in a whole stream") {
    const int W = ctx.options.qualityWidth, H = ctx.options.qualityHeight;
    Env& env = ctx.gl();
    FG_REQUIRE(env.ensureSurface(W, H), "no surface");
    std::string error;
    auto source = FrameSource::create(env, ctx.options.source, W, H, error);
    FG_REQUIRE(source, "frame source: %s", error.c_str());
    // s: scene, d: scene without its depth's direction, n: none, x: another picture
    const std::string stream = "nsssnssxssddsnns";
    Case c;
    c.scene.bvx = 14;
    c.scene.bvy = 3;
    c.scene.objects = {{W * 0.1f, H * 0.4f, 190, 140, 34, -4, 11}};
    c.hud = glass;
    std::vector<Pictures> frames;
    for (size_t i = 0; i < stream.size(); ++i) frames.push_back(draw(c, float(i), W, H));
    auto take = [&](framegen::Gpu& gpu, size_t i, char kind) {
        source->upload(frames[i].shown);
        FG_REQUIRE(gpu.prepare(source->external(), W, H), "prepare failed");
        if (kind == 'n') return;
        Image other;
        if (kind == 'x') other.assign(frames[i].scene.size(), 90);
        Buffer buffer;
        framegen::SceneFrame scene =
            buffer.fill(kind == 'x' ? other : frames[i].scene, depthOf(c.scene, float(i), W, H), W, H);
        scene.depthKnown = kind != 'd';
        FG_REQUIRE(gpu.ingestScene(scene), "ingestScene failed");
    };
    const framegen::Switches usual = framegen::switches();
    int ahead = 0;
    for (const int fades : {1, 0}) {
        framegen::Switches changed = usual;
        changed.fades = fades;
        framegen::setSwitches(changed);
        framegen::Gpu running, all, none;
        for (framegen::Gpu* gpu : {&running, &all, &none})
            FG_REQUIRE(gpu->init(true) && gpu->interpolationAvailable(), "Gpu::init(true) failed");
        // As the presenter does: the next frame comes in, and the search for its
        // motion starts, before the pair on show is drawn.
        const auto takeNext = [&](size_t i) {
            if (i == stream.size()) return;
            take(running, i, stream[i]);
            if (!running.wantsPack()) return;
            running.pack();
            running.startSearch();
            ++ahead;
        };
        takeNext(0);
        for (size_t i = 0; i < stream.size(); ++i) {
            const bool usable = i > 0 && std::strchr("sd", stream[i - 1]) && std::strchr("sd", stream[i]);
            running.advance();
            take(all, i, 's');
            all.advance();
            take(none, i, 'n');
            none.advance();
            if (i == 0) {
                takeNext(1);
                continue;
            }
            const Image truth = draw(c, float(i) - 0.5f, W, H).shown;
            double q[2];
            int k = 0;
            for (framegen::Gpu* gpu : {&running, usable ? &all : &none}) {
                gpu->analyze();
                if (gpu == &running) takeNext(i + 1);
                gpu->drawPhase(0.5f, W, H);
                const Image out = env.read(W, H);
                q[k++] = std::max(psnr(truth, out, W, H, true), psnr(truth, out, W, H, false));
            }
            // The camera model of a pair starts from the last pair's.
            (usable ? none : all).analyze();
            ctx.info("%c%c fades %d: %6.2f dB, %6.2f in the whole stream", stream[i - 1], stream[i], fades, q[0], q[1]);
            FG_CHECK(q[0] >= q[1] - 0.5, "pair %zu (%c%c), fades %d: %.2f dB, %.2f in the whole stream", i,
                     stream[i - 1], stream[i], fades, q[0], q[1]);
        }
        for (framegen::Gpu* gpu : {&running, &all, &none}) gpu->release();
    }
    framegen::setSwitches(usual);
    ctx.info("%d pairs searched ahead", ahead);
    FG_CHECK(!framegen::kCpuMotion || usual.cpuSearch == 0 || ahead >= 3, "%d pairs searched ahead", ahead);
}

FG_TEST(scene, formats, "every depth and picture format the capture may have reads the same") {
    const int W = 320, H = 180;
    Env& env = ctx.gl();
    framegen::Gpu gpu;
    FG_REQUIRE(env.ensureSurface(W, H) && gpu.init(true) && gpu.interpolationAvailable(), "Gpu::init(true) failed");
    std::string error;
    auto source = FrameSource::create(env, ctx.options.source, W, H, error);
    FG_REQUIRE(source, "frame source: %s", error.c_str());
    Case c;
    c.scene.bvx = 6;
    c.scene.objects = {{120, 60, 60, 50, -12, 0, 11}};
    const Pictures pair[2] = {draw(c, 0.f, W, H), draw(c, 1.f, W, H)};
    const size_t pixels = size_t(W) * size_t(H);
    Image first;
    for (int depthFormat = 0; depthFormat < 3; ++depthFormat)
        for (int colorFormat = 0; colorFormat < 3; ++colorFormat)
            for (const bool reversed : {true, false}) {
                for (int i = 0; i < 2; ++i) {
                    source->upload(pair[i].shown);
                    FG_REQUIRE(gpu.ingest(source->external(), W, H), "ingest failed");
                    const auto depth = depthOf(c.scene, float(i), W, H);
                    std::vector<uint32_t> words(pixels * 2);
                    for (size_t p = 0; p < pixels; ++p) {
                        // Steps every format can hold.
                        const uint32_t step = uint32_t(std::lround(depth[p] * 65535.f));
                        const uint32_t value = reversed ? step : 65535u - step;
                        const float f = float(value) / 65535.f;
                        if (depthFormat == 0)
                            std::memcpy(&words[p], &f, 4);
                        else if (depthFormat == 1)
                            words[p] = 0x5A000000u | uint32_t(std::lround(double(value) / 65535.0 * 16777215.0));
                        else
                            words[p / 2] |= value << (16 * (p & 1));
                        const unsigned char* rgba = &pair[i].scene[p * 4];
                        const uint32_t r = rgba[0], g = rgba[1], b = rgba[2];
                        auto ten = [](uint32_t v) { return uint32_t(std::lround(v * 1023.0 / 255.0)); };
                        words[pixels + p] = colorFormat == 0   ? r | g << 8 | b << 16
                                            : colorFormat == 1 ? b | g << 8 | r << 16
                                                               : ten(r) | ten(g) << 10 | ten(b) << 20;
                    }
                    GLuint name = 0;
                    glGenBuffers(1, &name);
                    glBindBuffer(GL_SHADER_STORAGE_BUFFER, name);
                    glBufferData(GL_SHADER_STORAGE_BUFFER, GLsizeiptr(words.size() * 4), words.data(), GL_DYNAMIC_DRAW);
                    framegen::SceneFrame scene;
                    scene.buffer = name;
                    scene.width = W;
                    scene.height = H;
                    scene.colorWord = int(pixels);
                    scene.depth = depthFormat;
                    scene.color = colorFormat;
                    scene.reversed = reversed;
                    const bool taken = gpu.ingestScene(scene);
                    glDeleteBuffers(1, &name);
                    FG_REQUIRE(taken, "ingestScene failed");
                }
                gpu.analyze();
                gpu.drawPhase(0.5f, W, H);
                const Image out = env.read(W, H);
                if (first.empty()) first = out;
                const double q = psnr(first, out, W, H, false);
                FG_CHECK(q >= 45.0, "depth format %d, picture format %d, %s: %.2f dB", depthFormat, colorFormat,
                         reversed ? "reversed" : "not reversed", q);
            }
    gpu.release();
}

FG_TEST(scene, cost, "GPU time the scene adds to a real frame with one in-between frame") {
    for (const auto& size : {std::pair<int, int>{1320, 600}, {2400, 1080}}) {
        const int W = size.first, H = size.second;
        Env& env = ctx.gl();
        framegen::Gpu gpu;
        std::string error;
        FG_REQUIRE(env.ensureSurface(W, H) && gpu.init(true) && gpu.interpolationAvailable(), "Gpu::init(true) failed");
        auto source = FrameSource::create(env, ctx.options.source, W, H, error);
        FG_REQUIRE(source, "frame source: %s", error.c_str());
        Case c;
        c.scene.bvx = 14;
        c.scene.objects = {{W * 0.3f, H * 0.4f, W * 0.2f, H * 0.25f, 30, -7, 11}};
        c.hud = glass;
        Buffer buffers[2];
        framegen::SceneFrame scenes[2];
        const Pictures pair[2] = {draw(c, 0.f, W, H), draw(c, 1.f, W, H)};
        for (int i = 0; i < 2; ++i) scenes[i] = buffers[i].fill(pair[i].scene, depthOf(c.scene, float(i), W, H), W, H);
        double best[2] = {1e9, 1e9};
        // Turns, so a change of clocks meets both.
        for (int round = 0; round < 8; ++round)
            for (int with = 0; with < 2; ++with) {
                constexpr int kFrames = 12;
                source->upload(pair[0].shown);
                auto frame = [&](int i) {
                    gpu.ingest(source->external(), W, H);
                    if (with) gpu.ingestScene(scenes[i & 1]);
                    gpu.analyze();
                    gpu.drawPhase(0.5f, W, H);
                };
                frame(0);
                frame(1);
                glFinish();
                const int64_t start = framegen::nowNs();
                for (int i = 0; i < kFrames; ++i) frame(i);
                glFinish();
                best[with] = std::min(best[with], double(framegen::nowNs() - start) / 1e6 / kFrames);
            }
        gpu.release();
        ctx.info("%dx%d: %.2f ms with the scene, %.2f without", W, H, best[1], best[0]);
        ctx.metric("added_" + std::to_string(H), best[1] - best[0], "ms", true);
    }
}
