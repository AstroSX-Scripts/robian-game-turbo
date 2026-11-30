#pragma once

#include <cstdint>
#include <algorithm>
#include <cmath>

namespace virtual_blur {

inline unsigned frameGenSpareImages(float displayHz, double sourceHz, int multiplier) {
    const double slots = std::clamp(displayHz / (sourceHz > 0 ? sourceHz : 30.0), 1.0, 16.0);
    const int displayFrames = int(std::lround(slots));
    return std::clamp(std::max(displayFrames, multiplier) - 1, 3, 15);
}

class FrameGenerationTiming {
public:
    explicit FrameGenerationTiming(uint64_t displayPeriodNs) : displayPeriodNs_(displayPeriodNs) {}

    void beginPair(uint64_t sourceIntervalNs) {
        sourcePeriodNs_ = sourcePeriodNs_
            ? (7 * sourcePeriodNs_ + sourceIntervalNs) / 8
            : sourceIntervalNs;
    }

    // Keep a consistent playback delay across jittery source intervals. Round to
    // display slots so a 30 FPS source at x2 keeps its 16.7 ms output spacing.
    uint64_t deadline(uint64_t sourceTimeNs) const {
        const uint64_t time = sourceTimeNs + sourcePeriodNs_ + displayPeriodNs_;
        if (!displayPeriodNs_) return time;
        return ((time + displayPeriodNs_ / 2) / displayPeriodNs_) * displayPeriodNs_;
    }

    uint64_t predictionDeadlineAt(uint64_t base,uint64_t offset) const {
        const uint64_t time=base+offset;
        return displayPeriodNs_?((time+displayPeriodNs_/2)/displayPeriodNs_)*displayPeriodNs_:time;
    }
    uint64_t predictionDeadline(uint64_t capture,uint64_t now) const {
        const uint64_t time=std::max(capture,now)+std::max<uint64_t>(displayPeriodNs_,1000000);
        return predictionDeadlineAt(time,0);
    }
    bool canSubmit(uint64_t deadlineNs, uint64_t nowNs) const {
        return deadlineNs > nowNs && deadlineNs > lastSubmittedNs_;
    }

    void submitted(uint64_t deadlineNs) { lastSubmittedNs_ = deadlineNs; }
    void resetCadence() { sourcePeriodNs_ = 0; }

private:
    uint64_t displayPeriodNs_;
    uint64_t sourcePeriodNs_ = 0;
    uint64_t lastSubmittedNs_ = 0;
};

}
