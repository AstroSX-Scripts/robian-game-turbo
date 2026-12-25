// GPU timing of the presenter stages, read back with timer queries.
#include "presenter_util.h"

namespace framegen {

void GpuTimer::init() {
    const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!extensions || !std::strstr(extensions, "GL_EXT_disjoint_timer_query")) {
        FRAMEGEN_LOG(ANDROID_LOG_INFO, "GPU timing unavailable");
        return;
    }
    result64_ = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
    if (!result64_) return;
    glGenQueries(kStages * kRing, &queries_[0][0]);
    ok_ = true;
}

void GpuTimer::release() {
    if (ok_) glDeleteQueries(kStages * kRing, &queries_[0][0]);
    ok_ = false;
}

void GpuTimer::begin(Stage stage) {
    if (!ok_ || active_) return;
    collect();
    const int slot = next_[stage];
    if (pending_[stage][slot]) return;  // still in flight: no sample this time
    glBeginQuery(GL_TIME_ELAPSED_EXT, queries_[stage][slot]);
    pending_[stage][slot] = true;
    next_[stage] = (slot + 1) % kRing;
    active_ = true;
}

void GpuTimer::end() {
    if (!active_) return;
    glEndQuery(GL_TIME_ELAPSED_EXT);
    active_ = false;
}

void GpuTimer::collect() {
    GLint disjoint = 0;
    glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
    for (int stage = 0; stage < kStages; ++stage) {
        for (int slot = 0; slot < kRing; ++slot) {
            if (!pending_[stage][slot]) continue;
            GLuint available = 0;
            glGetQueryObjectuiv(queries_[stage][slot], GL_QUERY_RESULT_AVAILABLE, &available);
            if (!available) continue;
            GLuint64 elapsed = 0;
            result64_(queries_[stage][slot], GL_QUERY_RESULT, &elapsed);
            pending_[stage][slot] = false;
            if (disjoint) continue;
            const double ms = double(elapsed) / 1e6;
            sum_[stage] += ms;
            ++count_[stage];
        }
    }
}

void GpuTimer::take(double out[kStages]) {
    if (ok_ && !active_) collect();
    for (int stage = 0; stage < kStages; ++stage) {
        out[stage] = count_[stage] ? sum_[stage] / count_[stage] : -1.0;
        sum_[stage] = 0.0;
        count_[stage] = 0;
    }
}

}  // namespace framegen
