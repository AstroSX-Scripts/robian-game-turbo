#pragma once
// A game frame drawn on the GPU, for the timing and long runs: textured
// background that pans or turns, moving objects, a static HUD and optional
// grain. Same look as the CPU scenes, at any size and for any number of
// frames, without the CPU drawing every picture.
#include "env.h"
#include "source.h"
#include <string>

namespace fgtest {

struct GpuSceneParams {
    std::string name;
    float panX = 10, panY = 3;  // background px per frame
    float yaw = 0, pitch = 0;   // degrees per frame (camera turn)
    int objects = 1;            // moving objects
    float objectSpeed = 26;     // px per frame
    bool hud = true;
    float noise = 0;            // per-frame grain
    bool still = false;         // nothing moves
};

// The workloads of the timing tests.
GpuSceneParams gpuScene(const std::string& name);  // "pan", "turn", "busy", "still", "grain"
const char* const* gpuSceneNames();               // null-terminated

class GpuScene {
public:
    ~GpuScene();
    bool init(std::string& error);
    // Draws frame |index| of |params| into |target| (as the game would).
    void draw(const GpuSceneParams& params, int index, FrameSource& target);

private:
    GLuint program_ = 0, vao_ = 0;
    GLint uS_ = -1, uSize_ = -1, uPan_ = -1, uTurn_ = -1, uObjects_ = -1, uSpeed_ = -1, uHud_ = -1, uNoise_ = -1;
};

// Compiles and links a program; returns 0 and fills |error| on failure.
GLuint buildProgram(const char* vertex, const char* fragment, std::string& error);
GLuint buildCompute(const char* source, std::string& error);

}  // namespace fgtest
