#pragma once
// Times GPU work per stage of one real frame. With GL_EXT_disjoint_timer_query
// each stage gets the GPU's own elapsed time (what the presenter's 5 second
// log reports); without it the stage is timed on the CPU around a glFinish.
#include "env.h"
#include <chrono>
#include <vector>

namespace fgtest {

class GpuClock {
public:
    GpuClock(Env& env, int stages);
    ~GpuClock();
    bool gpuTimes() const { return gpu_; }

    // One stage at a time; a stage can run more than once per frame (phases)
    // and its times add up.
    void begin(int stage);
    void end();
    // Waits for the frame and fills ms per stage (0 for a stage not run) and
    // the frame's wall time from the first begin(). False when the GPU
    // reported a disjoint period (clock change, preemption): drop the sample.
    bool finish(std::vector<double>& stageMs, double& wallMs);

private:
    Env& env_;
    bool gpu_ = false;
    int stages_;
    std::vector<unsigned> pool_;
    size_t used_ = 0;
    std::vector<std::pair<int, unsigned>> frame_;
    std::vector<double> cpu_;
    int active_ = -1;
    bool started_ = false;
    std::chrono::steady_clock::time_point frameStart_, stageStart_;
};

}  // namespace fgtest
