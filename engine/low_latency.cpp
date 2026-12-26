// Marks in a GLES game's GPU work, for LowLatency
#include "low_latency.h"
#include <EGL/eglext.h>

namespace robian {
namespace {

struct Sync {
    PFNEGLCREATESYNCKHRPROC create = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR"));
    PFNEGLDESTROYSYNCKHRPROC destroy =
        reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR"));
    PFNEGLCLIENTWAITSYNCKHRPROC wait =
        reinterpret_cast<PFNEGLCLIENTWAITSYNCKHRPROC>(eglGetProcAddress("eglClientWaitSyncKHR"));
    bool ok() const { return create && destroy && wait; }
};

const Sync& sync() {
    static const Sync functions;
    return functions;
}

}  // namespace

GlesMarks::~GlesMarks() {
    for (void* mark : marks_)
        if (mark) sync().destroy(display_, mark);
}

bool GlesMarks::mark() {
    if (!sync().ok()) return false;
    void* made = sync().create(display_, EGL_SYNC_FENCE_KHR, nullptr);
    if (made == EGL_NO_SYNC_KHR) return false;
    if (marks_[1]) sync().destroy(display_, marks_[1]);
    marks_[1] = marks_[0];
    marks_[0] = made;
    // Without a flush here a mark could wait for the game's next commands.
    sync().wait(display_, made, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, 0);
    return true;
}

int GlesMarks::wait(int age, int64_t timeoutNs) {
    if (!marks_[age]) return -1;
    const EGLint result = sync().wait(display_, marks_[age], 0, EGLTimeKHR(timeoutNs));
    return result == EGL_CONDITION_SATISFIED_KHR ? 1 : result == EGL_TIMEOUT_EXPIRED_KHR ? 0 : -1;
}

}  // namespace robian
