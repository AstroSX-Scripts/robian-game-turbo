#pragma once

#include <cstdint>
#include <cstddef>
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
inline constexpr unsigned frameGenDirectOutputSlots = 24;

inline constexpr unsigned frameGenDirectCaptureSlots = 8;
inline uint64_t frameGenAlignDisplay(uint64_t time,uint64_t period,uint64_t phase){
    if(!period)return time;
    // The reference may be a future preferred frame timeline.
    const uint64_t origin=phase%period;
    if(time<=origin)return origin;
    return origin+((time-origin+period-1)/period)*period;
}
// Bounded source-time playback. GPU/queue lateness must never move this clock.
inline uint64_t frameGenFixedDelay(uint64_t sourcePeriod,uint64_t refresh){
    return std::clamp<uint64_t>(sourcePeriod+64000000+2*refresh,160000000,320000000);
}
// Permit several source pairs to enter the ordered GL command stream. The
// underlying context serializes hazards while CPU scheduling overlaps stages.
inline constexpr unsigned frameGenPendingCaptures=4;
inline constexpr uint64_t frameGenRenderLeadNs=0;
struct FrameGenReadyFrame {uint64_t logical=0;bool ready=false,current=true,native=false;};
// Run once per physical display slot. A pending older image never blocks a
// newer ready image. The cursor is advanced only by an actual publication.
inline int frameGenSelectReady(const FrameGenReadyFrame* frames,size_t count,uint64_t cursor,uint64_t target){
    int best=-1;
    for(size_t i=0;i<count;++i){
        const auto& f=frames[i];
        if(!f.current||!f.ready||f.logical<=cursor||f.logical>target)continue;
        if(best<0||f.logical>frames[best].logical||
           (f.logical==frames[best].logical&&f.native&&!frames[best].native))best=int(i);
    }
    return best;
}
inline unsigned frameGenNativeReserve(uint64_t delay,uint64_t source,uint64_t refresh){
    // Retain one source endpoint beyond the fixed-delay window; the native
    // worker has priority and can reclaim remaining free slots independently.
    return unsigned(std::clamp<uint64_t>((delay+std::max(source,refresh)-1)/std::max(source,refresh)+1,3,20));
}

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

    void beginPair(uint64_t sourceIntervalNs,uint64_t nativePeriodNs=0) {
        const auto desired=frameGenFixedDelay(nativePeriodNs?nativePeriodNs:sourceIntervalNs,displayPeriodNs_);
        if(!delayCalibrated_){fixedDelayNs_=desired;delayCalibrated_=true;}
        else{
            const auto difference=desired>fixedDelayNs_?desired-fixedDelayNs_:fixedDelayNs_-desired;
            if(difference>std::max<uint64_t>(displayPeriodNs_,5000000)){
                const auto delta=desired>candidateDelayNs_?desired-candidateDelayNs_:candidateDelayNs_-desired;
                if(delta>std::max<uint64_t>(displayPeriodNs_,desired/20)){candidateDelayNs_=desired;cadenceSamples_=1;}
                else ++cadenceSamples_;
                // Only a sustained change in the game's own cadence can alter
                // the fixed profile. Worker queue age is never an input.
                if(cadenceSamples_>=3){fixedDelayNs_=candidateDelayNs_;cadenceSamples_=0;}
            }else cadenceSamples_=0;
        }
        pairIntervalNs_=sourceIntervalNs;
        sourcePeriodNs_ = sourcePeriodNs_
            ? (7 * sourcePeriodNs_ + sourceIntervalNs) / 8
            : sourceIntervalNs;
    }

    void updateDisplay(uint64_t period,uint64_t phase){
        if(period>=4000000&&period<=100000000)displayPeriodNs_=period;
        displayPhaseNs_=phase;
    }
    uint64_t playbackDelay()const{return fixedDelayNs_;}
    uint64_t align(uint64_t time)const{return frameGenAlignDisplay(time,displayPeriodNs_,displayPhaseNs_);}
    // Keep a consistent playback delay across jittery source intervals. Round to
    // display slots so a 30 FPS source at x2 keeps its 16.7 ms output spacing.
    uint64_t deadline(uint64_t sourceTimeNs) const {
        const uint64_t time = sourceTimeNs + sourcePeriodNs_ + displayPeriodNs_;
        if (!displayPeriodNs_) return time;
        return ((time + displayPeriodNs_ / 2) / displayPeriodNs_) * displayPeriodNs_;
    }

    uint64_t predictionDeadlineAt(uint64_t base,uint64_t offset) const {
        const uint64_t time=base+offset;
        return align(time);
    }
    uint64_t predictionDeadline(uint64_t capture,uint64_t now) const {
        const uint64_t time=std::max(capture,now)+std::max<uint64_t>(displayPeriodNs_,1000000);
        return predictionDeadlineAt(time,0);
    }
    int outputCount(int multiplier) const {
        if(!displayPeriodNs_||!pairIntervalNs_)return std::max(1,multiplier);
        return std::clamp(int(std::lround(double(pairIntervalNs_)/displayPeriodNs_)),1,std::max(1,multiplier));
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
    // Immutable source timestamps: even a late worker receives the original
    // deadlines. Admission/presentation discard obsolete work, never add delay.
    PairPlan planPlayback(uint64_t capture,uint64_t /*now*/,int count){
        count=std::clamp(count,1,16);
        const uint64_t span=pairIntervalNs_?pairIntervalNs_:sourcePeriodNs_;
        const uint64_t step=std::max<uint64_t>(1,span?span/uint64_t(count):displayPeriodNs_);
        return {capture+fixedDelayNs_-(span?span:0)+(span?step:0),step,count};
    }
    uint64_t phaseDeadline(const PairPlan& plan,unsigned index)const{return align(plan.first+plan.step*index);}
    bool canSubmit(uint64_t deadlineNs, uint64_t nowNs) const {
        return deadlineNs > nowNs && deadlineNs > lastSubmittedNs_;
    }

    void submitted(uint64_t deadlineNs) { lastSubmittedNs_ = deadlineNs; }
    void resetPresentation(){lastSubmittedNs_=0;plannedEndpoint_=0;}
    void resetCadence() { sourcePeriodNs_ = 0; pairIntervalNs_=0; resetPresentation(); }

private:
    uint64_t displayPeriodNs_;
    uint64_t sourcePeriodNs_ = 0, pairIntervalNs_=0, displayPhaseNs_=0, fixedDelayNs_=160000000;
    bool delayCalibrated_=false;uint64_t candidateDelayNs_=0;unsigned cadenceSamples_=0;
    uint64_t lastSubmittedNs_ = 0, plannedEndpoint_=0;
};

}
