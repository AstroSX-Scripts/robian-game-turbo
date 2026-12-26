// The black hole scene of the app's test screen (blackbox/Bcore/
// src/main/cpp/Utils/FrameGenTestScene.cpp), drawn here with the same shaders,
// uniforms and draw calls, so RenderTap can be tried on it in Termux. Unlike
// the app's scene it renders into a framebuffer with a depth buffer, then
// copies to the window and draws a HUD bar on top, as a game would: that gives
// RenderTap a 3D pass and a HUD pass to find.
#include "gl_loader.h"
#include "blackhole_scene.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

namespace rendertap_test {
namespace {
constexpr int kHalfWidth = 30, kNearEdge = -6, kFarEdge = 24, kSamplesPerCell = 4;
constexpr float kCameraHeight = 3.4f, kCameraDistance = 6.5f, kWellDepth = 2.2f;

// Same sources as FrameGenTestScene.cpp.
const char* kGridVertex = R"(#version 300 es
layout(location = 0) in vec2 aPos;
uniform vec4 uView;
uniform vec3 uCamera;
uniform vec2 uShift;
uniform float uAspect;
uniform float uLookAround;  // 1: the camera turns where it stands, 0: around the hole
out float vFade;
void main() {
    float x = aPos.x - uShift.x;
    float z = aPos.y - uShift.y;
    float r = (x * x + z * z) / (1.5 * 1.5);
    float y = -uCamera.z / (1.0 + r * r);
    z += uLookAround * uCamera.y;
    float rx = x * uView.y - z * uView.x;
    float rz = x * uView.x + z * uView.y;
    float py = y - uCamera.x;
    float pz = rz + (1.0 - uLookAround) * uCamera.y;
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
    float band = smoothstep(uRadius * 1.15, uRadius * 1.3, ring) * (1.0 - smoothstep(uRadius * 1.8, uRadius * 2.6, ring));
    float disc = 1.0 - smoothstep(uRadius * 0.96, uRadius, dist);
    vec3 color = vec3(1.0, 0.6, 0.25) * band * (0.6 + 0.4 * sin(uTime * 3.0 + ring * 7.0));
    oColor = vec4(color * (1.0 - disc), max(band, disc));
}
)";
const char* kHudVertex = R"(#version 300 es
layout(location = 0) in vec2 aPos;
void main() { gl_Position = vec4(aPos, 0.0, 1.0); }
)";
const char* kHudFragment = R"(#version 300 es
precision mediump float;
out vec4 oColor;
void main() { oColor = vec4(1.0, 1.0, 1.0, 0.8); }
)";

GLuint compile(GLenum type, const char* source, std::string& error) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        error = std::string("shader compile failed: ") + log;
    }
    return shader;
}
GLuint program(const char* vertex, const char* fragment, std::string& error) {
    GLuint p = glCreateProgram();
    GLuint v = compile(GL_VERTEX_SHADER, vertex, error), f = compile(GL_FRAGMENT_SHADER, fragment, error);
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok && error.empty()) error = "program link failed";
    glDeleteShader(v);
    glDeleteShader(f);
    return p;
}
}  // namespace

bool runBlackHole(const SceneOptions& options, SceneResult& result) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) {
        result.error = "no EGL display";
        return false;
    }
    const EGLint configAttributes[] = {EGL_RENDERABLE_TYPE,
                                       EGL_OPENGL_ES3_BIT_KHR,
                                       EGL_SURFACE_TYPE,
                                       EGL_PBUFFER_BIT,
                                       EGL_RED_SIZE,
                                       8,
                                       EGL_GREEN_SIZE,
                                       8,
                                       EGL_BLUE_SIZE,
                                       8,
                                       EGL_ALPHA_SIZE,
                                       8,
                                       EGL_NONE};
    EGLConfig config = nullptr;
    EGLint configs = 0;
    if (!eglChooseConfig(display, configAttributes, &config, 1, &configs) || configs < 1) {
        result.error = "no ES3 pbuffer config";
        return false;
    }
    const EGLint surfaceAttributes[] = {EGL_WIDTH, options.width, EGL_HEIGHT, options.height, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(display, config, surfaceAttributes);
    const EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
    if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(display, surface, surface, context)) {
        result.error = "EGL setup failed";
        return false;
    }

    std::string error;
    const GLuint grid = program(kGridVertex, kGridFragment, error);
    const GLuint hole = program(kHoleVertex, kHoleFragment, error);
    const GLuint hud = program(kHudVertex, kHudFragment, error);
    if (!error.empty()) {
        result.error = error;
        return false;
    }

    // Grid lines along x, then along z, as in the app's scene.
    std::vector<float> lines;
    for (int z = kNearEdge; z <= kFarEdge; ++z)
        for (int x = -kHalfWidth * kSamplesPerCell; x < kHalfWidth * kSamplesPerCell; ++x) {
            lines.insert(lines.end(), {float(x) / kSamplesPerCell, float(z), float(x + 1) / kSamplesPerCell, float(z)});
        }
    const size_t across = lines.size() / 2;
    for (int x = -kHalfWidth; x <= kHalfWidth; ++x)
        for (int z = kNearEdge * kSamplesPerCell; z < kFarEdge * kSamplesPerCell; ++z) {
            lines.insert(lines.end(), {float(x), float(z) / kSamplesPerCell, float(x), float(z + 1) / kSamplesPerCell});
        }
    const size_t total = lines.size() / 2;
    const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    const float bar[] = {-0.9f, 0.82f, 0.9f, 0.82f, -0.9f, 0.9f, 0.9f, 0.9f};
    GLuint buffers[3], arrays[3];
    glGenBuffers(3, buffers);
    glGenVertexArrays(3, arrays);
    const float* data[3] = {lines.data(), quad, bar};
    const size_t bytes[3] = {lines.size() * sizeof(float), sizeof(quad), sizeof(bar)};
    for (int i = 0; i < 3; ++i) {
        glBindVertexArray(arrays[i]);
        glBindBuffer(GL_ARRAY_BUFFER, buffers[i]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes[i]), data[i], GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    }

    // The 3D pass: color texture + depth renderbuffer.
    GLuint color = 0, depth = 0, framebuffer = 0;
    glGenTextures(1, &color);
    glBindTexture(GL_TEXTURE_2D, color);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, options.width, options.height);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, options.width, options.height);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        result.error = "scene framebuffer incomplete";
        return false;
    }
    result.sceneFramebuffer = framebuffer;
    result.gridProgram = grid;

    const float aspect = float(options.width) / float(options.height);
    const auto frameTime = std::chrono::milliseconds(options.frameMs);
    for (int frame = 0; frame < options.frames; ++frame) {
        if (options.beforeFrame) options.beforeFrame(frame);
        const auto start = std::chrono::steady_clock::now();
        // The camera circles the hole, 1.5 degrees a frame, and bobs a little.
        const float yaw = 0.0262f * frame, pitch = 0.32f + 0.05f * std::sin(frame * 0.1f);
        const float view[4] = {std::sin(yaw), std::cos(yaw), std::sin(pitch), std::cos(pitch)};
        result.views.push_back({view[0], view[1], view[2], view[3]});

        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, options.width, options.height);
        glClearColor(0.02f, 0.02f, 0.05f, 1.f);
        glClearDepthf(1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glUseProgram(grid);
        glUniform4f(glGetUniformLocation(grid, "uView"), view[0], view[1], view[2], view[3]);
        glUniform3f(glGetUniformLocation(grid, "uCamera"), kCameraHeight, kCameraDistance, kWellDepth);
        glUniform1f(glGetUniformLocation(grid, "uAspect"), aspect);
        glUniform1f(glGetUniformLocation(grid, "uLookAround"), 0.f);
        glBindVertexArray(arrays[0]);
        glUniform2f(glGetUniformLocation(grid, "uShift"), 0.f, 0.02f * frame);
        glDrawArrays(GL_LINES, 0, GLsizei(across));
        glUniform2f(glGetUniformLocation(grid, "uShift"), 0.f, 0.f);
        glDrawArrays(GL_LINES, GLint(across), GLsizei(total - across));

        glDisable(GL_DEPTH_TEST);
        glUseProgram(hole);
        glUniform2f(glGetUniformLocation(hole, "uCenter"), 0.1f * std::sin(yaw), 0.f);
        glUniform1f(glGetUniformLocation(hole, "uRadius"), 0.12f);
        glUniform1f(glGetUniformLocation(hole, "uSquash"), 0.4f);
        glUniform1f(glGetUniformLocation(hole, "uAspect"), aspect);
        glUniform1f(glGetUniformLocation(hole, "uTime"), frame / 60.f);
        glBindVertexArray(arrays[1]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        // Depth is not needed after the 3D pass, as a well-behaved game says.
        const GLenum discard[] = {GL_DEPTH_STENCIL_ATTACHMENT};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, discard);

        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, options.width, options.height, 0, 0, options.width, options.height, GL_COLOR_BUFFER_BIT,
                          GL_NEAREST);

        // HUD on the window, no depth test.
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glUseProgram(hud);
        glBindVertexArray(arrays[2]);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        eglSwapBuffers(display, surface);
        ++result.framesDrawn;
        std::this_thread::sleep_until(start + frameTime);
    }
    glFinish();
    if (GLenum e = glGetError(); e != GL_NO_ERROR) {
        char text[64];
        std::snprintf(text, sizeof(text), "GL error 0x%x", e);
        result.error = text;
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglDestroySurface(display, surface);
    return result.error.empty();
}

}  // namespace rendertap_test
