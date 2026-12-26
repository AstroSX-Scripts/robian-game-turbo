// GLES frame blending pass.
#include "gles_internal.h"

namespace virtual_blur {
bool frameBlendEnabled() { return settings().frameBlend > 0.f; }
float frameBlendWeight(const Settings& options, int64_t intervalNs) {
    // Longer than a quarter second apart: a pause, not motion to blend.
    if (options.frameBlend <= 0.f || options.displayHz <= 0.f || intervalNs <= 0 || intervalNs > 250000000) return 1.f;
    const double shutter = 1e9 / double(options.displayHz) * double(options.frameBlend);
    return float(std::min(1.0, double(intervalNs) / shutter));
}
namespace gles_effects {
static bool initializeBlendState(BlendState& s, int width, int height, bool rotated) {
    if (!s.copy.create(width, height, !rotated)) return false;
    glGenVertexArrays(1, &s.vao);
    // Half floats keep a running average of many frames from drifting by
    // rounding; without them, 8 bits (sRGB-encoded for an sRGB window).
    ColorFormat format{GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT};
    const auto create = [&] {
        return s.history[0].create(width, height, format, GL_NEAREST) &&
               s.history[1].create(width, height, format, GL_NEAREST);
    };
    if (!create()) {
        drainErrors();
        format = ColorFormat{};
        if (s.copy.color.srgb) format.internal = GL_SRGB8_ALPHA8;
        if (!create()) return false;
    }
    const std::string fragment = std::string(frameBlendFragmentHeader) + frameBlendFragmentBody;
    s.program = program(fragment.c_str());
    if (!s.program) return false;
    s.weight = glGetUniformLocation(s.program, "blendWeight");
    __android_log_print(ANDROID_LOG_INFO, "VirtualFrameBlend", "GLES history %dx%d %s", width, height,
                        format.internal == GL_RGBA16F ? "half float" : "8-bit");
    return glGetError() == GL_NO_ERROR;
}
}  // namespace gles_effects
void drawFrameBlendGles(EGLDisplay display, EGLSurface surface, bool rotated, int64_t intervalNs) {
    const Settings options = settings();
    if (options.frameBlend <= 0.f || options.displayHz <= 0.f) return;
    EGLint width = 0, height = 0;
    const EGLContext context = effectContext(display, surface, width, height);
    if (context == EGL_NO_CONTEXT) return;
    std::lock_guard<std::mutex> lock(registry);
    // As far apart as the shutter is long: nothing to merge, so no copy either.
    if (intervalNs > 0 && frameBlendWeight(options, intervalNs) >= .99f) {
        const auto alone = blendStates.live.find({context, surface});
        if (alone != blendStates.live.end()) alone->second->valid = false;
        return;
    }
    blendStates.collect(context);
    Saved saved;
    auto& pointer = blendStates.find(
        context, surface, [&](const BlendState& s) { return s.copy.width == width && s.copy.height == height; });
    if (!pointer) {
        pointer = std::make_unique<BlendState>();
        pointer->failed = !initializeBlendState(*pointer, width, height, rotated);
        if (pointer->failed)
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameBlend",
                                "GLES frame blending unavailable for this window %dx%d", width, height);
    }
    BlendState& state = *pointer;
    if (state.failed) return;
    const uint64_t now = nowNs();
    const int64_t interval = intervalNs > 0 ? intervalNs : state.last ? int64_t(now - state.last) : 0;
    state.last = now;
    // A settings change starts over: the history may be from before a pause.
    float weight = frameBlendWeight(options, interval);
    if (!state.valid || state.version != generation.load()) weight = 1.f;
    state.version = generation.load();

    if (!state.copy.take("VirtualFrameBlend")) {
        state.failed = true;
        return;
    }
    const int next = 1 - state.current;
    glUseProgram(state.program);
    glBindVertexArray(state.vao);
    glViewport(0, 0, width, height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, state.history[state.current].texture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, state.copy.texture);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, state.history[next].fbo);
    glUniform1f(state.weight, weight);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (weight < 1.f) {
        // The blend replaces the frame: drawn from the history at weight 1.
        const WindowTarget window;
        glBindTexture(GL_TEXTURE_2D, state.history[next].texture);
        glUniform1f(state.weight, 1.f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (glGetError() != GL_NO_ERROR) {
        state.failed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualFrameBlend",
                            "GLES frame blending failed; disabling it for this window");
        return;
    }
    state.current = next;
    state.valid = true;
    if (!state.announced && weight < 1.f) {
        state.announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualFrameBlend", "GLES active %dx%d to %.0f Hz, shutter %.0f%%",
                            width, height, options.displayHz, options.frameBlend * 100.f);
    }
}
}  // namespace virtual_blur
