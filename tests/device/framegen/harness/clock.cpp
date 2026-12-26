#include "clock.h"
#include <algorithm>
#include <cstdlib>

namespace fgtest {

GpuClock::GpuClock(Env& env, int stages) : env_(env), stages_(stages), cpu_(size_t(stages), 0.0) {
    gpu_ = env.timerQueries && !std::getenv("FGTEST_CPU_TIMES");
}

GpuClock::~GpuClock() {
    if (!pool_.empty()) glDeleteQueries(GLsizei(pool_.size()), pool_.data());
}

void GpuClock::begin(int stage) {
    if (!started_) {
        started_ = true;
        frameStart_ = std::chrono::steady_clock::now();
        if (gpu_) {
            GLint disjoint = 0;  // clear a stale flag before this frame
            glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        }
    }
    active_ = stage;
    if (gpu_) {
        if (used_ == pool_.size()) {
            pool_.resize(pool_.size() + 16);
            glGenQueries(16, pool_.data() + used_);
        }
        const unsigned query = pool_[used_++];
        glBeginQuery(GL_TIME_ELAPSED_EXT, query);
        frame_.push_back({stage, query});
    } else {
        stageStart_ = std::chrono::steady_clock::now();
    }
}

void GpuClock::end() {
    if (active_ < 0) return;
    if (gpu_) {
        glEndQuery(GL_TIME_ELAPSED_EXT);
    } else {
        glFinish();
        cpu_[size_t(active_)] +=
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stageStart_).count();
    }
    active_ = -1;
}

bool GpuClock::finish(std::vector<double>& stageMs, double& wallMs) {
    glFinish();
    wallMs = started_
                 ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frameStart_).count()
                 : 0.0;
    stageMs.assign(size_t(stages_), 0.0);
    bool valid = true;
    if (gpu_) {
        for (const auto& [stage, query] : frame_) {
            GLuint available = 0;
            for (int spin = 0; spin < 1000 && !available; ++spin)
                glGetQueryObjectuiv(query, GL_QUERY_RESULT_AVAILABLE, &available);
            GLuint64 ns = 0;
            if (available)
                env_.queryResult64(query, GL_QUERY_RESULT, &ns);
            else
                valid = false;
            stageMs[size_t(stage)] += double(ns) / 1e6;
        }
        GLint disjoint = 0;
        glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        if (disjoint) valid = false;
    } else {
        stageMs = cpu_;
    }
    frame_.clear();
    used_ = 0;
    std::fill(cpu_.begin(), cpu_.end(), 0.0);
    started_ = false;
    return valid;
}

}  // namespace fgtest
