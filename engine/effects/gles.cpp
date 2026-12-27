// The GLES effects: settings, per-surface state, window copies, the motion blur pass and the draw that runs every
// effect.
#include "gles_internal.h"

namespace virtual_blur {
namespace gles_effects {
static std::atomic<bool> active{false};
std::atomic<unsigned> generation{0};
static std::mutex configMutex;
static Settings config;
uint64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
struct State {
    int width, height, historyWidth, historyHeight;
    Settings options;
    // The window's frame. At a smaller history scale the last two frames are
    // made from it; at full scale it is one of them (see drawGles).
    WindowCopy copies[2];
    Image scaled[2], flow, guide;
    GLuint vao = 0, programs[3]{};
    unsigned write = 0, version = 0;
    uint64_t last = 0;
    bool history = false, failed = false, announced = false;
    State(int w, int h, Settings settings)
        : width(w),
          height(h),
          historyWidth((w + settings.scale - 1) / settings.scale),
          historyHeight((h + settings.scale - 1) / settings.scale),
          options(settings) {}
    void release() {
        for (Image* image :
             {static_cast<Image*>(&copies[0]), static_cast<Image*>(&copies[1]), &scaled[0], &scaled[1], &flow, &guide})
            image->release();
        if (vao) glDeleteVertexArrays(1, &vao);
        for (auto p : programs)
            if (p) glDeleteProgram(p);
    }
};
std::mutex registry;
static States<State> blurStates;
States<ColorState> colorStates;
States<UpscaleState> upscaleStates;
States<AntiAliasState> antiAliasStates;
States<BlendState> blendStates;
void drainErrors() {
    for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; ++i) {}
}
static GLuint shader(GLenum kind, const char* source) {
    GLuint s = glCreateShader(kind);
    glShaderSource(s, 1, &source, nullptr);
    glCompileShader(s);
    GLint okay = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char error[512]{};
        glGetShaderInfoLog(s, sizeof(error), nullptr, error);
        __android_log_print(ANDROID_LOG_WARN, "VirtualMotionBlur", "Shader: %s", error);
        glDeleteShader(s);
        return 0;
    }
    return s;
}
// The vertex shader must use the fragment shader's GLSL ES version to link.
GLuint program(const char* fragment, const char* version) {
    const std::string vertexSource =
        std::string(version) +
        "precision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0,1);}";
    GLuint v = shader(GL_VERTEX_SHADER, vertexSource.c_str()), f = shader(GL_FRAGMENT_SHADER, fragment);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint okay = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &okay);
    if (!okay) {
        char error[2048]{};
        glGetProgramInfoLog(p, sizeof(error), nullptr, error);
        __android_log_print(ANDROID_LOG_ERROR, "VirtualMotionBlur", "Program link: %s", error);
        glDeleteProgram(p);
        return 0;
    }
    glUseProgram(p);
    const char* names[] = {"previousFrame", "currentFrame", "flowFrame", "guideFrame", "currentHistoryFrame"};
    for (int i = 0; i < 5; ++i) glUniform1i(glGetUniformLocation(p, names[i]), i);
    return p;
}
WindowFormat windowFormat() {
    WindowFormat f;
    GLint red = 0, green = 0, blue = 0, alpha = 0, sampleBuffers = 0;
    glGetIntegerv(GL_RED_BITS, &red);
    glGetIntegerv(GL_GREEN_BITS, &green);
    glGetIntegerv(GL_BLUE_BITS, &blue);
    glGetIntegerv(GL_ALPHA_BITS, &alpha);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
    if (sampleBuffers > 0) {
        glGetIntegerv(GL_SAMPLES, &f.samples);
        f.samples = std::max<GLint>(f.samples, 1);
    }
    f.alpha = alpha > 0;
    f.deep = red > 10;
    ColorFormat& c = f.color;
    if (red == 5 && green == 6 && blue == 5)
        c = {GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5};
    else if (red == 10 && green == 10 && blue == 10 && alpha == 2)
        c = {GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV};
    else if (red == 8 && green == 8 && blue == 8 && alpha == 0)
        c = {GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE};
    // An sRGB window (Unity in linear color space) copies only into an sRGB
    // texture: a texture copy or a multisample resolve into a linear one is
    // refused (GL_INVALID_OPERATION). Sampling decodes it, the window encodes
    // the upscaled result again.
    GLint encoding = GL_LINEAR;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &encoding);
    drainErrors();
    if (encoding == GL_SRGB && red == 8 && green == 8 && blue == 8)
        c = {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, true};
    __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "GLES window R%dG%dB%dA%d%s samples=%d", red, green, blue,
                        alpha, c.srgb ? " sRGB" : "", f.samples);
    return f;
}
GLuint sourceTexture(const ColorFormat& f, int width, int height, GLenum filter) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(f.internal), width, height, 0, f.format, f.type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GLint(filter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GLint(filter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}
bool Image::create(int w, int h, const ColorFormat& format, GLenum filter) {
    release();
    width = w;
    height = h;
    color = format;
    texture = sourceTexture(color, width, height, filter);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    return glGetError() == GL_NO_ERROR && glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
bool WindowCopy::create(int w, int h, bool blits, bool image) {
    width = w;
    height = h;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    const WindowFormat f = windowFormat();
    // A blit resolves a multisampled window on every driver, a texture copy on some.
    mayBlit = blits;
    blit = f.samples > 0 && mayBlit;
    if (f.deep) {
        __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale",
                            "GLES windows of more than 10 bits a channel cannot be copied");
        return false;
    }
    // A texture copy cannot add the alpha that sRGB render targets always have.
    if (f.color.srgb && !f.alpha && !blit && !image) {
        color = {GL_SRGB8, GL_RGB, GL_UNSIGNED_BYTE, true};
        texture = sourceTexture(color, width, height);
        return glGetError() == GL_NO_ERROR;
    }
    return Image::create(w, h, f.color);
}
// A copy refused is retried with a blit only where that is safe: Adreno
// refuses it for a pre-rotated window (a landscape game on a portrait phone,
// its buffer stored rotated), and a blit then reads the buffer's own
// orientation, a rotated region (Stardew Valley showed a corner of its frame,
// stretched).
bool WindowCopy::take(const char* tag) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    GLint readBuffer = GL_BACK;
    glGetIntegerv(GL_READ_BUFFER, &readBuffer);
    if (readBuffer != GL_BACK) glReadBuffer(GL_BACK);
    GLenum error = GL_NO_ERROR;
    if (!blit) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, texture);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
        error = glGetError();
        blit = error != GL_NO_ERROR && mayBlit && fbo;
    }
    if (blit) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        error = glGetError();
    }
    if (readBuffer != GL_BACK) glReadBuffer(GLenum(readBuffer));
    if (error != GL_NO_ERROR)
        __android_log_print(ANDROID_LOG_WARN, tag,
                            "GLES back buffer copy failed %dx%d (0x%x); disabled for this window", width, height,
                            error);
    return error == GL_NO_ERROR;
}
static bool initialize(State& s) {
    uint64_t pixels = uint64_t(s.historyWidth) * s.historyHeight;
    uint64_t memory = pixels * 8 + uint64_t((s.historyWidth + 15) / 16) * ((s.historyHeight + 15) / 16) * 4 + 4;
    const bool scaled = s.options.scale > 1;
    if (scaled) memory += uint64_t(s.width) * s.height * 4;
    if (memory > uint64_t(s.options.memoryMb) * 1024 * 1024) return false;
    glActiveTexture(GL_TEXTURE0);
    glGenVertexArrays(1, &s.vao);
    // A window that may be stored pre-rotated is blitted too when the copy is
    // refused, as this effect always did.
    if (!s.copies[0].create(s.width, s.height, true, scaled) ||
        (!scaled && !s.copies[1].create(s.width, s.height, true)))
        return false;
    if (scaled)
        for (Image& image : s.scaled)
            if (!image.create(s.historyWidth, s.historyHeight, s.copies[0].color)) return false;
    if (!s.flow.create((s.historyWidth + 15) / 16, (s.historyHeight + 15) / 16) || !s.guide.create(1, 1)) return false;
    const char* sources[] = {guideFragment, motionFragment, resolveFragment};
    for (int i = 0; i < 3; ++i) {
        s.programs[i] = program(sources[i]);
        if (!s.programs[i]) return false;
    }
    return true;
}
// Draws |stage| over all of |target|, 0 for the window (within a WindowTarget).
static void use(State& s, int stage, GLuint target, int w, int h, float strength) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
    GLuint p = s.programs[stage];
    glUseProgram(p);
    glViewport(0, 0, w, h);
    glUniform2f(glGetUniformLocation(p, "mbExtent"), stage == 2 ? s.width : s.historyWidth,
                stage == 2 ? s.height : s.historyHeight);
    glUniform2f(glGetUniformLocation(p, "mbFlowScale"), float(s.width) / s.historyWidth,
                float(s.height) / s.historyHeight);
    glUniform1f(glGetUniformLocation(p, "mbDebug"), s.options.debug ? 1.f : 0.f);
    glUniform1f(glGetUniformLocation(p, "mbStrength"), strength);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
}  // namespace gles_effects
Settings settings() {
    std::lock_guard<std::mutex> lock(configMutex);
    return config;
}
bool enabled() { return active.load() && settings().strength > 0; }
bool colorCorrectionEnabled() { return !settings().color.identity(); }
int antiAliasing() { return settings().antiAliasing; }
void smaaParameters(const Settings& options, float out[4]) {
    // SMAA.hlsl's presets. Corner rounding 100 rounds nothing: corner
    // detection off, as the low and medium presets have it.
    static constexpr float presets[4][4] = {
        {0.15f, 4.f, 0.f, 100.f}, {0.1f, 8.f, 0.f, 100.f}, {0.1f, 16.f, 8.f, 25.f}, {0.05f, 32.f, 16.f, 25.f}};
    const int quality = std::clamp(options.smaaQuality, 0, 3);
    for (int i = 0; i < 4; ++i) out[i] = presets[quality][i];
}
void fxaaParameters(const Settings& options, float out[4]) {
    const float precision = std::clamp(options.fxaaPrecision, 0.f, 1.f);
    out[0] = std::clamp(options.fxaaStrength, 0.f, 1.f);
    // FXAA 3.11's range: 0.333 (fastest) to 0.063 (overkill); 0.166 is its default.
    out[1] = 0.25f + (0.063f - 0.25f) * precision;
    out[2] = 0.0833f + (0.0312f - 0.0833f) * precision;
    // Edge-end search steps: 4 to 12.
    out[3] = std::round(4.f + 8.f * precision);
}
unsigned configGeneration() { return generation.load(); }
void configure(bool value) {
    active = value;
    ++generation;
}
void configureSettings(const Settings& value) {
    {
        std::lock_guard<std::mutex> lock(configMutex);
        config = value;
    }
    ++generation;
}
namespace gles_effects {
// A query or transform feedback still active at swap is game state that a
// draw would corrupt.
bool gameStateActive() {
    for (const GLenum kind : {GL_ANY_SAMPLES_PASSED, GL_ANY_SAMPLES_PASSED_CONSERVATIVE}) {
        GLint query = 0;
        glGetQueryiv(kind, GL_CURRENT_QUERY, &query);
        if (query) return true;
    }
    GLboolean feedback = GL_FALSE;
    glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE, &feedback);
    return feedback;
}
// What an effect needs to read the window and draw over it: |surface| current
// for both in a GLES 3 context, a size, and no game state in the way (this
// frame then goes without). Returns the context, or none. Errors the game left
// behind are cleared: they must not count as a failure of the effect.
EGLContext effectContext(EGLDisplay display, EGLSurface surface, EGLint& width, EGLint& height) {
    const EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT || eglGetCurrentSurface(EGL_DRAW) != surface ||
        eglGetCurrentSurface(EGL_READ) != surface)
        return EGL_NO_CONTEXT;
    if (!currentContextSupportsGles3(display)) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true))
            __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale",
                                "GLES effects need GLES 3; the game's context is %s",
                                reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        return EGL_NO_CONTEXT;
    }
    if (!eglQuerySurface(display, surface, EGL_WIDTH, &width) ||
        !eglQuerySurface(display, surface, EGL_HEIGHT, &height) || width <= 0 || height <= 0 ||
        uint64_t(width) * height > 16777216 || gameStateActive())
        return EGL_NO_CONTEXT;
    drainErrors();
    return context;
}
}  // namespace gles_effects

void drawGles(EGLDisplay display, EGLSurface surface, int64_t intervalNs) {
    if (!enabled()) return;
    EGLint w = 0, h = 0;
    const EGLContext context = effectContext(display, surface, w, h);
    if (context == EGL_NO_CONTEXT) return;
    std::lock_guard<std::mutex> lock(registry);
    blurStates.collect(context);
    Saved saved;
    const Settings options = settings();
    auto& pointer = blurStates.find(context, surface, [&](const State& s) {
        return s.width == w && s.height == h && s.options.scale == options.scale &&
               s.options.memoryMb == options.memoryMb;
    });
    if (!pointer) {
        pointer = std::make_unique<State>(w, h, options);
        pointer->failed = !initialize(*pointer);
        if (pointer->failed)
            __android_log_print(ANDROID_LOG_WARN, "VirtualMotionBlur",
                                "OpenGL motion blur unavailable for this window %dx%d (history 1/%d, %d MB)", w, h,
                                options.scale, options.memoryMb);
    }
    State& s = *pointer;
    if (s.failed) return;
    s.options = options;
    uint64_t now = nowNs(), delta = intervalNs > 0 ? uint64_t(intervalNs) : now - s.last;
    bool valid =
        s.history && s.version == generation.load() && delta > 0 && delta <= uint64_t(options.timeoutMs) * 1000000;
    s.last = now;
    s.version = generation.load();
    // Retain the raw image; a processed output never becomes the next history frame.
    const bool scaled = options.scale > 1;
    WindowCopy& window = s.copies[scaled ? 0 : s.write];
    if (!window.take("VirtualMotionBlur")) {
        s.failed = true;
        return;
    }
    if (scaled) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, window.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.scaled[s.write].fbo);
        glBlitFramebuffer(0, 0, w, h, 0, 0, s.historyWidth, s.historyHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    if (valid) {
        const auto frame = [&](unsigned i) -> const Image& { return scaled ? s.scaled[i] : s.copies[i]; };
        const GLuint textures[] = {frame(1 - s.write).texture, frame(s.write).texture, s.flow.texture, s.guide.texture,
                                   frame(s.write).texture};
        for (int i = 0; i < 5; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
        }
        glBindVertexArray(s.vao);
        float strength = options.strength * std::clamp(options.exposureMs * 1000000.f / float(delta), 0.1f, 2.f);
        use(s, 0, s.guide.fbo, 1, 1, strength);
        use(s, 1, s.flow.fbo, s.flow.width, s.flow.height, strength);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, window.texture);
        {
            const WindowTarget target;
            use(s, 2, 0, w, h, strength);
        }
        if (!s.announced && options.blurLog) {
            s.announced = true;
            __android_log_print(ANDROID_LOG_INFO, "VirtualMotionBlur",
                                "OpenGL active %dx%d strength=%.2f exposure=%.2f history=%dx%d", w, h, options.strength,
                                options.exposureMs, s.historyWidth, s.historyHeight);
        }
    }
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        s.failed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualMotionBlur",
                            "OpenGL motion blur failed (0x%x); disabling it for this window", error);
        return;
    }
    s.write = 1 - s.write;
    s.history = true;
}

void releaseSurface(EGLDisplay, EGLSurface surface) {
    std::lock_guard<std::mutex> lock(registry);
    blurStates.releaseSurface(surface);
    colorStates.releaseSurface(surface);
    upscaleStates.releaseSurface(surface);
    antiAliasStates.releaseSurface(surface);
    blendStates.releaseSurface(surface);
}
void releaseContext(EGLContext context) {
    std::lock_guard<std::mutex> lock(registry);
    blurStates.releaseContext(context);
    colorStates.releaseContext(context);
    upscaleStates.releaseContext(context);
    antiAliasStates.releaseContext(context);
    blendStates.releaseContext(context);
}
}  // namespace virtual_blur
namespace robian::engine {
void setMotionBlur(bool value) {
    virtual_blur::configure(value);
    if (value) {
        installVirtualPresentationHooks();
        virtual_blur::installVulkan();
    }
}
void setMotionBlurSettings(float strength, float exposure, int scale, int timeout, int memory, bool debug,
                           bool blurLog) {
    virtual_blur::Settings options = virtual_blur::settings();
    options.strength = std::isfinite(strength) ? std::clamp(strength, 0.f, 8.f) : 4.f;
    options.exposureMs = std::isfinite(exposure) ? std::clamp(exposure, 1.f, 50.f) : 16.667f;
    options.scale = std::clamp(int(scale), 1, 4);
    options.timeoutMs = std::clamp(int(timeout), 16, 250);
    options.memoryMb = std::clamp(int(memory), 8, 128);
    options.debug = debug;
    options.blurLog = blurLog;
    virtual_blur::configureSettings(options);
}
}  // namespace robian::engine
