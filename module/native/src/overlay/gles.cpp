#include "gles.h"
#include "counter.h"
#include "../lsfg/gles/state.h"
#include "../lsfg/gles/errors.h"
#include "../settings.h"
#include "../log.h"
#include "../motion_blur/gles.h"

namespace rtx::overlay {
struct Gles {
    Counter counter;
    GLuint texture = 0;
    uint64_t uploaded = 0;
    bool failed = false, announced = false;
    std::vector<uint8_t> upload;
};
void drawGles(lsfg::gles::State &s) {
    blur::drawGles(s);
    if (!settings().fpsOverlay) return;
    auto &a = lsfg::gles::api();
    if (!s.overlay) {
        s.overlay = std::make_shared<Gles>(); auto &h = *s.overlay;
        h.counter.initialize(s.extent.width, s.extent.height);
        h.upload.resize(h.counter.pixels.size());
        a.ActiveTexture(GL_TEXTURE0); a.GenTextures(1, &h.texture); a.BindTexture(GL_TEXTURE_2D, h.texture);
        a.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, h.counter.width, h.counter.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        h.failed = !lsfg::gles::glOkay("FPS overlay allocation");
        if (h.failed) RTX_WARN("[FPSOverlay.EGL] allocation failed; overlay disabled");
    }
    auto &h = *s.overlay;
    if (h.failed) return;
    h.counter.update(fg::nowNs(), s.gpu.frame.nativePresents, s.gpu.frame.generatedPresents);
    a.ActiveTexture(GL_TEXTURE0); a.BindTexture(GL_TEXTURE_2D, h.texture);
    if (h.uploaded != h.counter.revision) {
        h.counter.copy(h.upload.data(), false, true);
        a.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, h.counter.width, h.counter.height, GL_RGBA, GL_UNSIGNED_BYTE, h.upload.data());
        h.uploaded = h.counter.revision;
    }
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); a.Disable(GL_SCISSOR_TEST);
    a.Disable(GL_BLEND); a.Disable(GL_DEPTH_TEST); a.Disable(GL_STENCIL_TEST); a.Disable(GL_CULL_FACE);
    a.UseProgram(s.program);
    a.Viewport(0, s.extent.height - h.counter.height, h.counter.width, h.counter.height);
    a.DrawArrays(GL_TRIANGLES, 0, 3);
    if (!lsfg::gles::glOkay("FPS overlay draw")) {
        h.failed = true; RTX_WARN("[FPSOverlay.EGL] drawing failed; overlay disabled"); return;
    }
    if (!h.announced) {
        h.announced = true;
        RTX_INFO("[FPSOverlay.EGL] drawing SUBMIT/S overlay %ux%u; actual native/generated/total submissions; game counter unchanged; not displayed FPS", h.counter.width, h.counter.height);
    }
}
void releaseGles(lsfg::gles::State &s, bool bound) {
    if (!s.overlay) return;
    if (bound && s.overlay->texture) lsfg::gles::api().DeleteTextures(1, &s.overlay->texture);
    s.overlay.reset();
}
}
