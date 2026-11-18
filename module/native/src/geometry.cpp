#include "geometry.h"
#include "frame_pacing.h"
#include "config.h"
#include "hooks.h"
#include <GLES3/gl3.h>
#include <algorithm>
#include <cmath>

namespace rtx {
namespace geometry_detail {
Original<decltype(&glDrawElementsInstanced)> elements;
Original<decltype(&glDrawArraysInstanced)> arrays;
GLsizei instanceCount(GLsizei count, float frameMs, bool enabled) {
    if (!enabled || count < config::instanceThreshold) return count;
    double scale = std::isfinite(frameMs) && frameMs > 17.5f ? config::lagInstanceScale : config::instanceScale;
    scale = std::clamp(scale, 0.0, 1.0);
    return std::max<GLsizei>(1, static_cast<GLsizei>(count * scale));
}
void drawElements(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances) {
    if (auto original = elements.get()) original(mode, count, type, indices,
        instanceCount(instances, frameTimeMs(), config::geometryLod));
}
void drawArrays(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
    if (auto original = arrays.get()) original(mode, first, count,
        instanceCount(instances, frameTimeMs(), config::geometryLod));
}
}
void registerGeometryHooks() {
    if (!config::geometryLod) return;
    addHook(hook("libGLESv2.so", "glDrawElementsInstanced", geometry_detail::drawElements, geometry_detail::elements));
    addHook(hook("libGLESv2.so", "glDrawArraysInstanced", geometry_detail::drawArrays, geometry_detail::arrays));
}
}
