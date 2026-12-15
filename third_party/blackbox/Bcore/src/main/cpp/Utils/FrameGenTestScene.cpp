// Black hole scene rendered through frame generation, for the app's test screen
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <atomic>
#include <cmath>
#include <ctime>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "engine/Engine.h"
#include "engine/FrameGenV2/FrameGenV2.h"

namespace {
constexpr const char* kTag = "VirtualFrameGen";
constexpr int kHalfWidth = 30;
constexpr int kNearEdge = -6;
constexpr int kFarEdge = 24;
constexpr int kSamplesPerCell = 4;
constexpr float kCameraHeight = 3.4f;
constexpr float kCameraDistance = 6.5f;
constexpr float kWellDepth = 2.2f;
constexpr float kWellRadius = 1.5f;
constexpr float kFocal = 2.2f;

const char* kGridVertex = R"(#version 300 es
layout(location = 0) in vec2 aPos;
uniform vec4 uView;
uniform vec3 uCamera;
uniform vec2 uShift;
uniform float uAspect;
out float vFade;
void main() {
    float x = aPos.x - uShift.x;
    float z = aPos.y - uShift.y;
    float r = (x * x + z * z) / (1.5 * 1.5);
    float y = -uCamera.z / (1.0 + r * r);
    float rx = x * uView.y - z * uView.x;
    float rz = x * uView.x + z * uView.y;
    float py = y - uCamera.x;
    float pz = rz + uCamera.y;
    float depth = pz * uView.w - py * uView.z;
    float up = py * uView.w + pz * uView.z;
    if (depth < 0.35) {
        gl_Position = vec4(3.0, 3.0, 1.0, 1.0);
        vFade = 0.0;
        return;
    }
    gl_Position = vec4(2.2 * rx / depth / uAspect, 2.2 * up / depth, 0.0, 1.0);
    vFade = clamp(1.0 - depth / 26.0, 0.0, 1.0);
}
)";

const char* kGridFragment = R"(#version 300 es
precision mediump float;
in float vFade;
out vec4 oColor;
void main() {
    oColor = vec4(0.62, 0.7, 0.9, 0.55 * vFade);
}
)";

const char* kHoleVertex = R"(#version 300 es
layout(location = 0) in vec2 aPos;
out vec2 vNdc;
void main() {
    vNdc = aPos;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

const char* kHoleFragment = R"(#version 300 es
precision highp float;
in vec2 vNdc;
uniform vec2 uCenter;
uniform float uRadius;
uniform float uSquash;
uniform float uAspect;
uniform float uTime;
out vec4 oColor;
void main() {
    vec2 d = vec2((vNdc.x - uCenter.x) * uAspect, vNdc.y - uCenter.y);
    float dist = length(d);
    float ring = length(vec2(d.x, d.y / uSquash));
    float angle = atan(d.y / uSquash, d.x);
    float inner = uRadius * 1.15;
    float outer = uRadius * 2.6;
    float band = smoothstep(inner, inner * 1.12, ring) * (1.0 - smoothstep(outer * 0.7, outer, ring));
    float swirl = 0.5 + 0.5 * sin(angle * 6.0 - uTime * 3.0 + ring / uRadius * 7.0);
    float swirl2 = 0.5 + 0.5 * sin(angle * 13.0 + uTime * 1.7 - ring / uRadius * 4.0);
    float heat = clamp(1.4 - (ring - inner) / (outer - inner) * 1.4, 0.0, 1.0);
    vec3 hot = mix(vec3(1.0, 0.45, 0.1), vec3(1.0, 0.95, 0.8), heat * heat);
    float glow = exp(-(ring - uRadius) * 2.2 / uRadius) * 0.5;
    vec3 color = hot * band * (0.45 + 0.35 * swirl + 0.2 * swirl2) + vec3(1.0, 0.6, 0.25) * glow * 0.35;
    float alpha = clamp(band * 0.95 + glow * 0.35, 0.0, 1.0);
    float disc = 1.0 - smoothstep(uRadius * 0.96, uRadius, dist);
    float photon = smoothstep(uRadius, uRadius * 1.04, dist) * (1.0 - smoothstep(uRadius * 1.04, uRadius * 1.12, dist));
    color += vec3(1.0, 0.85, 0.6) * photon * 0.8;
    alpha = max(alpha, photon * 0.8);
    color *= 1.0 - disc;
    alpha = mix(alpha, 1.0, disc);
    oColor = vec4(color, alpha);
}
)";

int64_t nowNs() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return int64_t(time.tv_sec) * 1000000000LL + time.tv_nsec;
}

GLuint compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Test scene shader failed: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint program(const char* vertex, const char* fragment) {
    GLuint v = compile(GL_VERTEX_SHADER, vertex), f = compile(GL_FRAGMENT_SHADER, fragment);
    if (!v || !f) return 0;
    GLuint result = glCreateProgram();
    glAttachShader(result, v);
    glAttachShader(result, f);
    glLinkProgram(result);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(result, GL_LINK_STATUS, &ok);
    return ok ? result : 0;
}

struct Stats {
    std::atomic<int> native{0}, generated{0}, frameTenths{0};
};
Stats stats;

void publish(int native, int generated, int, int frameTenths) {
    stats.native = native;
    stats.generated = generated;
    stats.frameTenths = frameTenths;
}

class Scene {
public:
    Scene(ANativeWindow* window, int width, int height) : window_(window), width_(width), height_(height) {}
    ~Scene() { stop(); }

    void start() {
        running_ = true;
        thread_ = std::thread([this] { run(); });
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (window_) {
            ANativeWindow_release(window_);
            window_ = nullptr;
        }
    }

    std::atomic<float> yaw{0.f}, pitch{0.f};
    std::atomic<int> fpsCap{0}, cpuLoad{0};

private:
    void run() {
        std::shared_ptr<fgv2::Session> session;
        ANativeWindow* target = window_;
        if (fgv2::multiplier() > 1) {
            session = fgv2::createSession(window_, width_, height_);
            if (session) target = fgv2::sessionWindow(session);
        }
        EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(display, nullptr, nullptr);
        const EGLint configAttributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint count = 0;
        eglChooseConfig(display, configAttributes, &config, 1, &count);
        if (!config) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Test scene: no EGL config");
            fgv2::destroySession(session);
            return;
        }
        EGLint visual = 0;
        if (!eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visual) || visual <= 0)
            visual = WINDOW_FORMAT_RGBA_8888;
        if (session) ANativeWindow_setBuffersGeometry(target, width_, height_, visual);
        const EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
        EGLSurface surface = eglCreateWindowSurface(display, config, target, nullptr);
        if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE || !eglMakeCurrent(display, surface, surface, context)) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Test scene: EGL setup failed 0x%x", eglGetError());
            if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            fgv2::destroySession(session);
            return;
        }
        eglSwapInterval(display, 0);
        EGLint surfaceWidth = width_, surfaceHeight = height_;
        eglQuerySurface(display, surface, EGL_WIDTH, &surfaceWidth);
        eglQuerySurface(display, surface, EGL_HEIGHT, &surfaceHeight);
        __android_log_print(ANDROID_LOG_INFO, kTag, "Test scene %dx%d frame generation %s", surfaceWidth, surfaceHeight,
                            session ? "on" : "off");

        const GLuint grid = program(kGridVertex, kGridFragment);
        const GLuint hole = program(kHoleVertex, kHoleFragment);
        std::vector<float> lines;
        for (int row = kNearEdge; row <= kFarEdge; ++row)
            for (int i = 0; i < kHalfWidth * 2 * kSamplesPerCell; ++i) {
                const float x0 = -kHalfWidth + float(i) / kSamplesPerCell, x1 = x0 + 1.f / kSamplesPerCell;
                lines.insert(lines.end(), {x0, float(row), x1, float(row)});
            }
        const size_t acrossVertices = lines.size() / 2;
        for (int column = -kHalfWidth; column <= kHalfWidth; ++column)
            for (int i = 0; i < (kFarEdge - kNearEdge) * kSamplesPerCell; ++i) {
                const float z0 = kNearEdge + float(i) / kSamplesPerCell, z1 = z0 + 1.f / kSamplesPerCell;
                lines.insert(lines.end(), {float(column), z0, float(column), z1});
            }
        const size_t lineVertices = lines.size() / 2;
        const float quad[] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};
        GLuint buffers[2] = {};
        glGenBuffers(2, buffers);
        glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(lines.size() * sizeof(float)), lines.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        GLuint arrays[2] = {};
        glGenVertexArrays(2, arrays);
        for (int i = 0; i < 2; ++i) {
            glBindVertexArray(arrays[i]);
            glBindBuffer(GL_ARRAY_BUFFER, buffers[i]);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glLineWidth(1.f);

        const int64_t begin = nowNs();
        int64_t deadline = begin;
        const float aspect = float(surfaceWidth) / float(surfaceHeight);
        while (running_) {
            const int64_t frameStart = nowNs();
            const float time = float(double(frameStart - begin) * 1e-9);
            const int load = cpuLoad.load();
            if (load > 0) {
                const int64_t busyUntil = frameStart + int64_t(load) * 300000LL;
                while (nowNs() < busyUntil) {}
            }
            const float baseDrift = time * 0.25f;
            const float drift = baseDrift - std::floor(baseDrift);
            const float pitchValue = std::atan2(kCameraHeight, kCameraDistance) + pitch.load();
            const float range = std::hypot(kCameraHeight, kCameraDistance);
            const float cameraHeight = range * std::sin(pitchValue), cameraDistance = range * std::cos(pitchValue);
            const float yawValue = yaw.load();
            const float sinYaw = std::sin(yawValue), cosYaw = std::cos(yawValue);
            const float sinPitch = std::sin(pitchValue), cosPitch = std::cos(pitchValue);

            glViewport(0, 0, surfaceWidth, surfaceHeight);
            glClearColor(0.f, 0.f, 0.f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            glUseProgram(grid);
            glUniform4f(glGetUniformLocation(grid, "uView"), sinYaw, cosYaw, sinPitch, cosPitch);
            glUniform3f(glGetUniformLocation(grid, "uCamera"), cameraHeight, cameraDistance, kWellDepth);
            glUniform1f(glGetUniformLocation(grid, "uAspect"), aspect);
            glBindVertexArray(arrays[0]);
            glUniform2f(glGetUniformLocation(grid, "uShift"), 0.f, drift);
            glDrawArrays(GL_LINES, 0, GLsizei(acrossVertices));
            glUniform2f(glGetUniformLocation(grid, "uShift"), 0.f, 0.f);
            glDrawArrays(GL_LINES, GLint(acrossVertices), GLsizei(lineVertices - acrossVertices));

            const float py = -kWellDepth - cameraHeight;
            const float depth = cameraDistance * cosPitch - py * sinPitch;
            const float up = py * cosPitch + cameraDistance * sinPitch;
            const float centerX = 0.f;
            const float centerY = depth > 0.1f ? kFocal * up / depth : 0.f;
            const float radius = depth > 0.1f ? kFocal * kWellRadius * 0.45f / depth : 0.f;
            glUseProgram(hole);
            glUniform2f(glGetUniformLocation(hole, "uCenter"), centerX, centerY);
            glUniform1f(glGetUniformLocation(hole, "uRadius"), radius);
            glUniform1f(glGetUniformLocation(hole, "uSquash"), std::fmax(0.25f, std::fabs(sinPitch)));
            glUniform1f(glGetUniformLocation(hole, "uAspect"), aspect);
            glUniform1f(glGetUniformLocation(hole, "uTime"), time);
            glBindVertexArray(arrays[1]);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

            const int64_t swapStart = nowNs();
            const EGLBoolean swapped = eglSwapBuffers(display, surface);
            if (swapped) {
                if (session) {
                    fgv2::sourceQueued(session);
                    fgv2::sourceWaits(session, 0, nowNs() - swapStart);
                }
                rgt::engine::recordNativeFrame();
            }
            const int cap = fpsCap.load();
            if (cap > 0) {
                deadline += 1000000000LL / cap;
                const int64_t now = nowNs();
                if (deadline < now) {
                    deadline = now;
                } else {
                    timespec wake{time_t(deadline / 1000000000LL), long(deadline % 1000000000LL)};
                    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr) == EINTR) {}
                }
            } else {
                deadline = nowNs();
            }
        }
        glFinish();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, surface);
        fgv2::destroySession(session);
        eglDestroyContext(display, context);
    }

    ANativeWindow* window_;
    int width_, height_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

std::unique_ptr<Scene> scene;
std::atomic<float> cameraYaw{0.f}, cameraPitch{0.f};
std::atomic<int> sceneFps{0}, sceneLoad{0};
}  // namespace

extern "C" {
JNIEXPORT jboolean JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_startVirtualTestScene(JNIEnv* env, jclass, jobject surface, jint width, jint height) {
    scene.reset();
    ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    if (!window || width <= 0 || height <= 0) {
        if (window) ANativeWindow_release(window);
        return JNI_FALSE;
    }
    rgt::engine::setFpsPublisher(publish);
    rgt::engine::startFrameGenerationOutput();
    scene = std::make_unique<Scene>(window, width, height);
    scene->yaw = cameraYaw.load();
    scene->pitch = cameraPitch.load();
    scene->fpsCap = sceneFps.load();
    scene->cpuLoad = sceneLoad.load();
    scene->start();
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_stopVirtualTestScene(JNIEnv*, jclass) {
    scene.reset();
    stats.native = stats.generated = stats.frameTenths = 0;
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualTestCamera(JNIEnv*, jclass, jfloat yaw, jfloat pitch) {
    cameraYaw = yaw;
    cameraPitch = pitch;
    if (scene) {
        scene->yaw = yaw;
        scene->pitch = pitch;
    }
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualTestLoad(JNIEnv*, jclass, jint fps, jint cpuPercent) {
    sceneFps = fps;
    sceneLoad = cpuPercent;
    if (scene) {
        scene->fpsCap = fps;
        scene->cpuLoad = cpuPercent;
    }
}

JNIEXPORT jintArray JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_getVirtualTestStats(JNIEnv* env, jclass) {
    const jint values[3] = {stats.native.load(), stats.generated.load(), stats.frameTenths.load()};
    jintArray result = env->NewIntArray(3);
    if (result) env->SetIntArrayRegion(result, 0, 3, values);
    return result;
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_applyVirtualConfig(JNIEnv* env, jclass, jstring text) {
    if (!text) return;
    const char* chars = env->GetStringUTFChars(text, nullptr);
    if (!chars) return;
    rgt::engine::applyConfigText(chars);
    env->ReleaseStringUTFChars(text, chars);
}
}
