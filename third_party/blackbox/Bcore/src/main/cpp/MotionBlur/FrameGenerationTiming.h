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

// Use the entire source interval; never compress a slow pair into 50 ms.
inline uint64_t frameGenOutputStep(uint64_t sourcePeriod, unsigned outputCount, uint64_t displayPeriod) {
    const uint64_t step = sourcePeriod / std::max(1u, outputCount);
    return std::max<uint64_t>(1, std::max(step, displayPeriod));
}

// Limit timestamped FIFO queue lead without sleeping through a full source
// interval on the game's render thread. A separate presenter is required
// to remove this bound and avoid coupling source cadence to output pacing.
inline uint64_t frameGenBoundedPresentTime(uint64_t deadline, uint64_t refresh,
                                           uint64_t batchStart, uint64_t sourcePeriod) {
    if (!refresh || !sourcePeriod) return batchStart;
    const uint64_t lead=3*refresh;
    const uint64_t budget=std::min<uint64_t>(sourcePeriod/3,80000000ULL);
    const uint64_t earliest=deadline>lead?deadline-lead:0;
    return std::clamp(earliest,batchStart,batchStart+budget);
}

// A complete batch plus the previously displayed image and release-fence slack.
inline constexpr unsigned frameGenDirectOutputSlots = 12;

// A batch with N extra images uses the exact fractions i/(N+1).
// Cache each pair (N,i) independently; partial WSI acquisition must not
// quantize movement to a different temporal grid.
inline constexpr unsigned frameGenPhaseCacheSize = 120;
inline constexpr unsigned frameGenPhaseIndex(unsigned ordinal, unsigned count) {
    return count * (count - 1) / 2 + ordinal - 1;
}
inline constexpr float frameGenPhase(unsigned ordinal, unsigned count) {
    return float(ordinal) / float(count + 1);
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
    int outputCount(int multiplier) const {
        if(!displayPeriodNs_||!sourcePeriodNs_)return std::max(1,multiplier);
        return std::clamp(int(std::lround(double(sourcePeriodNs_)/displayPeriodNs_)),1,std::max(1,multiplier));
    }
    struct PairPlan { uint64_t first=0, step=0; int count=1; };
    // Use a fixed estimated display-slot spacing, not the instantaneous capture
    // jitter. Re-anchor a late pair rather than trying to submit a catch-up burst.
    PairPlan planInterpolation(uint64_t now, int count) {
        count=std::clamp(count,1,16);
        const uint64_t refresh=displayPeriodNs_?displayPeriodNs_:8333333;
        const uint64_t raw=sourcePeriodNs_?sourcePeriodNs_/uint64_t(count):refresh;
        const uint64_t step=std::max(refresh,((raw+refresh/2)/refresh)*refresh);
        const uint64_t earliest=now+2*refresh;
        uint64_t first=plannedEndpoint_?plannedEndpoint_+step:0;
        if(first<now+refresh || first>earliest+2*step)
            first=((earliest+refresh-1)/refresh)*refresh;
        first=std::max(first,lastSubmittedNs_+step);
        plannedEndpoint_=first+step*uint64_t(count-1);
        return {first,step,count};
    }
    bool canSubmit(uint64_t deadlineNs, uint64_t nowNs) const {
        return deadlineNs > nowNs && deadlineNs > lastSubmittedNs_;
    }

    void submitted(uint64_t deadlineNs) { lastSubmittedNs_ = deadlineNs; }
    void resetCadence() { sourcePeriodNs_ = 0; plannedEndpoint_=0; }

private:
    uint64_t displayPeriodNs_;
    uint64_t sourcePeriodNs_ = 0;
    uint64_t lastSubmittedNs_ = 0, plannedEndpoint_=0;
};

}
