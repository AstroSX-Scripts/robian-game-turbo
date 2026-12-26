// GLES upscaler and anti-aliasing (FXAA, SMAA), drawn over the window or into a redirected framebuffer.
#include "gles_internal.h"

namespace virtual_blur {
namespace gles_effects {

// The upscale shader for |mode|; kept when only the render size changes.
static bool initializeUpscaleProgram(UpscaleState& s, int mode) {
    if (s.program) {
        glDeleteProgram(s.program);
        s.program = 0;
        s.viewport = -1;
    }
    s.mode = mode;
    if (!s.vao) glGenVertexArrays(1, &s.vao);
    const char* variant = mode == UpscaleNearest       ? "#define UPSCALE_NEAREST\n"
                          : mode == UpscaleSgsrQuality ? "#define UPSCALE_SGSR\n#define SGSR_EDGE_DIRECTION\n"
                                                       : "#define UPSCALE_SGSR\n";
    // GLES 3.1 and later gather the four luma texels in one fetch, as upstream SGSR does.
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    int major = 0, minor = 0;
    const bool gather = mode != UpscaleNearest && version &&
                        std::sscanf(version, "OpenGL ES %d.%d", &major, &minor) == 2 &&
                        (major > 3 || (major == 3 && minor >= 1));
    if (gather) {
        const std::string fragment = std::string(upscaleGatherFragmentHeader) + variant + upscaleFragmentBody;
        s.program = program(fragment.c_str(), "#version 310 es\n");
        if (!s.program) drainErrors();
    }
    const bool gathered = s.program != 0;
    if (!s.program) {
        const std::string fragment = std::string(upscaleFragmentHeader) + variant + upscaleFragmentBody;
        s.program = program(fragment.c_str());
    }
    if (s.program)
        __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "GLES upscaler shader %s",
                            gathered ? "ES 3.1 gather" : "ES 3.0");
    if (s.program) s.viewport = glGetUniformLocation(s.program, "upscaleViewport");
    return s.vao && s.program && s.viewport >= 0;
}
static bool initializeUpscaleState(UpscaleState& s, int inputWidth, int inputHeight, int mode, bool rotated) {
    return s.copy.create(inputWidth, inputHeight, !rotated) && initializeUpscaleProgram(s, mode) &&
           glGetError() == GL_NO_ERROR;
}
// The game renders into s.copy.fbo in place of the window: a color texture of the
// window's format and the depth, stencil and multisampling of the window.
// The window must be bound. EXT_multisampled_render_to_texture keeps the
// window's multisampling (resolved when the texture is sampled); without it
// the redirect is single-sampled.
static bool initializeUpscaleRedirect(UpscaleState& s, int inputWidth, int inputHeight, int mode) {
    s.copy.width = inputWidth;
    s.copy.height = inputHeight;
    s.redirect = true;
    const WindowFormat f = windowFormat();
    GLint depthBits = 0, stencilBits = 0;
    glGetIntegerv(GL_DEPTH_BITS, &depthBits);
    glGetIntegerv(GL_STENCIL_BITS, &stencilBits);
    if (!initializeUpscaleProgram(s, mode)) return false;
    using TextureMultisample = void(GL_APIENTRYP)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
    using StorageMultisample = void(GL_APIENTRYP)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
    TextureMultisample textureMultisample = nullptr;
    StorageMultisample storageMultisample = nullptr;
    GLint samples = 0;
    if (f.samples > 0) {
        const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        if (extensions && std::strstr(extensions, "GL_EXT_multisampled_render_to_texture")) {
            textureMultisample =
                reinterpret_cast<TextureMultisample>(eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
            storageMultisample =
                reinterpret_cast<StorageMultisample>(eglGetProcAddress("glRenderbufferStorageMultisampleEXT"));
        }
        if (textureMultisample && storageMultisample) {
            GLint most = 0;
            glGetIntegerv(0x9135 /*GL_MAX_SAMPLES_EXT*/, &most);
            samples = std::min(f.samples, std::max<GLint>(most, 1));
        }
    }
    s.copy.color = f.color;
    s.copy.texture = sourceTexture(s.copy.color, inputWidth, inputHeight);
    glGenFramebuffers(1, &s.copy.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s.copy.fbo);
    if (samples > 0)
        textureMultisample(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.copy.texture, 0, samples);
    else
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.copy.texture, 0);
    if (depthBits > 0 || stencilBits > 0) {
        GLint previous = 0;
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
        const GLenum format = stencilBits > 0  ? (depthBits > 0 ? GL_DEPTH24_STENCIL8 : GL_STENCIL_INDEX8)
                              : depthBits > 16 ? GL_DEPTH_COMPONENT24
                                               : GL_DEPTH_COMPONENT16;
        const GLenum attachment = stencilBits > 0
                                      ? (depthBits > 0 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_STENCIL_ATTACHMENT)
                                      : GL_DEPTH_ATTACHMENT;
        glGenRenderbuffers(1, &s.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, s.depth);
        if (samples > 0)
            storageMultisample(GL_RENDERBUFFER, samples, format, inputWidth, inputHeight);
        else
            glRenderbufferStorage(GL_RENDERBUFFER, format, inputWidth, inputHeight);
        glBindRenderbuffer(GL_RENDERBUFFER, GLuint(previous));
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, s.depth);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
    // Start from a cleared frame, as a new window buffer does. Saved has
    // turned off the scissor test and opened the color mask.
    GLboolean depthMask = GL_TRUE;
    GLint stencilMask = 0xff;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilMask);
    glDepthMask(GL_TRUE);
    glStencilMask(0xff);
    const GLfloat black[4] = {0.f, 0.f, 0.f, 1.f};
    glClearBufferfv(GL_COLOR, 0, black);
    if (depthBits > 0 && stencilBits > 0)
        glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.f, 0);
    else if (depthBits > 0) {
        const GLfloat far = 1.f;
        glClearBufferfv(GL_DEPTH, 0, &far);
    } else if (stencilBits > 0) {
        const GLint zero = 0;
        glClearBufferiv(GL_STENCIL, 0, &zero);
    }
    glDepthMask(depthMask);
    glStencilMask(GLuint(stencilMask));
    __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale",
                        "GLES upscale redirect %dx%d depth=%d stencil=%d samples=%d%s", inputWidth, inputHeight,
                        depthBits, stencilBits, samples,
                        f.samples > 0 && samples == 0 ? " (window multisampling unavailable)" : "");
    return s.copy.texture && glGetError() == GL_NO_ERROR;
}
static bool initializeFxaaProgram(AntiAliasPass& f) {
    const std::string fragment = std::string(fxaaFragmentHeader) + fxaaFragmentBody;
    f.fxaaProgram = program(fragment.c_str());
    if (!f.fxaaProgram) return false;
    f.fxaaParams = glGetUniformLocation(f.fxaaProgram, "fxaaParams");
    f.fxaaSize = glGetUniformLocation(f.fxaaProgram, "fxaaSize");
    f.fxaaDecode = glGetUniformLocation(f.fxaaProgram, "fxaaDecode");
    return f.fxaaParams >= 0 && f.fxaaSize >= 0;
}
// Texture units of the SMAA passes: colorTex 1, edgesTex and blendTex 2,
// areaTex 3, searchTex 4 (Saved restores units 0 to 4).
static bool initializeSmaaPrograms(AntiAliasPass& f) {
    const char* passes[] = {"#define SMAA_PASS_EDGES\n", "#define SMAA_PASS_WEIGHTS\n", "#define SMAA_PASS_BLEND\n"};
    for (int i = 0; i < 3; ++i) {
        const std::string fragment = std::string(smaaFragmentHeader) + passes[i] + smaaPrelude + smaaLibrary + smaaMain;
        f.smaaPrograms[i] = program(fragment.c_str());
        if (!f.smaaPrograms[i]) return false;
        const GLuint p = f.smaaPrograms[i];
        glUniform1i(glGetUniformLocation(p, "colorTex"), 1);
        glUniform1i(glGetUniformLocation(p, "edgesTex"), 2);
        glUniform1i(glGetUniformLocation(p, "blendTex"), 2);
        glUniform1i(glGetUniformLocation(p, "areaTex"), 3);
        glUniform1i(glGetUniformLocation(p, "searchTex"), 4);
        f.smaaMetrics[i] = glGetUniformLocation(p, "smaaMetrics");
        f.smaaParams[i] = glGetUniformLocation(p, "smaaParams");
        if (f.smaaMetrics[i] < 0) return false;
    }
    return true;
}
static GLuint lookupTexture(GLenum internal, GLenum format, int width, int height, const void* data, GLenum filter) {
    GLint alignment = 4, rowLength = 0, skipRows = 0, skipPixels = 0;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    const GLuint texture = sourceTexture({internal, format, GL_UNSIGNED_BYTE}, width, height, filter);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, format, GL_UNSIGNED_BYTE, data);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPixels);
    return texture;
}
static bool prepareSmaa(AntiAliasPass& f, int width, int height) {
    if (!f.smaaPrograms[0] && !initializeSmaaPrograms(f)) return false;
    if (!f.area) f.area = lookupTexture(GL_RG8, GL_RG, smaaAreaWidth, smaaAreaHeight, smaaAreaTexture, GL_LINEAR);
    if (!f.search)
        f.search = lookupTexture(GL_R8, GL_RED, smaaSearchWidth, smaaSearchHeight, smaaSearchTexture, GL_NEAREST);
    if (!f.area || !f.search) return false;
    if ((f.edges.width != width || f.edges.height != height) &&
        (!f.edges.create(width, height) || !f.blend.create(width, height)))
        return false;
    return glGetError() == GL_NO_ERROR;
}
// Binds |framebuffer| for drawing into its color attachment (the back
// buffer for the window's framebuffer 0).
static void drawInto(GLuint framebuffer) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    const GLenum buffer = framebuffer ? GL_COLOR_ATTACHMENT0 : GL_BACK;
    glDrawBuffers(1, &buffer);
}
// Draws |mode|'s anti-aliasing of |input| into |target| (0: the window, within
// a WindowTarget). Saved owns the state this changes.
static bool drawAntiAlias(AntiAliasPass& f, int mode, GLuint vao, const Image& input, GLuint target) {
    const Settings options = settings();
    const int width = input.width, height = input.height;
    glViewport(0, 0, width, height);
    glBindVertexArray(vao);
    if (mode == AntiAliasSmaa) {
        if (f.smaaFailed) return false;
        if (!prepareSmaa(f, width, height)) {
            f.smaaFailed = true;
            __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias", "GLES SMAA setup failed");
            return false;
        }
        float parameters[4];
        smaaParameters(options, parameters);
        const float metrics[4] = {1.f / float(width), 1.f / float(height), float(width), float(height)};
        const GLuint targets[3] = {f.edges.fbo, f.blend.fbo, target};
        for (int i = 0; i < 3; ++i) {
            drawInto(targets[i]);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, input.texture);
            glBindSampler(1, 0);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, i == 2 ? f.blend.texture : f.edges.texture);
            glBindSampler(2, 0);
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, f.area);
            glBindSampler(3, 0);
            glActiveTexture(GL_TEXTURE4);
            glBindTexture(GL_TEXTURE_2D, f.search);
            glBindSampler(4, 0);
            glUseProgram(f.smaaPrograms[i]);
            glUniform4fv(f.smaaMetrics[i], 1, metrics);
            if (f.smaaParams[i] >= 0) glUniform4fv(f.smaaParams[i], 1, parameters);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        return true;
    }
    if (f.fxaaFailed) return false;
    if (!f.fxaaProgram && !initializeFxaaProgram(f)) {
        f.fxaaFailed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias", "GLES FXAA setup failed");
        return false;
    }
    float parameters[4];
    fxaaParameters(options, parameters);
    drawInto(target);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, input.texture);
    glBindSampler(1, 0);
    glUseProgram(f.fxaaProgram);
    glUniform4fv(f.fxaaParams, 1, parameters);
    glUniform2f(f.fxaaSize, float(width), float(height));
    if (f.fxaaDecode >= 0) glUniform1f(f.fxaaDecode, input.color.srgb ? 1.f : 0.f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}
static const char* antiAliasName(int mode) { return mode == AntiAliasSmaa ? "SMAA" : "FXAA"; }
// Marks |mode| failed after a GL error in its pass.
static void antiAliasFailed(AntiAliasPass& f, int mode) {
    if (mode == AntiAliasSmaa)
        f.smaaFailed = true;
    else
        f.fxaaFailed = true;
}
// Anti-aliasing of the upscaler's input into a texture of the same size and
// format, or 0 when it cannot be done (the input is then upscaled as it is).
static GLuint antiAliasUpscaleInput(UpscaleState& s, int mode) {
    AntiAliasPass& f = s.antiAlias;
    if (f.failed) return 0;
    const WindowCopy& input = s.copy;
    if (f.target.width != input.width || f.target.height != input.height) {
        ColorFormat color = input.color;
        if (color.srgb) color = {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, true};
        if (!f.target.create(input.width, input.height, color)) {
            f.failed = true;
            __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias",
                                "GLES anti-aliasing target unavailable; upscaling without it");
            return 0;
        }
    }
    if (!drawAntiAlias(f, mode, s.vao, input, f.target.fbo)) return 0;
    if (glGetError() != GL_NO_ERROR) {
        antiAliasFailed(f, mode);
        __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias", "GLES %s pass failed; upscaling without it",
                            antiAliasName(mode));
        return 0;
    }
    if (f.announced != mode) {
        f.announced = mode;
        __android_log_print(ANDROID_LOG_INFO, "VirtualAntiAlias", "GLES %s active on the upscaler input %dx%d",
                            antiAliasName(mode), input.width, input.height);
    }
    return f.target.texture;
}
}  // namespace gles_effects

void drawAntiAliasGles(EGLDisplay display, EGLSurface surface, bool rotated) {
    const int mode = antiAliasing();
    if (mode == AntiAliasOff) return;
    EGLint width = 0, height = 0;
    const EGLContext context = effectContext(display, surface, width, height);
    if (context == EGL_NO_CONTEXT) return;
    std::lock_guard<std::mutex> lock(registry);
    antiAliasStates.collect(context);
    Saved saved;
    auto& pointer = antiAliasStates.find(
        context, surface, [&](const AntiAliasState& s) { return s.copy.width == width && s.copy.height == height; });
    if (!pointer) {
        pointer = std::make_unique<AntiAliasState>();
        glGenVertexArrays(1, &pointer->vao);
        pointer->failed = !pointer->copy.create(width, height, !rotated);
        if (pointer->failed)
            __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias",
                                "GLES anti-aliasing unavailable for this window %dx%d", width, height);
    }
    AntiAliasState& state = *pointer;
    if (state.failed) return;
    if (!state.copy.take("VirtualAntiAlias")) {
        state.failed = true;
        return;
    }
    {
        const WindowTarget window;
        if (!drawAntiAlias(state.pass, mode, state.vao, state.copy, 0)) return;
    }
    if (glGetError() != GL_NO_ERROR) {
        antiAliasFailed(state.pass, mode);
        __android_log_print(ANDROID_LOG_WARN, "VirtualAntiAlias", "GLES %s pass failed; disabling it for this window",
                            antiAliasName(mode));
        return;
    }
    if (state.pass.announced != mode) {
        state.pass.announced = mode;
        __android_log_print(ANDROID_LOG_INFO, "VirtualAntiAlias", "GLES %s active %dx%d%s", antiAliasName(mode), width,
                            height, state.copy.blit ? " (blitted window)" : "");
    }
}
bool currentContextSupportsGles3(EGLDisplay display) {
    EGLContext context = eglGetCurrentContext();
    EGLint major = 0;
    if (context == EGL_NO_CONTEXT || !eglQueryContext(display, context, EGL_CONTEXT_CLIENT_VERSION, &major))
        return false;
    if (major >= 3) return true;
    if (major != 2) return false;
    // Android drivers commonly return an ES 3.x context for an ES 2 request.
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    int reported = 0;
    return version && std::sscanf(version, "OpenGL ES %d", &reported) == 1 && reported >= 3;
}
namespace gles_effects {
static std::atomic<bool> anyRedirect{false};
// Covers the whole window with the upscaled state.copy.
static bool presentUpscaled(UpscaleState& state, int width, int height) {
    const int inputWidth = state.copy.width, inputHeight = state.copy.height;
    GLuint input = state.copy.texture;
    if (const int mode = antiAliasing(); mode != AntiAliasOff)
        if (GLuint filtered = antiAliasUpscaleInput(state, mode)) input = filtered;
    {
        const WindowTarget window;
        glViewport(0, 0, width, height);
        glBindVertexArray(state.vao);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, input);
        glBindSampler(1, 0);
        glUseProgram(state.program);
        glUniform4f(state.viewport, 1.f / float(inputWidth), 1.f / float(inputHeight), float(inputWidth),
                    float(inputHeight));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (glGetError() != GL_NO_ERROR) {
        state.failed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale",
                            "GLES upscale pass failed; using system scaling for this surface");
        return false;
    }
    if (!state.announced) {
        state.announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "GLES upscaler active mode=%d %dx%d -> %dx%d%s",
                            state.mode, inputWidth, inputHeight, width, height, state.redirect ? " (redirect)" : "");
    }
    return true;
}
}  // namespace gles_effects
unsigned upscaleRedirectGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode) {
    if (mode <= UpscaleOff || mode > UpscaleNearest || inputWidth <= 0 || inputHeight <= 0) return 0;
    EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT || eglGetCurrentSurface(EGL_DRAW) != surface || !currentContextSupportsGles3(display))
        return 0;
    std::lock_guard<std::mutex> lock(registry);
    upscaleStates.collect(context);
    auto found = upscaleStates.live.find({context, surface});
    if (found != upscaleStates.live.end()) {
        const UpscaleState& state = *found->second;
        if (state.redirect && !state.failed && state.copy.width == inputWidth && state.copy.height == inputHeight)
            return state.copy.fbo;
        // Deleting a bound redirect returns that binding to the window.
        found->second->release();
        upscaleStates.live.erase(found);
    }
    drainErrors();
    auto state = std::make_unique<UpscaleState>();
    bool ready;
    {
        Saved saved;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        ready = initializeUpscaleRedirect(*state, inputWidth, inputHeight, mode);
    }
    if (!ready) {
        const GLenum error = glGetError();
        __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale",
                            "GLES upscale redirect unavailable %dx%d (0x%x); copying the window instead", inputWidth,
                            inputHeight, error);
        state->release();
        drainErrors();
        return 0;
    }
    anyRedirect = true;
    const GLuint framebuffer = state->copy.fbo;
    upscaleStates.live[{context, surface}] = std::move(state);
    return framebuffer;
}
void releaseUpscaleRedirectGles(EGLSurface surface) {
    if (!anyRedirect.load()) return;
    EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) return;
    std::lock_guard<std::mutex> lock(registry);
    upscaleStates.collect(context);
    auto found = upscaleStates.live.find({context, surface});
    if (found == upscaleStates.live.end() || !found->second->redirect) return;
    found->second->release();
    upscaleStates.live.erase(found);
}
bool isUpscaleRedirectGles(unsigned framebuffer) {
    if (!framebuffer || !anyRedirect.load()) return false;
    EGLContext context = eglGetCurrentContext();
    std::lock_guard<std::mutex> lock(registry);
    for (const auto& entry : upscaleStates.live)
        if (entry.first.first == context && entry.second->redirect && entry.second->copy.fbo == framebuffer)
            return true;
    auto pending = upscaleStates.retired.equal_range(context);
    for (auto it = pending.first; it != pending.second; ++it)
        if (it->second->redirect && it->second->copy.fbo == framebuffer) return true;
    return false;
}
bool hasUpscaleRedirectsGles() { return anyRedirect.load(); }
bool drawUpscaleGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode, bool rotated) {
    if (mode <= UpscaleOff || mode > UpscaleNearest || inputWidth <= 0 || inputHeight <= 0) return false;
    EGLContext context = eglGetCurrentContext();
    EGLint width = 0, height = 0;
    if (context == EGL_NO_CONTEXT || eglGetCurrentSurface(EGL_DRAW) != surface || !currentContextSupportsGles3(display))
        return false;
    if (!eglQuerySurface(display, surface, EGL_WIDTH, &width) ||
        !eglQuerySurface(display, surface, EGL_HEIGHT, &height) || width <= 0 || height <= 0 ||
        uint64_t(width) * height > 16777216)
        return false;
    std::lock_guard<std::mutex> lock(registry);
    upscaleStates.collect(context);
    auto found = upscaleStates.live.find({context, surface});
    if (found != upscaleStates.live.end() && found->second->redirect) {
        // The game rendered this frame into the redirect: it must reach the
        // window whatever its size, or nothing is shown.
        UpscaleState& state = *found->second;
        if (state.failed) return false;
        drainErrors();
        GLboolean feedback = GL_FALSE, paused = GL_FALSE;
        glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE, &feedback);
        glGetBooleanv(GL_TRANSFORM_FEEDBACK_PAUSED, &paused);
        const bool pause = feedback && !paused;
        if (pause) glPauseTransformFeedback();
        bool drawn;
        {
            Saved saved;
            if (state.mode != mode && !initializeUpscaleProgram(state, mode)) {
                state.failed = true;
                __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale", "GLES upscaler setup failed mode=%d", mode);
                return false;
            }
            drawn = presentUpscaled(state, width, height);
        }
        if (pause) glResumeTransformFeedback();
        return drawn;
    }
    // The window still has the reduced size (for example before the full-size
    // geometry reached the queue): the image already fills it.
    if (width <= inputWidth && height <= inputHeight) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true))
            __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale",
                                "GLES upscale skipped: the surface is %dx%d, no larger than the render size %dx%d",
                                width, height, inputWidth, inputHeight);
        return true;
    }
    inputWidth = std::min(inputWidth, int(width));
    inputHeight = std::min(inputHeight, int(height));
    // Skip this frame rather than give up on the surface.
    if (gameStateActive()) return true;
    drainErrors();
    Saved saved;
    auto& pointer = upscaleStates.find(context, surface, [&](const UpscaleState& s) {
        return s.copy.width == inputWidth && s.copy.height == inputHeight && s.mode == mode;
    });
    if (!pointer) {
        pointer = std::make_unique<UpscaleState>();
        pointer->mode = mode;
        pointer->failed = !initializeUpscaleState(*pointer, inputWidth, inputHeight, mode, rotated);
        if (pointer->failed)
            __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale", "GLES upscaler setup failed mode=%d input=%dx%d",
                                mode, inputWidth, inputHeight);
    }
    UpscaleState& state = *pointer;
    if (state.failed) return false;
    // The game rasterized into the bottom-left inputWidth x inputHeight region
    // of the full-size back buffer. Copy it out (resolving window MSAA), then
    // cover the whole buffer with the upscaled image.
    if (!state.copy.take("VirtualUpscale")) {
        state.failed = true;
        return false;
    }
    return presentUpscaled(state, width, height);
}
}  // namespace virtual_blur
