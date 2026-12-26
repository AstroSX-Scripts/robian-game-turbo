// Frames upscaled after the engine: the pass itself, and its pictures against upscaling before it
#include "internal.h"
#include "engine_stubs.h"
#include "fgtest.h"
#include "gpu_scene.h"
#include "source.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace fgtest;

namespace {

constexpr int kFullW = 2376, kFullH = 1080, kModes = 3;
using Picture = std::vector<unsigned char>;  // RGBA8, bottom row first

Picture topFirst(const Picture& p, int width, int height) {
    Picture out(p.size());
    const size_t row = size_t(width) * 4;
    for (int y = 0; y < height; ++y)
        std::copy_n(p.begin() + long(row * size_t(y)), row, out.begin() + long(row * size_t(height - 1 - y)));
    return out;
}

// Averages 4x4 samples per pixel, as an anti-aliased game at that size.
Picture smaller(const Picture& p, int width, int height) {
    Picture out(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 4; ++c) {
                int sum = 0;
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 4; ++i)
                        sum += p[(size_t((y * 8 + 2 * j + 1) * kFullH / (height * 8)) * kFullW +
                                  size_t((x * 8 + 2 * i + 1) * kFullW / (width * 8))) *
                                     4 +
                                 size_t(c)];
                out[(size_t(y) * size_t(width) + size_t(x)) * 4 + size_t(c)] = (unsigned char)((sum + 8) / 16);
            }
    return out;
}

double psnr(const Picture& a, const Picture& b, const std::vector<char>* only = nullptr) {
    double error = 0, count = 0;
    for (size_t i = 0; i < a.size() / 4; ++i) {
        if (only && !(*only)[i]) continue;
        for (size_t c = 0; c < 3; ++c) {
            const double d = double(a[i * 4 + c]) - double(b[i * 4 + c]);
            error += d * d;
        }
        count += 3;
    }
    return error > 0 && count > 0 ? 10 * std::log10(65025.0 * count / error) : 99;
}

// Around the moving objects: where the scene without them differs, 16 px wider.
std::vector<char> around(const Picture& with, const Picture& without) {
    std::vector<char> mask(with.size() / 4), wide(mask.size());
    for (size_t i = 0; i < mask.size(); ++i) mask[i] = std::abs(int(with[i * 4 + 1]) - int(without[i * 4 + 1])) > 8;
    constexpr int kCell = 16;
    for (int y = 0; y < kFullH; y += kCell)
        for (int x = 0; x < kFullW; x += kCell) {
            bool any = false;
            for (int v = std::max(0, y - kCell); v < std::min(kFullH, y + 2 * kCell) && !any; ++v)
                for (int u = std::max(0, x - kCell); u < std::min(kFullW, x + 2 * kCell) && !any; ++u)
                    any = mask[size_t(v) * kFullW + size_t(u)];
            for (int v = y; v < std::min(kFullH, y + kCell); ++v)
                for (int u = x; u < std::min(kFullW, x + kCell); ++u) wide[size_t(v) * kFullW + size_t(u)] = any;
        }
    return wide;
}

struct Bench {
    Env& env;
    framegen::Gpu gpu;
    GpuScene scene;
    std::unique_ptr<FrameSource> full;
    explicit Bench(Env& e) : env(e) {}
    ~Bench() { gpu.release(); }
    bool init(const Options& options, std::string& error) {
        full = FrameSource::create(env, options.source, kFullW, kFullH, error);
        return full && env.ensureSurface(kFullW, kFullH) && gpu.init(true) && scene.init(error);
    }
    Picture draw(const GpuSceneParams& params, int index) {
        scene.draw(params, index, *full);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, full->framebuffer());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, kFullW, kFullH, 0, 0, kFullW, kFullH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return env.read(kFullW, kFullH);
    }
};

void ingest(framegen::Gpu& gpu, FrameSource& source, const Picture& picture, int width, int height) {
    source.upload(topFirst(picture, width, height));
    gpu.ingest(source.external(), width, height);
}

}  // namespace

FG_TEST(upscale, pass, "the pass keeps the picture upright, whole and in place, through every draw and switch") {
    Env& env = ctx.gl();
    Bench bench(env);
    std::string error;
    FG_REQUIRE(bench.init(ctx.options, error), "%s", error.c_str());
    constexpr int W = 1100, H = 500;
    auto low = FrameSource::create(env, ctx.options.source, W, H, error);
    FG_REQUIRE(low != nullptr, "%s", error.c_str());
    const GpuSceneParams params = gpuScene("pan");
    const Picture first = bench.draw(params, 10), middle = bench.draw(params, 11), last = bench.draw(params, 12);
    ingest(bench.gpu, *low, smaller(first, W, H), W, H);
    ingest(bench.gpu, *low, smaller(last, W, H), W, H);
    bench.gpu.analyze();
    auto shown = [&](int mode) {
        if (mode) bench.gpu.upscale(kFullW, kFullH);
        return env.read(kFullW, kFullH);
    };
    env.glErrors();
    for (int round = 0; round < 2; ++round) {  // the second after switching off
        for (int mode = 1; mode <= kModes; ++mode) {
            FG_REQUIRE(bench.gpu.setUpscale(mode, W, H), "mode %d refused", mode);
            bench.gpu.drawCurrent(W, H);
            const double real = psnr(shown(mode), last);
            bench.gpu.drawPhase(0.5f, W, H);
            const double made = psnr(shown(mode), middle);
            bench.gpu.drawMix(1.f, W, H);
            const double mixed = psnr(shown(mode), last);
            // Two parts at half weight: the same frame twice is that frame.
            bench.gpu.drawCurrent(W, H);
            bench.gpu.setWeight(0.5f);
            bench.gpu.drawCurrent(W, H);
            bench.gpu.setWeight(1.f);
            const double merged = psnr(shown(mode), last);
            ctx.info("mode %d: real %.1f dB, generated %.1f, cross-fade %.1f, merged %.1f", mode, real, made, mixed,
                     merged);
            FG_CHECK(real > 27 && std::abs(mixed - real) < 1 && std::abs(merged - real) < 1, "mode %d is off", mode);
            FG_CHECK(made > 25, "mode %d: generated frame %.1f dB", mode, made);
        }
        FG_REQUIRE(bench.gpu.setUpscale(0, 0, 0), "off refused");
        bench.gpu.drawCurrent(kFullW, kFullH);
        const double off = psnr(shown(0), last);
        FG_CHECK(off > 27, "without the pass: %.1f dB", off);
    }
    FG_CHECK(env.glErrors() == 0, "GL errors");
}

FG_TEST(upscale, order, "generated frames upscaled after the engine against frames upscaled before it") {
    Env& env = ctx.gl();
    Bench bench(env);
    std::string error;
    FG_REQUIRE(bench.init(ctx.options, error), "%s", error.c_str());
    framegen::Gpu before, resize;
    FG_REQUIRE(before.init(true) && resize.init(true), "no engine");
    for (const char* name : {"pan", "turn", "busy"}) {
        GpuSceneParams params = gpuScene(name), bare = params;
        bare.objects = 0;
        const Picture first = bench.draw(params, 10), middle = bench.draw(params, 11), last = bench.draw(params, 12);
        const std::vector<char> objects = around(middle, bench.draw(bare, 11));
        for (const auto& size : {std::pair{1320, 600}, std::pair{1100, 500}, std::pair{880, 400}}) {
            const int W = size.first, H = size.second;
            auto low = FrameSource::create(env, ctx.options.source, W, H, error);
            FG_REQUIRE(low != nullptr, "%s", error.c_str());
            for (const Picture* frame : {&first, &last}) {
                const Picture small = smaller(*frame, W, H);
                ingest(bench.gpu, *low, small, W, H);
                ingest(resize, *low, small, W, H);
                resize.setUpscale(1, W, H);
                resize.drawCurrent(W, H);
                resize.upscale(kFullW, kFullH);
                ingest(before, *bench.full, env.read(kFullW, kFullH), kFullW, kFullH);
            }
            before.analyze();
            before.drawPhase(0.5f, kFullW, kFullH);
            const Picture a = env.read(kFullW, kFullH);
            bench.gpu.analyze();
            bench.gpu.setUpscale(1, W, H);
            bench.gpu.drawPhase(0.5f, W, H);
            bench.gpu.upscale(kFullW, kFullH);
            const Picture b = env.read(kFullW, kFullH);
            bench.gpu.setUpscale(0, 0, 0);
            const double whole[2] = {psnr(a, middle), psnr(b, middle)};
            const double edges[2] = {psnr(a, middle, &objects), psnr(b, middle, &objects)};
            ctx.info("%-5s %4dx%d  whole picture: before %.2f dB, after %.2f   around objects: before %.2f, after %.2f",
                     name, W, H, whole[0], whole[1], edges[0], edges[1]);
            // Measured: from 1.0 dB worse (a straight pan) to 1.9 better (a turn).
            FG_CHECK(whole[1] > whole[0] - 1.5 && edges[1] > edges[0] - 1.5, "%s at %dx%d is worse after the engine",
                     name, W, H);
        }
    }
    before.release();
    resize.release();
}
