#pragma once
// The black hole test scene, drawn into a pbuffer through the GL functions
// gl_loader.h routes (and so through RenderLog, once wrap.cpp has routed them).
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace renderlog_test {
struct SceneOptions {
    int width = 960, height = 544;
    int frames = 90;
    int frameMs = 16;
    std::function<void(int frame)> beforeFrame;  // called before each frame is drawn
};
struct SceneResult {
    int framesDrawn = 0;
    unsigned sceneFramebuffer = 0, gridProgram = 0;
    std::vector<std::array<float, 4>> views;  // uView of each frame
    std::string error;
};
bool runBlackHole(const SceneOptions& options, SceneResult& result);

// Routes every function gl_loader.h loaded through RenderLog. Returns how
// many got a wrapper.
int routeLoader();
// The driver's own glUniform1f, saved before routing (for the overhead test).
using Uniform1f = void (*)(int, float);
extern Uniform1f directUniform1f;
}  // namespace renderlog_test
