// GLES color correction pass.
#include "gles_internal.h"

namespace virtual_blur {
namespace gles_effects {

static bool initializeColorState(ColorState& s, int width, int height, bool rotated) {
    if (!s.copy.create(width, height, !rotated)) return false;
    glGenVertexArrays(1, &s.vao);
    const std::string fragment = std::string(colorFragmentHeader) + colorCorrectFunction + colorFragmentBody;
    s.program = program(fragment.c_str());
    if (!s.program) return false;
    s.correction = glGetUniformLocation(s.program, "colorCorrection");
    s.tone = glGetUniformLocation(s.program, "colorTone");
    s.bands = glGetUniformLocation(s.program, "colorBands");
    s.encoded = glGetUniformLocation(s.program, "colorLinear");
    return glGetError() == GL_NO_ERROR;
}
}  // namespace gles_effects
void drawColorCorrectionGles(EGLDisplay display, EGLSurface surface, bool rotated) {
    if (!colorCorrectionEnabled()) return;
    EGLint width = 0, height = 0;
    const EGLContext context = effectContext(display, surface, width, height);
    if (context == EGL_NO_CONTEXT) return;
    std::lock_guard<std::mutex> lock(registry);
    colorStates.collect(context);
    Saved saved;
    auto& pointer = colorStates.find(
        context, surface, [&](const ColorState& s) { return s.copy.width == width && s.copy.height == height; });
    if (!pointer) {
        pointer = std::make_unique<ColorState>();
        pointer->failed = !initializeColorState(*pointer, width, height, rotated);
        if (pointer->failed)
            __android_log_print(ANDROID_LOG_WARN, "VirtualColor",
                                "GLES color correction unavailable for this window %dx%d", width, height);
    }
    ColorState& state = *pointer;
    if (state.failed) return;
    if (!state.copy.take("VirtualColor")) {
        state.failed = true;
        return;
    }
    const Settings options = settings();
    {
        const WindowTarget window;
        glViewport(0, 0, width, height);
        glBindVertexArray(state.vao);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, state.copy.texture);
        glUseProgram(state.program);
        glUniform4fv(state.correction, 1, options.color.correction);
        glUniform4fv(state.tone, 1, options.color.tone);
        glUniform4fv(state.bands, 5, options.color.bands);
        glUniform1i(state.encoded, state.copy.color.srgb);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (glGetError() != GL_NO_ERROR) {
        state.failed = true;
        __android_log_print(ANDROID_LOG_WARN, "VirtualColor",
                            "GLES color correction failed; disabling for this surface");
    } else if (!state.announced) {
        state.announced = true;
        __android_log_print(ANDROID_LOG_INFO, "VirtualColor", "GLES color correction active %dx%d", width, height);
    }
}
}  // namespace virtual_blur
