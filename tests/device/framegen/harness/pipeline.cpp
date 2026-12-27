#include "pipeline.h"
#include <algorithm>

namespace fgtest {

const char* stageName(int stage) {
    static const char* names[] = {"ingest", "analyze", "phases", "present"};
    return stage >= 0 && stage < kStages ? names[stage] : "?";
}

Pipeline::~Pipeline() {
    if (gpuReady_) gpu_.release();
}

bool Pipeline::init(int width, int height, const std::string& sourceKind, std::string& error) {
    width_ = width;
    height_ = height;
    if (!env_.ensureSurface(width, height)) {
        error = "cannot make a " + std::to_string(width) + "x" + std::to_string(height) + " pbuffer";
        return false;
    }
    if (!gpu_.init(true)) {
        error = "framegen::Gpu::init(true) failed (see the FrameGen lines above)";
        return false;
    }
    gpuReady_ = true;
    if (!gpu_.interpolationAvailable()) {
        error = "framegen::Gpu built no interpolation programs (compute shaders failed to build)";
        return false;
    }
    source_ = FrameSource::create(env_, sourceKind, width, height, error);
    if (!source_) return false;
    return scene_.init(error);
}

bool Pipeline::frame(const GpuSceneParams& scene, int index, int multiplier, FrameTimes& times, bool crossFade) {
    times = {};
    scene_.draw(scene, index, *source_);
    // The game's frame is done before the presenter sees it (the reader's
    // acquire fence); its cost is not frame generation's.
    glFinish();
    if (multiplier == 0) return true;

    clock_.begin(kIngest);
    gpu_.ingest(source_->external(), width_, height_);
    clock_.end();
    double phaseSum = 0;
    multiplier = std::clamp(multiplier, 1, kMaxMultiplier);
    if (gpu_.hasPair() && multiplier > 1) {
        times.generated = true;
        clock_.begin(kAnalyze);
        if (!crossFade) gpu_.analyze();
        clock_.end();
        // Each in-between frame is timed alone, to find the slowest.
        for (int k = 1; k < multiplier && k <= kMaxMultiplier; ++k) {
            clock_.begin(kStages + k - 1);
            if (crossFade)
                gpu_.drawMix(float(k) / float(multiplier), width_, height_);
            else
                gpu_.drawPhase(float(k) / float(multiplier), width_, height_);
            clock_.end();
        }
    }
    clock_.begin(kPresent);
    gpu_.drawCurrent(width_, height_);
    clock_.end();

    std::vector<double> ms;
    double wall = 0;
    const bool valid = clock_.finish(ms, wall);
    double first = 0;
    for (int k = 0; k < kMaxMultiplier; ++k) {
        const double phase = ms[size_t(kStages + k)];
        phaseSum += phase;
        times.worstPhase = std::max(times.worstPhase, phase);
        if (k == 0) first = phase;
    }
    for (int s = 0; s < kStages; ++s) times.stage[s] = ms[size_t(s)];
    times.stage[kPhases] = phaseSum;
    times.total = ms[kIngest] + ms[kAnalyze] + phaseSum + ms[kPresent];
    times.firstPhase = ms[kIngest] + ms[kAnalyze] + first;
    times.wall = wall;
    return valid;
}

std::vector<FrameTimes> runFrames(Pipeline& pipeline, const GpuSceneParams& scene, int frames, int multiplier,
                                  int warmup, int firstIndex) {
    std::vector<FrameTimes> out;
    out.reserve(size_t(frames));
    FrameTimes t;
    for (int i = 0; i < warmup; ++i) pipeline.frame(scene, firstIndex + i, multiplier, t);
    for (int i = 0; i < frames; ++i)
        if (pipeline.frame(scene, firstIndex + warmup + i, multiplier, t) && t.generated) out.push_back(t);
    return out;
}

std::vector<double> column(const std::vector<FrameTimes>& times, double FrameTimes::* field) {
    std::vector<double> v;
    for (const auto& t : times) v.push_back(t.*field);
    return v;
}

std::vector<double> stageColumn(const std::vector<FrameTimes>& times, int stage) {
    std::vector<double> v;
    for (const auto& t : times) v.push_back(t.stage[stage]);
    return v;
}

}  // namespace fgtest
