// Low latency: from the input a game reads to its frame done on the GPU
#include "../../../../engine/low_latency.h"
#include "engine_stubs.h"
#include "fgtest.h"
#include "gpu_scene.h"
#include "pipeline.h"
#include "source.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <memory>
#include <thread>
#include <vector>

using namespace fgtest;

namespace {

constexpr int kW = 1100, kH = 500;

const char* kVertex = R"(#version 300 es
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";
const char* kFragment = R"(#version 300 es
precision highp float;
uniform float uTime;
uniform int uSteps;
out vec4 oColor;
void main() {
    float v = gl_FragCoord.x * 0.001 + uTime;
    for (int i = 0; i < uSteps; ++i) v = fract(sin(v * 1.7 + gl_FragCoord.y) * 43.7);
    oColor = vec4(v, v * 0.5, 1.0 - v, 1.0);
}
)";

int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}

void work(double ms) {
    const int64_t until = nowNs() + int64_t(ms * 1e6);
    while (nowNs() < until) {}
}

// A game with its own context: reads input, works on the CPU, draws, and may
// have two frames waiting for the GPU, as a swap chain of three images lets it.
struct Player {
    Env& env;
    std::atomic<bool> stopping{false}, hold{false};
    std::atomic<int> steps{64};
    std::atomic<double> cpuMs{8}, jitter{0.3};
    std::atomic<bool> blocks{false};  // the hand-over waits for the frame before, and a little more
    std::atomic<uint64_t> frames{0};
    std::mutex mutex;
    std::vector<double> delays;
    double lateShare = 0, marginMs = 0, heldMs = 0;
    std::string error;
    std::thread thread;

    explicit Player(Env& e) : env(e), thread([this] { run(); }) {}
    ~Player() {
        stopping = true;
        thread.join();
    }
    std::vector<double> take(double* late = nullptr) {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<double> out;
        out.swap(delays);
        if (late) *late = lateShare;
        return out;
    }
    void run() {
        const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        EGLContext context = eglCreateContext(env.display, env.config, EGL_NO_CONTEXT, attributes);
        EGLSurface surface = eglCreatePbufferSurface(env.display, env.config, size);
        if (!eglMakeCurrent(env.display, surface, surface, context)) return;
        const GLuint program = buildProgram(kVertex, kFragment, error);
        GLuint texture = 0, fbo = 0, vao = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, kW, kH);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glViewport(0, 0, kW, kH);
        glUseProgram(program);
        struct Waiting {
            GLsync sync;
            int64_t input;
        };
        std::vector<Waiting> waiting;
        auto finish = [&](bool all) {
            while (!waiting.empty()) {
                const bool must = all || waiting.size() > 2;
                const GLenum state = glClientWaitSync(waiting[0].sync, 0, must ? 1000000000ull : 0);
                if (state == GL_TIMEOUT_EXPIRED) return;
                glDeleteSync(waiting[0].sync);
                std::lock_guard<std::mutex> lock(mutex);
                delays.push_back(double(nowNs() - waiting[0].input) / 1e6);
                waiting.erase(waiting.begin());
            }
        };
        robian::GlesMarks gles(env.display);
        // Notes a finished frame at once, not after the hold.
        struct {
            robian::GlesMarks& marks;
            decltype(finish)& note;
            bool mark() { return marks.mark(); }
            int wait(int age, int64_t ns) {
                const int result = marks.wait(age, ns);
                note(false);
                return result;
            }
        } marks{gles, finish};
        robian::LowLatency pacing;
        unsigned seed = 1;
        while (!stopping) {
            const int64_t input = nowNs();
            seed = seed * 1103515245 + 12345;
            const double wave = double(seed >> 16 & 0x7fff) / 16384.0 - 1;
            // Looks for finished frames while working.
            for (int part = 0; part < 16; ++part) {
                work(cpuMs * (1 + jitter * wave) / 16);
                finish(false);
            }
            glUniform1f(glGetUniformLocation(program, "uTime"), float(frames.load() % 1000) * 0.01f);
            glUniform1i(glGetUniformLocation(program, "uSteps"), steps);
            glEnable(GL_SCISSOR_TEST);
            for (int band = 0; band < 30; ++band) {
                glScissor(0, kH * band / 30, kW, kH * (band + 1) / 30 - kH * band / 30);
                glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            if (hold) pacing.handing(marks, nowNs(), 0);
            waiting.push_back({glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), input});
            glFlush();
            ++frames;
            if (blocks) {
                if (waiting.size() > 1) {
                    glClientWaitSync(waiting[waiting.size() - 2].sync, 0, 1000000000ull);
                    finish(false);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
            if (hold) {
                pacing.frame(marks, nowNs);
                std::lock_guard<std::mutex> lock(mutex);
                lateShare = pacing.frames ? double(pacing.late) / pacing.frames : 0;
                marginMs = double(pacing.marginNs) / 1e6;
                heldMs = pacing.frames ? double(pacing.heldNs) / 1e6 / pacing.frames : 0;
            } else {
                pacing = {};
            }
            finish(false);
        }
        finish(true);
        glDeleteProgram(program);
        eglMakeCurrent(env.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(env.display, surface);
        eglDestroyContext(env.display, context);
    }
};

}  // namespace

FG_TEST(latency, hold, "input to finished frame, and the frame rate, with and without the hold") {
    Env& env = ctx.gl();
    Pipeline pipeline(env);
    std::string error;
    FG_REQUIRE(pipeline.init(kW, kH, ctx.options.source, error), "%s", error.c_str());
    std::unique_ptr<FrameSource> sources[2];
    GpuScene scene;
    FG_REQUIRE(scene.init(error), "%s", error.c_str());
    for (int n = 0; n < 2; ++n) {
        sources[n] = FrameSource::create(env, ctx.options.source, kW, kH, error);
        FG_REQUIRE(sources[n] != nullptr, "%s", error.c_str());
        scene.draw(gpuScene("pan"), 10 + n, *sources[n]);
    }
    glFinish();
    Player player(env);
    // The generator at x5 on the frames that finish, or only time going by.
    auto spend = [&](int ms, bool generator) {
        uint64_t seen = player.frames;
        GLsync last = nullptr;
        for (const int64_t end = nowNs() + int64_t(ms) * 1000000; nowNs() < end;) {
            if (!generator || player.frames == seen) {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                continue;
            }
            seen = player.frames;
            if (last) {
                glClientWaitSync(last, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                glDeleteSync(last);
            }
            pipeline.gpu().ingest(sources[seen % 2]->external(), kW, kH);
            pipeline.gpu().analyze();
            for (int n = 1; n <= 5; ++n) {
                if (n < 5)
                    pipeline.gpu().drawPhase(float(n) / 5, kW, kH);
                else
                    pipeline.gpu().drawCurrent(kW, kH);
                glFlush();
            }
            last = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush();
        }
        if (last) glDeleteSync(last);
    };
    // About 38 ms a frame on the GPU.
    for (int round = 0; round < 7; ++round) {
        spend(500, false);
        const uint64_t before = player.frames;
        spend(500, false);
        const double each = 500.0 / double(std::max<uint64_t>(1, player.frames - before));
        player.steps = std::clamp(int(player.steps * 38 / each), 1, 200000);
    }
    FG_REQUIRE(player.error.empty(), "%s", player.error.c_str());
    auto run = [&](bool hold, bool generator, double& fps, double& delay, double& late) {
        player.hold = hold;
        spend(600, generator);
        player.take();
        const uint64_t before = player.frames;
        const int64_t start = nowNs();
        spend(1500, generator);
        fps = double(player.frames - before) / (double(nowNs() - start) / 1e9);
        std::vector<double> all = player.take(&late);
        std::sort(all.begin(), all.end());
        delay = all.empty() ? 0 : all[all.size() / 2];
    };
    struct Case {
        const char* name;
        double cpuMs, jitter;
        bool generator;
        double most;
        bool blocks = false;
    };
    for (const Case& c :
         {Case{"CPU 8 ms", 8, 0.3, false, 0.75}, Case{"CPU 8 ms, generator", 8, 0.3, true, 0.75},
          Case{"hand-over waits", 8, 0.3, false, 0.92, true}, Case{"CPU 20 ms, uneven", 20, 0.5, true, 0.75},
          Case{"CPU 60 ms (its limit)", 60, 0.1, false, 0}}) {
        player.cpuMs = c.cpuMs;
        player.jitter = c.jitter;
        player.blocks = c.blocks;
        double fps[2] = {}, delay[2] = {}, late = 0;
        for (int round = 0; round < 2; ++round)
            for (int turn = 0; turn < 2; ++turn) {
                const int hold = turn ^ round;  // off, on, on, off: a drift cancels out
                double f, d;
                double share;
                run(hold == 1, c.generator, f, d, share);
                if (hold) late = share;
                fps[hold] += f / 2;
                delay[hold] += d / 2;
            }
        double margin, held;
        {
            std::lock_guard<std::mutex> lock(player.mutex);
            margin = player.marginMs;
            held = player.heldMs;
        }
        ctx.info(
            "%-22s off %5.1f fps, %6.1f ms   on %5.1f fps, %6.1f ms   (%+.0f ms, %+.1f%% fps, late %.0f%%, margin %.0f ms, held %.1f ms)",
            c.name, fps[0], delay[0], fps[1], delay[1], delay[1] - delay[0], 100 * (fps[1] / fps[0] - 1), 100 * late,
            margin, held);
        ctx.metric(std::string("hold_") + std::to_string(int(c.cpuMs)) +
                       (c.generator ? "_gen_ms"
                        : c.blocks  ? "_wait_ms"
                                    : "_ms"),
                   delay[1], "ms", true);
        if (c.most <= 0) {
            // Its frame rate moves with the phone's CPU clock: it must not be held at all.
            FG_CHECK(held < 1, "%s: held %.1f ms a frame", c.name, held);
            continue;
        }
        // |most|: a hand-over that waits leaves only one frame in the queue, so less to gain.
        FG_CHECK(delay[1] < delay[0] * c.most, "%s: only %.0f to %.0f ms", c.name, delay[0], delay[1]);
        FG_CHECK(late < 0.3, "%s: late %.0f%%", c.name, 100 * late);
        FG_CHECK(fps[1] > fps[0] * 0.92, "%s: %.1f to %.1f fps", c.name, fps[0], fps[1]);
    }
}
