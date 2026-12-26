// RenderLog on the phone: draws the black hole test scene through RenderLog's
// wrappers and checks that the log holds what frame generation needs to know:
// the scene's shaders and uniforms (its camera), its framebuffer with a depth
// buffer, a whole frame call by call, the 3D pass and the HUD pass, and the
// calls per frame. Run with tests/device/run.sh --suite=renderlog.
#include "gl_loader.h"
#include "blackhole_scene.h"
#include "vulkan_map_checks.h"
#include "renderlog/renderlog.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace renderlog_test;

std::mutex gLinesMutex;
std::vector<std::string> gLines;
void collect(const char* line) {
    std::lock_guard<std::mutex> lock(gLinesMutex);
    gLines.emplace_back(line);
}
bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

struct Check {
    const char* name;
    std::function<bool(std::string&)> run;  // fills the reason on failure
};

constexpr int kCaptured = 40;  // the frame captured whole
constexpr int kDrawsPerFrame = 4;

// The lines between "=== capture begin f<frame>" and the next "=== capture end".
std::vector<std::string> captureOf(int frame) {
    std::vector<std::string> out;
    const std::string begin = "=== capture begin f" + std::to_string(frame) + ":";
    bool inside = false;
    for (const std::string& line : gLines) {
        if (!inside && line.compare(0, begin.size(), begin) == 0)
            inside = true;
        else if (inside && line.compare(0, 17, "=== capture end f") == 0)
            break;
        else if (inside)
            out.push_back(line);
    }
    return out;
}
std::vector<float> floatsAfter(const std::string& line, const std::string& marker) {
    std::vector<float> values;
    const size_t at = line.find(marker);
    if (at == std::string::npos) return values;
    std::istringstream in(line.substr(at + marker.size()));
    float v;
    while (in >> v) values.push_back(v);
    return values;
}
}  // namespace

int main(int argc, char** argv) {
    std::string only, logPath = "renderlog_log.txt";
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list"))
            list = true;
        else if (!std::strncmp(argv[i], "--only=", 7))
            only = argv[i] + 7;
        else if (!std::strncmp(argv[i], "--log=", 6))
            logPath = argv[i] + 6;
        else if (!std::strcmp(argv[i], "--help")) {
            std::printf("renderlog_device_test [--list] [--only=part] [--log=file]\n");
            return 0;
        }
        // run.sh's own arguments (--save=, --group=) mean nothing here.
    }

    fgtest::gl::Libraries libraries;
    std::string loadError;
    const bool loaded = fgtest::gl::load(libraries, loadError);
    int wrapped = 0;
    SceneResult scene;
    double directNs = 0, wrappedNs = 0;
    if (loaded && !list) {
        robian::render_log::Options options;
        options.enabled = true;
        options.firstCalls = 3;
        options.captureEverySeconds = 0;  // only the frame asked for below
        options.summarySeconds = 1;
        robian::render_log::setLineSink(collect);
        robian::render_log::configure(options);
        wrapped = routeLoader();
        SceneOptions sceneOptions;
        sceneOptions.beforeFrame = [](int frame) {
            if (frame == kCaptured - 1) robian::render_log::requestCapture();
        };
        runBlackHole(sceneOptions, scene);

        // The cost of a wrapped call against the driver's own, on a call
        // RenderLog decodes (a uniform), outside a capture. Needs a context:
        // the scene released its own, so time it on a fresh one only when
        // the scene ran.
        if (scene.error.empty()) {
            EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
            const EGLint configAttributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE,
                                               EGL_PBUFFER_BIT, EGL_NONE};
            EGLConfig config = nullptr;
            EGLint count = 0;
            eglChooseConfig(display, configAttributes, &config, 1, &count);
            const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
            EGLSurface surface = eglCreatePbufferSurface(display, config, size);
            const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
            EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
            if (count > 0 && eglMakeCurrent(display, surface, surface, context)) {
                constexpr int kCalls = 200000;
                auto time = [&](auto&& call) {
                    const auto start = std::chrono::steady_clock::now();
                    for (int i = 0; i < kCalls; ++i) call(i);
                    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() /
                           kCalls;
                };
                directNs = time([](int i) { directUniform1f(-1, float(i)); });
                wrappedNs = time([](int i) { glUniform1f(-1, float(i)); });
                eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        }
        robian::render_log::configure({});
        std::ofstream out(logPath);
        for (const std::string& line : gLines) out << line << '\n';
    }

    const std::string fbo = std::to_string(scene.sceneFramebuffer);
    const std::string grid = std::to_string(scene.gridProgram);
    std::vector<Check> checks = {
        {"driver.loads",
         [&](std::string& why) {
             why = loadError;
             return loaded;
         }},
        {"renderlog.routes_every_function",
         [&](std::string& why) {
             why = std::to_string(wrapped) + " functions got a wrapper";
             return wrapped >= 80;
         }},
        {"renderlog.scene_draws",
         [&](std::string& why) {
             why = scene.error.empty() ? std::to_string(scene.framesDrawn) + " frames" : scene.error;
             return scene.error.empty() && scene.framesDrawn == 90;
         }},
        {"renderlog.first_calls_logged",
         [&](std::string& why) {
             for (const auto& line : gLines)
                 if (line.compare(0, 6, "first ") == 0 && contains(line, " glDrawArrays(mode=0x1, first=0, count="))
                     return true;
             why = "no first-call line for glDrawArrays(GL_LINES)";
             return false;
         }},
        {"renderlog.shader_source",
         [&](std::string& why) {
             for (const auto& line : gLines)
                 if (contains(line, " | ") && contains(line, "uniform vec4 uView;")) return true;
             why = "the grid's vertex shader source is not in the log";
             return false;
         }},
        {"renderlog.program_uniforms",
         [&](std::string& why) {
             const std::string want = "program " + grid + " uniform uView loc ";
             for (const auto& line : gLines)
                 if (line.compare(0, want.size(), want) == 0) return true;
             why = "no '" + want + "' line";
             return false;
         }},
        {"renderlog.depth_attachment",
         [&](std::string& why) {
             for (const auto& line : gLines)
                 if (line.compare(0, 9 + fbo.size(), "fbo: fbo " + fbo) == 0 && contains(line, "DEPTH_STENCIL=rb") &&
                     contains(line, "DEPTH24_STENCIL8"))
                     return true;
             why = "framebuffer " + fbo + " with its depth renderbuffer is not in the log";
             return false;
         }},
        {"renderlog.capture_whole_frame",
         [&](std::string& why) {
             const auto lines = captureOf(kCaptured);
             int draws = 0;
             const std::string prefix = "call f" + std::to_string(kCaptured) + " ";
             for (const auto& line : lines)
                 if (line.compare(0, prefix.size(), prefix) == 0 && contains(line, " glDrawArrays(")) ++draws;
             why = std::to_string(lines.size()) + " lines, " + std::to_string(draws) + " draws (want " +
                   std::to_string(kDrawsPerFrame) + ")";
             return !lines.empty() && draws == kDrawsPerFrame;
         }},
        {"renderlog.camera_uniform_values",
         [&](std::string& why) {
             if (scene.views.size() <= size_t(kCaptured)) {
                 why = "scene did not reach the captured frame";
                 return false;
             }
             const auto& want = scene.views[kCaptured];
             const std::string marker = "uniform prog " + grid + " loc ";
             for (const auto& line : captureOf(kCaptured)) {
                 if (line.compare(0, marker.size(), marker) != 0 || !contains(line, " uView vec4 x1")) continue;
                 const auto got = floatsAfter(line, "[0..]");
                 bool same = got.size() == 4;
                 for (size_t i = 0; same && i < 4; ++i) same = std::fabs(got[i] - want[i]) < 1e-4f;
                 char text[160];
                 std::snprintf(text, sizeof(text), "logged %zu values, want %.5f %.5f %.5f %.5f", got.size(), want[0],
                               want[1], want[2], want[3]);
                 why = text;
                 return same;
             }
             why = "no uView value in the captured frame";
             return false;
         }},
        {"renderlog.passes_scene_and_hud",
         [&](std::string& why) {
             bool scenePass = false, hudPass = false;
             for (const auto& line : gLines) {
                 if (line.compare(0, 7, "  pass ") != 0) continue;
                 if (contains(line, "fbo " + fbo + " ") && contains(line, "[3D scene?]") &&
                     contains(line, "invalidate DEPTH_STENCIL"))
                     scenePass = true;
                 if (contains(line, "fbo 0 (window)") && contains(line, "[HUD?]")) hudPass = true;
             }
             why = std::string("3D pass ") + (scenePass ? "found" : "missing") + ", HUD pass " +
                   (hudPass ? "found" : "missing");
             return scenePass && hudPass;
         }},
        {"renderlog.calls_per_frame",
         [&](std::string& why) {
             for (const auto& line : gLines)
                 if (contains(line, "per frame:") && contains(line, "glDrawArrays 4.0")) return true;
             why = "no summary with glDrawArrays 4.0 per frame";
             return false;
         }},
        {"renderlog.wrapper_cost",
         [&](std::string& why) {
             char text[96];
             std::snprintf(text, sizeof(text), "glUniform1f %.0f ns direct, %.0f ns wrapped", directNs, wrappedNs);
             why = text;
             return directNs > 0 && wrappedNs - directNs < 20000;
         }},
    };
    // After the scene: both count RenderLog's frames.
    for (auto& check : vulkanMapChecks(list)) checks.push_back({check.name, check.run});

    int failed = 0, ran = 0;
    for (const Check& check : checks) {
        if (!only.empty() && !contains(check.name, only)) continue;
        if (list) {
            std::printf("%s\n", check.name);
            continue;
        }
        std::string why;
        const bool ok = check.run(why);
        ++ran;
        if (!ok) ++failed;
        std::printf("[%s] %s%s%s\n", ok ? "  OK  " : " FAIL ", check.name, why.empty() ? "" : "  ", why.c_str());
    }
    if (!list)
        std::printf("%d of %d passed; RenderLog's log (%zu lines): %s\n", ran - failed, ran, gLines.size(),
                    logPath.c_str());
    return failed ? 1 : 0;
}
