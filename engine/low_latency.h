#pragma once
// Low latency: a game held after each frame until the GPU is nearly free
#include <EGL/egl.h>
#include <algorithm>
#include <cstdint>

namespace robian {

// A game whose GPU is its limit starts its next frame while the last ones
// still wait for the GPU, with the input of that moment. Held here first, it
// reads its input when the GPU can almost take the frame.
//
// The GPU needs |gpuNs| for a frame and the game |cpuNs| from its release to
// the frame's hand-over, so it is let go cpuNs + marginNs before the frame on
// the GPU ends. A hand-over after that end costs frame rate: the margin grows
// by an eighth of a frame then and shrinks 32 times slower otherwise.
// A game limited by its CPU or a frame cap is not held.
struct LowLatency {
    static constexpr int64_t kMostNs = 250000000;  // longer is a pause or a stuck GPU
    static constexpr int kPause = 300;             // frames left alone after one

    int64_t gpuNs = 0, cpuNs = 0, marginNs = 0;
    int64_t startedNs = 0, releasedNs = 0;  // the GPU began the newest frame, the game was let go
    int64_t handedNs = 0, waitedNs = 0;
    bool idle = false;  // the GPU had nothing left at the hand-over
    int paused = 0;
    // For the log, since the last clear().
    int frames = 0, late = 0;
    int64_t heldNs = 0;

    void clear() {
        frames = late = 0;
        heldNs = 0;
    }

    // |marks|: mark() after the frames given to the GPU so far; wait(age, ns)
    // for the newest mark (0) or the one before (1): 1 done, 0 not yet, -1 error.

    // Called right before the game's frame goes out, which may itself wait for
    // the GPU. |waited|: how long the game waited for an image since its release.
    template <class Marks>
    void handing(Marks& marks, int64_t now, int64_t waited) {
        handedNs = now;
        waitedNs = waited;
        idle = paused == 0 && releasedNs > 0 && marks.wait(0, 0) == 1;
    }

    // Called right after it went out. |now| reads the clock of handing().
    template <class Marks, class Now>
    void frame(Marks& marks, Now now) {
        if (paused > 0) {
            --paused;
            return;
        }
        if (!marks.mark()) return stop();
        ++frames;
        if (releasedNs <= 0 || handedNs - releasedNs >= kMostNs) {
            startedNs = 0;
            releasedNs = now();
            return;
        }
        const int64_t start = now();
        const int64_t worked = std::max<int64_t>(handedNs - releasedNs - waitedNs, 0);
        cpuNs = cpuNs ? cpuNs + (worked - cpuNs) / 8 : worked;
        const int before = marks.wait(1, 0);
        if (before < 0 || (before == 0 && marks.wait(1, kMostNs) != 1)) return stop();
        int64_t done = now();
        if (before == 0) {
            // Seen ending. Its start may have been a guess, so it is only weighed in.
            if (startedNs > 0) gpuNs = gpuNs ? gpuNs + (done - startedNs - gpuNs) / 4 : done - startedNs;
        } else if (idle) {
            // Ended before the hand-over, at which the GPU began the newest frame.
            done = handedNs;
            if (startedNs > 0) gpuNs = gpuNs ? std::min(gpuNs, done - startedNs) : done - startedNs;
        } else {
            // Ended while the frame went out.
            if (startedNs > 0)
                gpuNs = gpuNs ? std::clamp(gpuNs, handedNs - startedNs, done - startedNs) : done - startedNs;
            done = startedNs > 0 ? std::clamp(startedNs + gpuNs, handedNs, done) : handedNs;
        }
        startedNs = done;
        if (idle) {
            ++late;
            marginNs += gpuNs / 8;
        } else {
            marginNs -= gpuNs / 256;
        }
        marginNs = std::clamp(marginNs, gpuNs / 32, std::max<int64_t>(gpuNs, 1));
        const int64_t left = std::min(done + gpuNs - cpuNs - marginNs - now(), kMostNs);
        // Also over when the frame is done sooner than thought.
        if (left > 0 && marks.wait(0, left) < 0) return stop();
        releasedNs = now();
        heldNs += releasedNs - start;
    }

private:
    void stop() {
        paused = kPause;
        startedNs = releasedNs = 0;
    }
};

// Marks in the current context's GPU work.
class GlesMarks {
public:
    explicit GlesMarks(EGLDisplay display) : display_(display) {}
    ~GlesMarks();
    GlesMarks(const GlesMarks&) = delete;
    GlesMarks& operator=(const GlesMarks&) = delete;
    bool mark();
    int wait(int age, int64_t timeoutNs);

private:
    EGLDisplay display_;
    void* marks_[2] = {};  // EGLSyncKHR, newest first
};

}  // namespace robian
