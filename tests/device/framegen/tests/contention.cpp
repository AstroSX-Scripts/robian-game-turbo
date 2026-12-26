// How much frame generation slows the game itself. A heavy "game" renders as
// fast as it can on its own thread and context (like a 1000+ fps shader demo);
// the presenter runs beside it, one engine frame per finished game frame, in
// each mode. The game's own ms per frame in each mode against the game alone
// tells whether the GPU work, the CPU side or the frame copy costs the game.
// Presents go to a pbuffer: eglSwapBuffers to a real window is not measured.
#include "engine_stubs.h"
#include "fgtest.h"
#include "pipeline.h"
#include "stats.h"
#include "../../../../engine/effects/upscale_shaders.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <thread>

using namespace fgtest;

namespace {

using Clock = std::chrono::steady_clock;

const char* kGameVertex = R"(#version 300 es
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

const char* kGameFragment = R"(#version 300 es
precision highp float;
uniform vec2 uSize;
uniform float uTime;
uniform int uSteps;
out vec4 oColor;
void main() {
    vec2 q = (gl_FragCoord.xy * 2.0 - uSize) / uSize.y;
    vec3 c = vec3(0.0);
    for (int i = 0; i < uSteps; ++i) {
        float r = dot(q, q) + 0.05;
        q = q / r * 0.98 + vec2(cos(uTime), sin(uTime)) * 0.01;
        c += vec3(0.02, 0.015, 0.03) / r;
    }
    oColor = vec4(c, 1.0);
}
)";

// One full-screen pass of the presenter's kind (copy, cross-fade, show):
// reads a texture, writes every pixel.
const char* kPassFragment = R"(#version 300 es
precision mediump float;
uniform sampler2D uSource;
uniform vec2 uInvSize;
out vec4 oColor;
void main() { oColor = vec4(texture(uSource, gl_FragCoord.xy * uInvSize).rgb * 0.98, 1.0); }
)";
constexpr int kPresenterPasses = 3;

// A colour texture with its framebuffer, on the current context.
struct Target {
    GLuint texture = 0, fbo = 0;
    bool make(int width, int height) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    void free() {
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &texture);
    }
};

// kPresenterPasses full-screen passes alternating between two targets.
void presenterPasses(GLuint program, GLint uInvSize, Target targets[2], int width, int height) {
    glUseProgram(program);
    glUniform2f(uInvSize, 1.f / float(width), 1.f / float(height));
    glActiveTexture(GL_TEXTURE0);
    for (int pass = 0; pass < kPresenterPasses; ++pass) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[(pass + 1) % 2].fbo);
        glBindTexture(GL_TEXTURE_2D, targets[pass % 2].texture);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
}

// The presenter's passes on a context and thread of their own, one batch per
// finished game frame, waited on with a fence as the presenter waits.
class Worker {
public:
    Worker(Env& env, int width, int height, bool highPriority)
        : env_(env), width_(width), height_(height), high_(highPriority) {}
    ~Worker() { stop(); }

    bool start(const std::atomic<uint64_t>& gameFrames, std::string& error) {
        std::promise<std::string> ready;
        auto result = ready.get_future();
        thread_ = std::thread([this, &ready, &gameFrames] { run(ready, gameFrames); });
        error = result.get();
        if (!error.empty()) {
            thread_.join();
            return false;
        }
        return true;
    }
    void stop() {
        stopping_ = true;
        if (thread_.joinable()) thread_.join();
    }
    uint64_t batches() const { return batches_.load(); }
    bool granted() const { return granted_; }

private:
    void run(std::promise<std::string>& ready, const std::atomic<uint64_t>& gameFrames) {
        const EGLint high[] = {
            EGL_CONTEXT_MAJOR_VERSION_KHR, 3,       EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_CONTEXT_PRIORITY_LEVEL_IMG,
            EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
        const EGLint plain[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
        EGLContext context = eglCreateContext(env_.display, env_.config, EGL_NO_CONTEXT, high_ ? high : plain);
        if (context != EGL_NO_CONTEXT && high_) {
            EGLint level = 0;
            eglQueryContext(env_.display, context, EGL_CONTEXT_PRIORITY_LEVEL_IMG, &level);
            granted_ = level == EGL_CONTEXT_PRIORITY_HIGH_IMG;
        }
        const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        EGLSurface surface = eglCreatePbufferSurface(env_.display, env_.config, size);
        if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE ||
            !eglMakeCurrent(env_.display, surface, surface, context)) {
            ready.set_value("the presenter thread has no context of its own");
            return;
        }
        std::string error;
        const GLuint program = buildProgram(kGameVertex, kPassFragment, error);
        Target targets[2];
        GLuint vao = 0;
        glGenVertexArrays(1, &vao);
        const bool made = targets[0].make(width_, height_) && targets[1].make(width_, height_);
        if (!program || !made) {
            ready.set_value(program ? "the presenter's framebuffers are incomplete" : "pass shader: " + error);
        } else {
            ready.set_value("");
            glBindVertexArray(vao);
            glViewport(0, 0, width_, height_);
            const GLint uInvSize = glGetUniformLocation(program, "uInvSize");
            uint64_t seen = gameFrames.load();
            while (!stopping_) {
                const uint64_t now = gameFrames.load();
                if (now == seen) {
                    std::this_thread::yield();
                    continue;
                }
                seen = now;
                presenterPasses(program, uInvSize, targets, width_, height_);
                GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                glDeleteSync(sync);
                batches_.fetch_add(1);
            }
        }
        if (program) glDeleteProgram(program);
        glDeleteVertexArrays(1, &vao);
        targets[0].free();
        targets[1].free();
        eglMakeCurrent(env_.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(env_.display, surface);
        eglDestroyContext(env_.display, context);
    }

    Env& env_;
    int width_, height_;
    bool high_, granted_ = false;
    std::thread thread_;
    std::atomic<bool> stopping_{false};
    std::atomic<uint64_t> batches_{0};
};

class Game {
public:
    Game(Env& env, int width, int height) : env_(env), width_(width), height_(height) {}
    ~Game() { stop(); }

    bool start(std::string& error) {
        std::promise<std::string> ready;
        auto result = ready.get_future();
        thread_ = std::thread([this, &ready] { run(ready); });
        error = result.get();
        if (!error.empty()) {
            thread_.join();
            return false;
        }
        return true;
    }

    void stop() {
        stopping_ = true;
        if (thread_.joinable()) thread_.join();
    }

    void setSteps(int steps) { steps_ = steps; }
    // Draw calls the frame is split into, for the GPU to change over between.
    void setBands(int bands) { bands_ = bands; }
    // The presenter's passes drawn by the game itself, on its own context,
    // after each of its frames (no second context on the GPU).
    void setInlinePasses(bool on) { inline_ = on; }
    const std::atomic<uint64_t>& counter() const { return frames_; }
    int steps() const { return steps_; }
    uint64_t frames() const { return frames_.load(); }

    std::vector<double> take() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<double> out;
        out.swap(samples_);
        return out;
    }

private:
    void run(std::promise<std::string>& ready) {
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
        EGLContext context = eglCreateContext(env_.display, env_.config, EGL_NO_CONTEXT, attributes);
        const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        EGLSurface surface = eglCreatePbufferSurface(env_.display, env_.config, size);
        if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE ||
            !eglMakeCurrent(env_.display, surface, surface, context)) {
            ready.set_value("the game thread has no context of its own");
            return;
        }
        std::string error;
        const GLuint program = buildProgram(kGameVertex, kGameFragment, error);
        GLuint texture = 0, fbo = 0, vao = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width_, height_);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        glGenVertexArrays(1, &vao);
        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        const GLuint passProgram = buildProgram(kGameVertex, kPassFragment, error);
        Target passTargets[2];
        const bool passMade = passTargets[0].make(width_, height_) && passTargets[1].make(width_, height_);
        const GLint uInvSize = passProgram ? glGetUniformLocation(passProgram, "uInvSize") : -1;
        if (!program || !complete || !passProgram || !passMade) {
            ready.set_value(program && passProgram ? "the game's framebuffers are incomplete" : "shader: " + error);
        } else {
            ready.set_value("");
            glUseProgram(program);
            glBindVertexArray(vao);
            glViewport(0, 0, width_, height_);
            const GLint uSize = glGetUniformLocation(program, "uSize");
            const GLint uTime = glGetUniformLocation(program, "uTime");
            const GLint uSteps = glGetUniformLocation(program, "uSteps");
            glUniform2f(uSize, float(width_), float(height_));
            // Two frames in flight, as a game's swap chain keeps them: a
            // frame's time is the gap between it and the previous one
            // finishing on the GPU.
            GLsync inflight[2] = {nullptr, nullptr};
            auto last = Clock::now();
            for (uint64_t n = 0; !stopping_; ++n) {
                glUniform1f(uTime, float(n) * 0.01f);
                glUniform1i(uSteps, steps_.load());
                const int bands = bands_.load();
                if (bands > 1) glEnable(GL_SCISSOR_TEST);
                for (int band = 0; band < bands; ++band) {
                    const int from = height_ * band / bands, to = height_ * (band + 1) / bands;
                    if (bands > 1) glScissor(0, from, width_, to - from);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                }
                if (bands > 1) glDisable(GL_SCISSOR_TEST);
                if (inline_) {
                    presenterPasses(passProgram, uInvSize, passTargets, width_, height_);
                    glUseProgram(program);
                    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                }
                GLsync& slot = inflight[n % 2];
                if (slot) {
                    glClientWaitSync(slot, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                    glDeleteSync(slot);
                    const auto now = Clock::now();
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        samples_.push_back(std::chrono::duration<double, std::milli>(now - last).count());
                    }
                    last = now;
                    frames_.fetch_add(1);
                }
                slot = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                glFlush();
            }
            for (GLsync sync : inflight)
                if (sync) glDeleteSync(sync);
        }
        if (program) glDeleteProgram(program);
        if (passProgram) glDeleteProgram(passProgram);
        passTargets[0].free();
        passTargets[1].free();
        glDeleteVertexArrays(1, &vao);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &texture);
        eglMakeCurrent(env_.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(env_.display, surface);
        eglDestroyContext(env_.display, context);
    }

    Env& env_;
    int width_, height_;
    std::thread thread_;
    std::atomic<bool> stopping_{false};
    std::atomic<int> steps_{8}, bands_{1};
    std::atomic<bool> inline_{false};
    std::atomic<uint64_t> frames_{0};
    std::mutex mutex_;
    std::vector<double> samples_;
};

struct Mode {
    const char* key;
    const char* label;
    int multiplier;  // -1 = no presenter, 0 = the presenter's game-frame draw only
    bool crossFade;
};

const Mode kModes[] = {
    {"alone", "game alone", -1, false},         {"harness", "+ harness frame only", 0, false},
    {"x1", "+ x1 (copy + show)", 1, false},     {"x2_crossfade", "+ x2 cross-fade", 2, true},
    {"x2_flow", "+ x2 optical flow", 2, false}, {"x4_crossfade", "+ x4 cross-fade", 4, true},
};

double meanOf(const std::vector<double>& v) { return Stats::of(v).mean; }

}  // namespace

FG_TEST(contention, game_slowdown,
        "the game's own ms per frame with frame generation beside it in each mode, against the game alone") {
    Env& env = ctx.gl();
    const int W = ctx.options.perfWidth, H = ctx.options.perfHeight;
    Pipeline pipeline(env);
    std::string error;
    FG_REQUIRE(pipeline.init(W, H, ctx.options.source, error), "%s", error.c_str());
    Game game(env, W, H);
    FG_REQUIRE(game.start(error), "%s", error.c_str());

    // Steps of the game shader for about kTargetMs a frame alone (a black
    // hole demo at 1500 fps).
    constexpr double kTargetMs = 0.66;
    for (int round = 0; round < 6; ++round) {
        game.take();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const double ms = meanOf(game.take());
        if (ms <= 0) continue;
        const int next = std::clamp(int(double(game.steps()) * kTargetMs / ms + 0.5), 1, 4096);
        if (next == game.steps()) break;
        game.setSteps(next);
    }
    ctx.info("%dx%d, game shader %d steps, presenter context priority %s", W, H, game.steps(),
             env.highPriority ? "high" : "default");

    const auto seconds = std::chrono::milliseconds(2500);
    const GpuSceneParams scene = gpuScene("pan");
    double alone = 0;
    int index = 0;
    for (const Mode& mode : kModes) {
        uint64_t seen = game.frames();
        std::vector<double> engineWall;
        game.take();
        const auto end = Clock::now() + seconds;
        while (Clock::now() < end) {
            if (mode.multiplier < 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            const uint64_t now = game.frames();
            if (now == seen) {
                std::this_thread::yield();
                continue;
            }
            seen = now;
            FrameTimes times;
            const auto begin = Clock::now();
            pipeline.frame(scene, index++, mode.multiplier, times, mode.crossFade);
            engineWall.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
        }
        const Stats g = Stats::of(game.take());
        const Stats e = Stats::of(engineWall);
        if (mode.multiplier < 0) alone = g.mean;
        const double slowdown = alone > 0 ? 100.0 * (g.mean / alone - 1.0) : 0.0;
        const double fps = g.mean > 0 ? 1000.0 / g.mean : 0.0;
        ctx.info("%-22s game %7.1f fps  %6.3f ms (p99 %6.3f)  %+6.1f%%   presenter %6.1f frames/s, %6.3f ms each",
                 mode.label, fps, g.mean, g.p99, slowdown, double(e.count) / (double(seconds.count()) / 1000.0),
                 e.mean);
        ctx.metric(std::string(mode.key) + "_game_ms", g.mean, "ms", true);
        if (mode.multiplier >= 0) ctx.metric(std::string(mode.key) + "_slowdown_pct", slowdown, "%", true);
    }
    game.stop();
}

FG_TEST(contention, context_switch,
        "the same 3 full-screen presenter passes per game frame: on a second context (high, then default "
        "priority) against inside the game's own context") {
    Env& env = ctx.gl();
    const int W = ctx.options.perfWidth, H = ctx.options.perfHeight;
    Game game(env, W, H);
    std::string error;
    FG_REQUIRE(game.start(error), "%s", error.c_str());
    constexpr double kTargetMs = 0.66;
    for (int round = 0; round < 6; ++round) {
        game.take();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const double ms = meanOf(game.take());
        if (ms <= 0) continue;
        const int next = std::clamp(int(double(game.steps()) * kTargetMs / ms + 0.5), 1, 4096);
        if (next == game.steps()) break;
        game.setSteps(next);
    }
    ctx.info("%dx%d, game shader %d steps, %d presenter passes per game frame", W, H, game.steps(), kPresenterPasses);
    const auto window = std::chrono::milliseconds(2500);
    auto measure = [&](const char* key, const char* label, double alone, uint64_t (*batches)(void*), void* who) {
        game.take();
        const uint64_t before = batches ? batches(who) : 0;
        std::this_thread::sleep_for(window);
        const Stats g = Stats::of(game.take());
        const double done = batches ? double(batches(who) - before) / (double(window.count()) / 1000.0) : 0.0;
        const double slowdown = alone > 0 ? 100.0 * (g.mean / alone - 1.0) : 0.0;
        ctx.info("%-30s game %7.1f fps  %6.3f ms (p99 %6.3f)  %+6.1f%%   presenter batches %6.1f/s", label,
                 g.mean > 0 ? 1000.0 / g.mean : 0.0, g.mean, g.p99, slowdown, done);
        ctx.metric(std::string(key) + "_game_ms", g.mean, "ms", true);
        return g.mean;
    };
    auto count = [](void* worker) { return static_cast<Worker*>(worker)->batches(); };
    const double alone = measure("alone", "game alone", 0, nullptr, nullptr);
    for (bool high : {true, false}) {
        Worker worker(env, W, H, high);
        FG_REQUIRE(worker.start(game.counter(), error), "%s", error.c_str());
        const char* label =
            high ? (worker.granted() ? "+ second context, high priority" : "+ second context (high refused)")
                 : "+ second context, default";
        measure(high ? "second_high" : "second_default", label, alone, count, &worker);
        worker.stop();
    }
    game.setInlinePasses(true);
    measure("same_context", "+ inside the game's context", alone, nullptr, nullptr);
    game.setInlinePasses(false);
    game.stop();
}

// The engine alone beside the game: two frames of a scene drawn before, taken
// in by turns, nothing timed or waited for inside a frame.
namespace {

// Where the picture is brought to the screen's size: by the system (nothing to
// do here), once per game frame before the engine, or on every shown picture.
enum class Upscale { None, Before, After };
constexpr int kScreenW = 2376, kScreenH = 1080;

// The pass as a game's own context has it.
class Upscaler {
public:
    ~Upscaler() {
        if (program_) glDeleteProgram(program_);
        if (vao_) glDeleteVertexArrays(1, &vao_);
        if (fbo_) glDeleteFramebuffers(1, &fbo_);
        if (texture_) glDeleteTextures(1, &texture_);
    }
    bool init(int width, int height, const char* variant, std::string& error) {
        width_ = width;
        height_ = height;
        const char* vertex =
            "#version 310 es\nout highp vec2 uv;\nvoid main() {\n"
            "uv = vec2(gl_VertexID == 1 ? 2.0 : 0.0, gl_VertexID == 2 ? 2.0 : 0.0);\n"
            "gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);\n}\n";
        const std::string fragment =
            std::string(virtual_blur::upscaleGatherFragmentHeader) + variant + virtual_blur::upscaleFragmentBody;
        program_ = buildProgram(vertex, fragment.c_str(), error);
        if (!program_) return false;
        glGenVertexArrays(1, &vao_);
        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
        for (GLenum name : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
            glTexParameteri(GL_TEXTURE_2D, name, GL_CLAMP_TO_EDGE);
        for (GLenum name : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
            glTexParameteri(GL_TEXTURE_2D, name, GL_LINEAR);
        glGenFramebuffers(1, &fbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return glGetError() == GL_NO_ERROR;
    }
    void take(GLuint from) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
        glBlitFramebuffer(0, 0, width_, height_, 0, 0, width_, height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    void draw() {
        GLint vao = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glBindVertexArray(vao_);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, kScreenW, kScreenH);
        glUseProgram(program_);
        glUniform4f(glGetUniformLocation(program_, "upscaleViewport"), 1.f / float(width_), 1.f / float(height_),
                    float(width_), float(height_));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(GLuint(vao));
    }
    GLuint texture() const { return texture_; }

private:
    int width_ = 0, height_ = 0;
    GLuint program_ = 0, vao_ = 0, texture_ = 0, fbo_ = 0;
};

constexpr const char* kSgsr = "#define UPSCALE_SGSR\n";

struct Heavy {
    const char* key;
    bool engine, analyze;
    int generated;
    bool crossFade;
    std::vector<double> slower{};  // ms a game frame, against the game alone in the same round
    double ms = 0, perGame = 0, cost = 0;
    Upscale upscale = Upscale::None;
};

constexpr double kHeavyMs = 34;

// |steps|: of the game's shader; 0 looks for about kHeavyMs a frame and keeps it.
void measureHeavy(Context& ctx, int W, int H, int& steps, std::vector<Heavy>& modes, int kRounds) {
    Env& env = ctx.gl();
    Pipeline pipeline(env);
    std::string error;
    FG_REQUIRE(pipeline.init(W, H, ctx.options.source, error), "%s", error.c_str());
    std::unique_ptr<FrameSource> sources[2];
    GpuScene drawn;
    FG_REQUIRE(drawn.init(error), "%s", error.c_str());
    for (int n = 0; n < 2; ++n) {
        sources[n] = FrameSource::create(env, ctx.options.source, W, H, error);
        FG_REQUIRE(sources[n] != nullptr, "%s", error.c_str());
        drawn.draw(gpuScene("pan"), 10 + n, *sources[n]);
    }
    // The engine at the screen's size, for frames upscaled before it.
    bool before = false, after = false;
    for (const Heavy& mode : modes) {
        before |= mode.upscale == Upscale::Before;
        after |= mode.upscale == Upscale::After;
    }
    Pipeline large(env);
    std::unique_ptr<FrameSource> largeSources[2];
    Upscaler upscaler;
    if (before) FG_REQUIRE(large.init(kScreenW, kScreenH, ctx.options.source, error), "%s", error.c_str());
    if (before || after) FG_REQUIRE(env.ensureSurface(kScreenW, kScreenH), "no %dx%d surface", kScreenW, kScreenH);
    if (before) {
        FG_REQUIRE(upscaler.init(W, H, kSgsr, error), "%s", error.c_str());
        upscaler.take(sources[0]->framebuffer());
    }
    for (int n = 0; n < 2 && before; ++n) {
        largeSources[n] = FrameSource::create(env, ctx.options.source, kScreenW, kScreenH, error);
        FG_REQUIRE(largeSources[n] != nullptr, "%s", error.c_str());
        drawn.draw(gpuScene("pan"), 10 + n, *largeSources[n]);
    }
    glFinish();
    Game game(env, W, H);
    FG_REQUIRE(game.start(error), "%s", error.c_str());
    game.setSteps(steps > 0 ? steps : 512);
    game.setBands(30);
    // The GPU's clock follows the load for a second or two: a short look at it
    // would count the slow start.
    for (int round = 0; round < 8 && steps == 0; ++round) {
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        game.take();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const double ms = meanOf(game.take());
        if (ms <= 0) continue;
        if (std::abs(ms / kHeavyMs - 1) < 0.03) break;
        game.setSteps(std::clamp(int(double(game.steps()) * kHeavyMs / ms + 0.5), 1, 200000));
    }
    steps = game.steps();
    // A new size starts at the clock the last one left.
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    int index = 0;
    for (int round = 0; round < kRounds; ++round) {
        double alone = 0;
        for (Heavy& mode : modes) {
            const bool full = mode.upscale == Upscale::Before, each = mode.upscale == Upscale::After;
            framegen::Gpu& gpu = full ? large.gpu() : pipeline.gpu();
            const int width = full ? kScreenW : W, height = full ? kScreenH : H;
            uint64_t seen = game.frames(), begin = 0;
            int done = 0;
            gHardwareMotion = std::string(mode.key).find("_hw") != std::string::npos;
            GLsync last = nullptr;
            const auto start = Clock::now();
            bool measuring = false;
            while (Clock::now() - start < std::chrono::milliseconds(1000)) {
                if (!measuring && Clock::now() - start > std::chrono::milliseconds(200)) {
                    game.take();
                    begin = game.frames();
                    done = 0;
                    measuring = true;
                }
                const uint64_t now = game.frames();
                if (!mode.engine || now == seen) {
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                    continue;
                }
                seen = now;
                if (last) {
                    glClientWaitSync(last, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                    glDeleteSync(last);
                }
                if (full) upscaler.draw();
                gpu.setUpscale(each ? 1 : 0, width, height);
                gpu.ingest((full ? largeSources : sources)[index++ % 2]->external(), width, height);
                if (mode.analyze) gpu.analyze();
                glFlush();
                auto shown = [&] {
                    if (each) gpu.upscale(kScreenW, kScreenH);
                };
                for (int n = 1; n <= mode.generated; ++n) {
                    const float t = float(n) / float(mode.generated + 1);
                    if (mode.crossFade)
                        gpu.drawMix(t, width, height);
                    else
                        gpu.drawPhase(t, width, height);
                    shown();
                    glFlush();
                }
                gpu.drawCurrent(width, height);
                shown();
                last = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                glFlush();
                ++done;
            }
            const uint64_t games = game.frames() - begin;
            const double ms = meanOf(game.take());
            if (last) {
                glClientWaitSync(last, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                glDeleteSync(last);
            }
            if (!mode.engine) alone = ms;
            mode.ms += ms / kRounds;
            mode.perGame += games > 0 ? double(done) / double(games) / kRounds : 0;
            mode.slower.push_back(ms - alone);
        }
    }
    gHardwareMotion = false;
    game.stop();
    ctx.info("%dx%d, game shader %d steps, medians of %d rounds", W, H, steps, kRounds);
    for (Heavy& mode : modes) {
        std::sort(mode.slower.begin(), mode.slower.end());
        mode.cost = (mode.slower[size_t(kRounds / 2 - 1)] + mode.slower[size_t(kRounds / 2)]) / 2;
        ctx.info("%-13s game %5.1f fps, %+5.1f ms a game frame (%.1f to %.1f), %.2f engine frames a game frame",
                 mode.key, 1000 / (modes[0].ms + mode.cost), mode.cost, mode.slower.front(), mode.slower.back(),
                 mode.perGame);
    }
}

}  // namespace

FG_TEST(contention, heavy_game,
        "a game that fills the GPU at about 29 fps and 1320x600: what each multiplier takes from its frame rate") {
    std::vector<Heavy> modes{{"alone", false, false, 0, false},      {"real", true, false, 0, false},
                             {"analysis", true, true, 0, false},     {"x2", true, true, 1, false},
                             {"x3", true, true, 2, false},           {"x6", true, true, 5, false},
                             {"x6_crossfade", true, false, 5, true}, {"analysis_hw", true, true, 0, false},
                             {"x6_hw", true, true, 5, false}};
    int steps = 0;
    measureHeavy(ctx, 1320, 600, steps, modes, 6);
    for (const Heavy& mode : modes) ctx.metric(std::string("heavy_") + mode.key + "_cost_ms", mode.cost, "ms", true);
    FG_CHECK(modes[0].ms > 0.8 * kHeavyMs && modes[0].ms < 1.3 * kHeavyMs,
             "the game alone took %.1f ms, not about %.0f", modes[0].ms, kHeavyMs);
}

// The game's work is all per pixel here, so this is the most a lower
// resolution can give. The first size comes again last, to show a drift.
FG_TEST(contention, heavy_game_resolution, "the same heavy game and x2, x6 at lower resolutions") {
    const int sizes[][2] = {{1320, 600}, {1100, 500}, {880, 400}, {1320, 600}};
    int steps = 0;
    double first = 0, last = 0;
    for (const auto& size : sizes) {
        std::vector<Heavy> modes{
            {"alone", false, false, 0, false}, {"x2", true, true, 1, false}, {"x6", true, true, 5, false}};
        measureHeavy(ctx, size[0], size[1], steps, modes, 4);
        if (modes[0].ms <= 0) return;
        if (first == 0) first = modes[0].ms;
        last = modes[0].ms;
    }
    FG_CHECK(std::abs(last / first - 1) < 0.1, "the GPU's speed changed meanwhile: %.1f and %.1f ms", first, last);
}

// SGSR before the engine makes it work at the screen's size; after it, every
// shown picture is upscaled.
FG_TEST(contention, heavy_game_upscale,
        "the heavy game at lower resolutions, upscaled to 2376x1080 before or after the engine") {
    const int sizes[][2] = {{1320, 600}, {1100, 500}, {880, 400}};
    int steps = 0;
    for (const auto& size : sizes) {
        std::vector<Heavy> modes{{"alone", false, false, 0, false},   {"x2", true, true, 1, false},
                                 {"x2_before", true, true, 1, false}, {"x2_after", true, true, 1, false},
                                 {"x6", true, true, 5, false},        {"x6_before", true, true, 5, false},
                                 {"x6_after", true, true, 5, false}};
        for (Heavy& mode : modes) {
            const std::string key = mode.key;
            if (key.find("before") != std::string::npos) mode.upscale = Upscale::Before;
            if (key.find("after") != std::string::npos) mode.upscale = Upscale::After;
        }
        measureHeavy(ctx, size[0], size[1], steps, modes, 4);
        if (modes[0].ms <= 0) return;
        for (const Heavy& mode : modes)
            ctx.metric("upscale_" + std::to_string(size[1]) + "_" + mode.key + "_cost_ms", mode.cost, "ms", true);
    }
}
