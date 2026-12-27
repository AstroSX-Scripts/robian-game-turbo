#pragma once
// One real frame through framegen::Gpu the way the presenter runs it: the game's
// frame is imported, motion is estimated once, the in-between frames are
// drawn, then the real frame is presented. Each stage is timed on the GPU.
#include "internal.h"
#include "clock.h"
#include "gpu_scene.h"
#include "source.h"
#include <memory>
#include <string>
#include <vector>

namespace fgtest {

enum Stage { kIngest = 0, kAnalyze, kPhases, kPresent, kStages };
constexpr int kMaxMultiplier = 8;  // the app offers up to x8
const char* stageName(int stage);

struct FrameTimes {
    double stage[kStages] = {};
    double total = 0;       // all four stages (GPU ms)
    double firstPhase = 0;  // ingest + analyze + first in-between frame
    double worstPhase = 0;  // slowest single in-between frame
    double wall = 0;        // CPU wall time of the frame, glFinish included
    bool generated = false;
};

class Pipeline {
public:
    explicit Pipeline(Env& env) : env_(env), clock_(env, kStages + kMaxMultiplier) {}
    ~Pipeline();
    // Sets up the engine, a frame source and the GPU scene at width x height.
    bool init(int width, int height, const std::string& sourceKind, std::string& error);
    // Draws game frame |index| of |scene| and runs it through the engine with
    // |multiplier| (2 = one in-between frame, 0 = the game frame only, no
    // engine work). |crossFade| draws the in-between frames with
    // Gpu::drawMix and skips the analysis, as the presenter does above
    // 250 fps. False: the GPU reported a disjoint period and the times are
    // not valid.
    bool frame(const GpuSceneParams& scene, int index, int multiplier, FrameTimes& times, bool crossFade = false);
    framegen::Gpu& gpu() { return gpu_; }
    FrameSource& source() { return *source_; }
    bool gpuTimes() const { return clock_.gpuTimes(); }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    Env& env_;
    GpuClock clock_;
    framegen::Gpu gpu_;
    bool gpuReady_ = false;
    std::unique_ptr<FrameSource> source_;
    GpuScene scene_;
    int width_ = 0, height_ = 0;
};

// Runs |frames| real frames and returns their times (warm-up frames not
// included; disjoint samples dropped).
std::vector<FrameTimes> runFrames(Pipeline& pipeline, const GpuSceneParams& scene, int frames, int multiplier,
                                  int warmup = 10, int firstIndex = 0);

std::vector<double> column(const std::vector<FrameTimes>& times, double FrameTimes::* field);
std::vector<double> stageColumn(const std::vector<FrameTimes>& times, int stage);

}  // namespace fgtest
